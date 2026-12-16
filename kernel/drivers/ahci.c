#include "../include/block.h"
#include "../include/clock.h"
#include "../include/disk_endian.h"
#include "../include/paging.h"
#include "../include/pci.h"
#include "../include/pmm.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"

#define HBA_MAP_BYTES 0x1100
#define PORT_START 0x100
#define PORT_STRIDE 0x80

enum
{
    GHC = 4,
    PI = 0x0C,
    CAP2 = 0x24,
    BOHC = 0x28,
    PXCLB = 0,
    PXFB = 8,
    PXIS = 0x10,
    PXIE = 0x14,
    PXCMD = 0x18,
    PXTFD = 0x20,
    PXSIG = 0x24,
    PXSSTS = 0x28,
    PXSERR = 0x30,
    PXSACT = 0x34,
    PXCI = 0x38
};

enum
{
    CMD_ST = 1,
    CMD_FRE = 1 << 4,
    CMD_FR = 1 << 14,
    CMD_CR = 1 << 15,
    TFD_ERR = 1,
    TFD_DRQ = 1 << 3,
    TFD_BSY = 1 << 7,
    ATA_IDENTIFY = 0xEC,
    ATA_READ_DMA_EXT = 0x25,
    ATA_WRITE_DMA_EXT = 0x35,
    ATA_FLUSH = 0xE7,
    ATA_FLUSH_EXT = 0xEA
};

#define AHCI_ENABLE (1U << 31)
#define PORT_ERRORS 0x7D000000U
#define SATA_DISK 0x00000101U

typedef struct
{
    uint16_t flags, descriptors;
    uint32_t transferred;
    uint64_t table;
    uint32_t reserved[4];
} command_header_t;

typedef struct
{
    uint8_t fis[64], reserved[64];
    uint64_t data;
    uint32_t reserved_prd;
    uint32_t bytes;
} command_table_t;

typedef struct
{
    volatile uint8_t *regs;
    command_header_t *headers;
    command_table_t *table;
    uint8_t *bounce;
    unsigned sector_size, flush_command;
    int failed;
} sata_t;

_Static_assert(sizeof(command_header_t) == 32,
               "AHCI header");
_Static_assert(offsetof(command_table_t, data) == 128,
               "AHCI PRDT");
static sata_t disks[BLOCK_DEVICE_LIMIT];

static uint32_t get (
    volatile uint8_t *base, unsigned offset
)
{
    return *(volatile uint32_t *)(base + offset);
}

static void put (
    volatile uint8_t *base, unsigned offset, uint32_t value
)
{
    *(volatile uint32_t *)(base + offset) = value;
}

static int wait_for (
    volatile uint8_t *base,
    unsigned offset,
    uint32_t mask,
    uint32_t expected,
    uint64_t timeout
)
{
    uint64_t deadline = clock_ms() + timeout;
    do
    {
        uint32_t value = get(base, offset);
        if (value == UINT32_MAX)
            return 0;
        if ((value & mask) == expected)
            return 1;
        __asm__ volatile("pause");
    } while (clock_ms() < deadline);
    return 0;
}

static void address (
    volatile uint8_t *regs, unsigned offset, const void *ptr
)
{
    uint64_t physical = (uintptr_t)ptr;
    put(regs, offset, physical);
    put(regs, offset + 4, physical >> 32);
}

static int stop_port (
    volatile uint8_t *port
)
{
    put(port, PXCMD, get(port, PXCMD) & ~CMD_ST);
    if (!wait_for(port, PXCMD, CMD_CR, 0, 500))
        return 0;
    put(port, PXCMD, get(port, PXCMD) & ~CMD_FRE);
    return wait_for(port, PXCMD, CMD_FR, 0, 500);
}

static uint32_t port_signature (
    volatile uint8_t *port
)
{
    uint64_t deadline = clock_ms() + 1000;
    uint32_t signature;
    do
    {
        signature = get(port, PXSIG);
        if (signature != UINT32_MAX)
            break;
        __asm__ volatile("pause");
    } while (clock_ms() < deadline);
    return signature;
}

static int issue (
    sata_t *disk,
    unsigned command,
    uint64_t lba,
    unsigned sectors,
    unsigned bytes,
    int write
)
{
    volatile uint8_t *port = disk->regs;
    if (disk->failed || get(port, PXSACT) ||
        get(port, PXCI) ||
        !wait_for(port, PXTFD, TFD_BSY | TFD_DRQ, 0, 1000))
        goto failed;

    memset(disk->table, 0, sizeof(*disk->table));
    uint8_t *fis = disk->table->fis;
    fis[0] = 0x27; // Host-to-device register FIS.
    fis[1] = 0x80;
    fis[2] = command;
    if (sectors)
    {
        fis[4] = lba;
        fis[5] = lba >> 8;
        fis[6] = lba >> 16;
        fis[7] = 0x40; // LBA addressing.
        fis[8] = lba >> 24;
        fis[9] = lba >> 32;
        fis[10] = lba >> 40;
        store16(fis + 12, sectors);
    }
    if (bytes)
    {
        disk->table->data = (uintptr_t)disk->bounce;
        disk->table->bytes = bytes - 1;
    }
    disk->headers[0] = (command_header_t){
        .flags = 5 | (write ? 1 << 6 : 0),
        .descriptors = bytes != 0,
        .table = (uintptr_t)disk->table};
    put(port, PXIS, UINT32_MAX);
    __asm__ volatile("sfence" ::: "memory");
    put(port, PXCI, 1);
    uint64_t deadline = clock_ms() + 5000;
    do
    {
        unsigned status = get(port, PXIS);
        if (status & PORT_ERRORS)
            break;
        if (!(get(port, PXCI) & 1))
        {
            __asm__ volatile("lfence" ::: "memory");
            if (!(get(port, PXTFD) &
                  (TFD_ERR | TFD_BSY | TFD_DRQ)) &&
                disk->headers[0].transferred == bytes)
                return 0;
            break;
        }
        __asm__ volatile("pause");
    } while (clock_ms() < deadline);

failed:
    if (!disk->failed)
    {
        disk->failed = 1;
        serial_write_string(
            "[ SATA ] Port command failed, opcode "
        );
        serial_write_hex32(command);
        serial_write_string(" IS ");
        serial_write_hex32(get(port, PXIS));
        serial_write_string(" TFD ");
        serial_write_hex32(get(port, PXTFD));
        serial_write_char('\n');
    }
    return K_IO;
}

static int transfer (
    sata_t *disk,
    uint64_t lba,
    uint32_t count,
    void *out,
    const void *in
)
{
    uint8_t *dest = out;
    const uint8_t *source = in;
    while (count)
    {
        unsigned chunk = PAGE_SIZE / disk->sector_size;
        if (chunk > count)
            chunk = count;
        unsigned bytes = chunk * disk->sector_size;
        if (source)
            memcpy(disk->bounce, source, bytes);
        int status = issue(disk,
                           source ? ATA_WRITE_DMA_EXT
                                  : ATA_READ_DMA_EXT,
                           lba,
                           chunk,
                           bytes,
                           source != 0);
        if (status < 0)
            return status;
        if (source)
            source += bytes;
        else
        {
            memcpy(dest, disk->bounce, bytes);
            dest += bytes;
        }
        lba += chunk;
        count -= chunk;
    }
    return 0;
}

static int sata_read (
    void *context, uint64_t lba, uint32_t count, void *data
)
{
    return transfer(context, lba, count, data, 0);
}

static int sata_write (
    void *context,
    uint64_t lba,
    uint32_t count,
    const void *data
)
{
    return transfer(context, lba, count, 0, data);
}

static int sata_flush (
    void *context
)
{
    sata_t *disk = context;
    return issue(disk, disk->flush_command, 0, 0, 0, 0);
}

static int sata_present (
    void *context
)
{
    sata_t *disk = context;
    unsigned link = get(disk->regs, PXSSTS) & 15;
    return link != 0 && link != 15;
}

static int identify (
    sata_t *disk
)
{
    static const block_ops_t ops = {
        sata_read, sata_write, sata_flush};
    if (issue(disk, ATA_IDENTIFY, 0, 0, 512, 0) < 0)
        return 0;
    const uint8_t *id = disk->bounce;
    uint16_t features = le16(id + 83 * 2);
    if ((features & 0xC400) != 0x4400)
        return 0;
    uint64_t sectors = le64(id + 100 * 2);
    if (!sectors || sectors > (1ULL << 48))
        return 0;
    uint32_t bytes = 512;
    if ((le16(id + 106 * 2) & 0xD000) == 0x5000)
    {
        uint32_t words = le32(id + 117 * 2);
        if (words != 256 && words != 2048)
            return 0;
        bytes = words * 2;
    }
    disk->sector_size = bytes;
    disk->flush_command =
        features & (1 << 13) ? ATA_FLUSH_EXT : ATA_FLUSH;
    block_device_t device = {
        .ops = &ops,
        .context = disk,
        .sectors = sectors,
        .sector_size = bytes,
        .present = sata_present,
        .writable = (features & ((1 << 12) | (1 << 13)))};
    for (unsigned i = 0; i < 40; i++)
    {
        unsigned char ch = id[27 * 2 + (i ^ 1)];
        device.model[i] = ch >= 32 && ch < 127 ? ch : ' ';
    }
    for (unsigned i = 40; i && device.model[i - 1] == ' ';
         i--)
        device.model[i - 1] = 0;
    if (block_register(&device) < 0)
        return 0;
    serial_write_string("[ SATA ] ");
    serial_write_string(device.model);
    serial_write_string(" sectors ");
    serial_write_hex64(sectors);
    serial_write_string(" sector bytes ");
    serial_write_hex32(bytes);
    serial_write_char('\n');
    return 1;
}

static void probe_port (
    volatile uint8_t *port
)
{
    unsigned index = block_count();
    if (index == BLOCK_DEVICE_LIMIT ||
        (get(port, PXSSTS) & 0xF) != 3 || !stop_port(port))
        return;
    uint64_t physical = pmm_alloc(2, BOOT_IDENTITY_LIMIT);
    if (!physical)
        return;
    uint8_t *memory = (void *)(uintptr_t)physical;
    memset(memory, 0, 2 * PAGE_SIZE);
    sata_t *disk = &disks[index];
    *disk = (sata_t){.regs = port,
                     .headers = (void *)memory,
                     .table = (void *)(memory + 0x500),
                     .bounce = memory + PAGE_SIZE};
    put(port, PXIE, 0);
    put(port, PXSERR, UINT32_MAX);
    put(port, PXIS, UINT32_MAX);
    address(port, PXCLB, memory);
    address(port, PXFB, memory + 0x400);
    put(port,
        PXCMD,
        (get(port, PXCMD) & ~(0xFU << 28)) | CMD_FRE |
            (1U << 28));
    // Firmware may leave PxSIG unset until the first device
    // FIS is received.
    if (port_signature(port) == SATA_DISK)
    {
        put(port, PXCMD, get(port, PXCMD) | CMD_ST);
        if (identify(disk))
            return;
    }
    if (stop_port(port))
        pmm_free(physical, 2);
}

static void probe_hba (
    const pci_device_t *pci
)
{
    uint32_t bar = pci_read_config32(pci, 0x24);
    if ((bar & 7) || !(bar & ~15U))
        return;
    volatile uint8_t *hba = vm_map_physical(bar & ~15U,
                                            HBA_MAP_BYTES,
                                            VM_DEVICE);
    if (!hba)
        return;
    uint16_t required =
        PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER;
    if ((pci_update_command(pci, required, 0) & required) !=
        required)
        return;
    uint32_t cap2 = get(hba, CAP2);
    if (cap2 == UINT32_MAX)
        return;
    if (cap2 & 1)
    {
        put(hba, BOHC, (get(hba, BOHC) & ~(1U << 3)) | 2);
        if (!wait_for(hba, BOHC, 0x11, 0, 2000))
        {
            serial_write_string(
                "[ SATA ] Firmware retained the AHCI "
                "controller\n"
            );
            return;
        }
    }
    put(hba, GHC, (get(hba, GHC) | AHCI_ENABLE) & ~2U);
    uint32_t ports = get(hba, PI);
    for (unsigned p = 0; p < 32; p++)
        if (ports & (1U << p))
            probe_port(hba + PORT_START + p * PORT_STRIDE);
}

void ahci_init (
    void
)
{
    for (size_t i = 0; i < pci_device_count(); i++)
    {
        const pci_device_t *pci = pci_device_at(i);
        if (pci->class_code == 1 && pci->subclass == 6 &&
            pci->interface == 1)
        {
            clock_init();
            probe_hba(pci);
        }
    }
}
