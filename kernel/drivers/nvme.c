#include "../include/block.h"
#include "../include/clock.h"
#include "../include/disk_endian.h"
#include "../include/paging.h"
#include "../include/pci.h"
#include "../include/pmm.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"

#define DOORBELL_BASE 0x1000
#define NVME_DMA_PAGES 5
#define IO_QUEUE 1
#define ACTIVE_ID_COUNT 1024

enum
{
    REG_CAP = 0,
    REG_VS = 8,
    REG_INTMS = 0x0C,
    REG_CC = 0x14,
    REG_CSTS = 0x1C,
    REG_AQA = 0x24,
    REG_ASQ = 0x28,
    REG_ACQ = 0x30,
    CC_ENABLE = 1,
    CSTS_READY = 1,
    CSTS_FATAL = 2,
    ADMIN_CREATE_SQ = 1,
    ADMIN_CREATE_CQ = 5,
    ADMIN_IDENTIFY = 6,
    ADMIN_SET_FEATURES = 9,
    FEATURE_QUEUE_COUNT = 7,
    IO_FLUSH = 0,
    IO_WRITE = 1,
    IO_READ = 2
};

typedef struct
{
    uint32_t command, nsid;
    uint64_t reserved, metadata, prp1, prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
} submission_t;

typedef struct
{
    uint32_t result, reserved;
    uint16_t sq_head, sq_id, id, status;
} completion_t;

_Static_assert(sizeof(submission_t) == 64,
               "NVMe submission size");
_Static_assert(sizeof(completion_t) == 16,
               "NVMe completion size");

typedef struct
{
    submission_t *sq;
    volatile completion_t *cq;
    unsigned depth, head, tail, phase;
    uint16_t next_id;
} nvme_queue_t;

typedef struct
{
    volatile uint8_t *regs;
    nvme_queue_t admin, io;
    uint8_t *bounce;
    unsigned stride, ready_timeout;
    int failed;
} nvme_host_t;

typedef struct
{
    nvme_host_t *host;
    uint32_t nsid, sector_size;
} nvme_namespace_t;

static nvme_host_t hosts[BLOCK_DEVICE_LIMIT];
static nvme_namespace_t namespaces[BLOCK_DEVICE_LIMIT];
static unsigned host_count;

static uint32_t reg_read (
    volatile uint8_t *regs, unsigned offset
)
{
    return *(volatile uint32_t *)(regs + offset);
}

static void reg_write (
    volatile uint8_t *regs, unsigned offset, uint32_t value
)
{
    *(volatile uint32_t *)(regs + offset) = value;
}

static void reg_write_address (
    volatile uint8_t *regs,
    unsigned offset,
    const void *address
)
{
    uint64_t physical = (uintptr_t)address;
    reg_write(regs, offset, physical);
    reg_write(regs, offset + 4, physical >> 32);
}

static int wait_ready (
    const nvme_host_t *host, int ready
)
{
    uint64_t deadline = clock_ms() + host->ready_timeout;
    do
    {
        uint32_t state = reg_read(host->regs, REG_CSTS);
        if (state == UINT32_MAX ||
            (ready && (state & CSTS_FATAL)))
            return 0;
        if ((state & CSTS_READY) == ready)
            return 1;
        __asm__ volatile("pause");
    } while (clock_ms() < deadline);
    return 0;
}

static int request (
    nvme_host_t *host, unsigned qid, submission_t cmd
)
{
    if (host->failed)
        return K_IO;
    nvme_queue_t *q = qid ? &host->io : &host->admin;
    uint16_t id = q->next_id++;
    unsigned doorbell =
        DOORBELL_BASE + 2 * qid * host->stride;
    cmd.command |= (uint32_t)id << 16;
    q->sq[q->tail] = cmd;
    q->tail = (q->tail + 1) % q->depth;
    __asm__ volatile("sfence" ::: "memory");
    reg_write(host->regs, doorbell, q->tail);

    uint64_t deadline = clock_ms() + 5000;
    do
    {
        if (reg_read(host->regs, REG_CSTS) & CSTS_FATAL)
            break;
        const volatile completion_t *completion =
            &q->cq[q->head];
        unsigned status = completion->status;
        if ((status & 1) == q->phase)
        {
            __asm__ volatile("lfence" ::: "memory");
            if (completion->id != id ||
                completion->sq_id != qid ||
                completion->sq_head != q->tail)
                break;
            q->head = (q->head + 1) % q->depth;
            if (!q->head)
                q->phase ^= 1;
            reg_write(host->regs,
                      doorbell + host->stride,
                      q->head);
            if (!(status & 0xFFFE))
                return 0;
            serial_write_string("[ NVME ] Command status ");
            serial_write_hex32(status >> 1);
            serial_write_string(" opcode ");
            serial_write_hex32(cmd.command & 0xFF);
            serial_write_char('\n');
            return K_IO;
        }
        __asm__ volatile("pause");
    } while (clock_ms() < deadline);

    // A command may still own the DMA buffers after a
    // timeout.
    host->failed = 1;
    serial_write_string("[ NVME ] Controller unavailable "
                        "or invalid completion\n");
    return K_IO;
}

static int transfer (
    nvme_namespace_t *ns,
    uint64_t lba,
    uint32_t count,
    void *out,
    const void *in
)
{
    nvme_host_t *host = ns->host;
    if (host->failed)
        return K_IO;
    uint8_t *dest = out;
    const uint8_t *source = in;
    while (count)
    {
        unsigned chunk = PAGE_SIZE / ns->sector_size;
        if (chunk > count)
            chunk = count;
        size_t bytes = chunk * ns->sector_size;
        if (source)
            memcpy(host->bounce, source, bytes);
        submission_t cmd = {.command =
                                source ? IO_WRITE : IO_READ,
                            .nsid = ns->nsid,
                            .prp1 = (uintptr_t)host->bounce,
                            .cdw10 = lba,
                            .cdw11 = lba >> 32,
                            .cdw12 = chunk - 1};
        int status = request(host, IO_QUEUE, cmd);
        if (status < 0)
            return status;
        if (source)
            source += bytes;
        else
        {
            memcpy(dest, host->bounce, bytes);
            dest += bytes;
        }
        count -= chunk;
        lba += chunk;
    }
    return 0;
}

static int nvme_read (
    void *context, uint64_t lba, uint32_t count, void *data
)
{
    return transfer(context, lba, count, data, 0);
}

static int nvme_write (
    void *context,
    uint64_t lba,
    uint32_t count,
    const void *data
)
{
    return transfer(context, lba, count, 0, data);
}

static int nvme_flush (
    void *context
)
{
    nvme_namespace_t *ns = context;
    return request(ns->host,
                   IO_QUEUE,
                   (submission_t){.command = IO_FLUSH,
                                  .nsid = ns->nsid});
}

static int identify (
    nvme_host_t *host, unsigned cns, uint32_t nsid
)
{
    if (host->failed)
        return K_IO;
    memset(host->bounce, 0, PAGE_SIZE);
    return request(host,
                   0,
                   (submission_t){
                       .command = ADMIN_IDENTIFY,
                       .nsid = nsid,
                       .prp1 = (uintptr_t)host->bounce,
                       .cdw10 = cns});
}

static int nvme_present (
    void *context
)
{
    nvme_namespace_t *ns = context;
    return reg_read(ns->host->regs, REG_CSTS) != UINT32_MAX;
}

static void register_namespace (
    nvme_host_t *host, uint32_t nsid, const char *model
)
{
    static const block_ops_t ops = {
        nvme_read, nvme_write, nvme_flush};
    if (identify(host, 0, nsid) < 0)
        return;

    const uint8_t *data = host->bounce;
    uint64_t sectors = le64(data),
             capacity = le64(data + 8);
    unsigned format =
        (data[26] & 0xF) | ((data[26] & 0x60) >> 1);
    if (!capacity || capacity > sectors ||
        format > data[25] || format > 63 || (data[29] & 7))
        return;
    const uint8_t *lbaf = data + 128 + format * 4;
    if (le16(lbaf) || (lbaf[2] != 9 && lbaf[2] != 12))
        return;
    unsigned sector_size = 1U << lbaf[2];
    nvme_namespace_t *ns = &namespaces[block_count()];
    *ns = (nvme_namespace_t){host, nsid, sector_size};
    block_device_t disk = {.ops = &ops,
                           .context = ns,
                           .sectors = sectors,
                           .sector_size = sector_size,
                           .writable = !(data[99] & 1),
                           .transport = BLOCK_NVME,
                           .present = nvme_present,
                           .namespace_id = nsid};
    strcpy(disk.model, model);
    if (block_register(&disk) < 0)
        return;
    serial_write_string("[ NVME ] NSID ");
    serial_write_hex32(nsid);
    serial_write_string(" sectors ");
    serial_write_hex64(sectors);
    serial_write_string(" sector bytes ");
    serial_write_hex32(sector_size);
    serial_write_char('\n');
}

static void discover_namespaces (
    nvme_host_t *host, uint32_t maximum, const char *model
)
{
    uint32_t previous = 0;
    while (previous < maximum &&
           block_count() < BLOCK_DEVICE_LIMIT &&
           !host->failed)
    {
        if (identify(host, 2, previous) < 0)
            return;
        // Identify Namespace reuses the DMA buffer for the
        // individual namespace.
        uint8_t ids[PAGE_SIZE];
        memcpy(ids, host->bounce, sizeof(ids));
        for (unsigned i = 0; i < ACTIVE_ID_COUNT; i++)
        {
            uint32_t nsid = le32(ids + i * 4);
            if (nsid <= previous || nsid > maximum)
                return;
            register_namespace(host, nsid, model);
            if (host->failed ||
                block_count() == BLOCK_DEVICE_LIMIT)
                return;
            previous = nsid;
        }
    }
}

static int create_io_queue (
    nvme_host_t *host
)
{
    uint32_t queue = IO_QUEUE | (host->io.depth - 1) << 16;
    int status = request(host,
                         0,
                         (submission_t){
                             .command = ADMIN_SET_FEATURES,
                             .cdw10 = FEATURE_QUEUE_COUNT});
    if (!status)
        status = request(host,
                         0,
                         (submission_t){
                             .command = ADMIN_CREATE_CQ,
                             .prp1 = (uintptr_t)host->io.cq,
                             .cdw10 = queue,
                             .cdw11 = 1});
    if (!status)
        status = request(
            host,
            0,
            (submission_t){.command = ADMIN_CREATE_SQ,
                           .prp1 = (uintptr_t)host->io.sq,
                           .cdw10 = queue,
                           .cdw11 = (IO_QUEUE << 16) | 1}
        );
    return status;
}

static int configure (
    nvme_host_t *host, uint8_t *memory, unsigned depth
)
{
    host->admin =
        (nvme_queue_t){.sq = (void *)memory,
                       .cq = (void *)(memory + PAGE_SIZE),
                       .depth = depth,
                       .phase = 1};
    host->io = (nvme_queue_t){
        .sq = (void *)(memory + 2 * PAGE_SIZE),
        .cq = (void *)(memory + 3 * PAGE_SIZE),
        .depth = depth,
        .phase = 1};
    host->bounce = memory + 4 * PAGE_SIZE;
    reg_write(host->regs, REG_INTMS, UINT32_MAX);
    reg_write(host->regs,
              REG_AQA,
              (depth - 1) | (depth - 1) << 16);
    reg_write_address(host->regs, REG_ASQ, host->admin.sq);
    reg_write_address(host->regs,
                      REG_ACQ,
                      (const void *)host->admin.cq);
    // NVM command set, 4 KiB pages, 64-byte SQEs and
    // 16-byte CQEs.
    reg_write(host->regs,
              REG_CC,
              CC_ENABLE | (6U << 16) | (4U << 20));

    if (!wait_ready(host, 1) || identify(host, 1, 0) < 0)
        return 0;
    const uint8_t *data = host->bounce;
    if ((data[512] & 15) > 6 || (data[512] >> 4) < 6 ||
        (data[513] & 15) > 4 || (data[513] >> 4) < 4)
        return 0;

    // Transfers use a single 4 KiB PRP, within even the
    // smallest MDTS.
    char model[41] = {0};
    for (unsigned i = 0; i < 40; i++)
        model[i] = data[24 + i] >= 32 && data[24 + i] < 127
                       ? data[24 + i]
                       : ' ';
    for (unsigned end = 40; end && model[end - 1] == ' ';
         end--)
        model[end - 1] = 0;
    uint32_t maximum = le32(data + 516);
    if (create_io_queue(host) < 0)
        return 0;
    serial_write_string(
        "[ NVME ] Controller ready, depth "
    );
    serial_write_hex32(depth);
    serial_write_string(" model ");
    serial_write_string(model);
    serial_write_char('\n');
    discover_namespaces(host, maximum, model);
    return 1;
}

static void probe (
    const pci_device_t *pci
)
{
    uint32_t bar = pci_read_config32(pci, 0x10);
    if (bar == UINT32_MAX || (bar & 1) ||
        ((bar & 6) != 0 && (bar & 6) != 4))
        return;
    uint64_t address = bar & ~15U;
    if ((bar & 6) == 4)
        address |= (uint64_t)pci_read_config32(pci, 0x14)
                   << 32;
    if (!address)
        return;
    const uint16_t required =
        PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER;
    if ((pci_update_command(
             pci, required | PCI_COMMAND_INTX_DISABLE, 0
         ) &
         required) != required)
        return;

    volatile uint8_t *regs =
        vm_map_physical(address, PAGE_SIZE, VM_DEVICE);
    if (!regs)
        return;
    uint32_t low = reg_read(regs, REG_CAP),
             high = reg_read(regs, REG_CAP + 4);
    unsigned depth = (low & 0xFFFF) + 1;
    uint32_t version = reg_read(regs, REG_VS);
    vm_unmap((void *)regs, PAGE_SIZE);
    if (low == UINT32_MAX || high == UINT32_MAX ||
        depth < 2 || !(high & (1U << 5)) ||
        (high & (15U << 16)) || version < 0x00010100 ||
        version == UINT32_MAX)
        return;
    if (depth > PAGE_SIZE / sizeof(submission_t))
        depth = PAGE_SIZE / sizeof(submission_t);

    nvme_host_t *host = &hosts[host_count];
    unsigned stride = 4U << (high & 15);
    size_t span =
        DOORBELL_BASE + 3 * stride + sizeof(uint32_t);
    *host = (nvme_host_t){
        .regs = vm_map_physical(address, span, VM_DEVICE),
        .stride = stride,
        .ready_timeout = ((low >> 24) + 1) * 500};
    if (!host->regs)
        return;

    uint32_t cc = reg_read(host->regs, REG_CC);
    reg_write(host->regs, REG_CC, cc & ~CC_ENABLE);
    if (!wait_ready(host, 0))
        goto failed;
    uint64_t physical =
        pmm_alloc(NVME_DMA_PAGES, BOOT_IDENTITY_LIMIT);
    if (!physical)
        goto failed;
    uint8_t *memory = (void *)(uintptr_t)physical;
    memset(memory, 0, NVME_DMA_PAGES * PAGE_SIZE);
    if (configure(host, memory, depth))
    {
        host_count++;
        return;
    }
    reg_write(host->regs, REG_CC, 0);
    if (wait_ready(host, 0))
        pmm_free(physical, NVME_DMA_PAGES);
failed:
    serial_write_string("[ NVME ] Initialisation failed\n");
    vm_unmap((void *)host->regs, span);
}

void nvme_init (
    void
)
{
    for (size_t i = 0; i < pci_device_count() &&
                       host_count < BLOCK_DEVICE_LIMIT &&
                       block_count() < BLOCK_DEVICE_LIMIT;
         i++)
    {
        const pci_device_t *pci = pci_device_at(i);
        if (pci->class_code == 1 && pci->subclass == 8 &&
            pci->interface == 2)
        {
            clock_init();
            probe(pci);
        }
    }
}
