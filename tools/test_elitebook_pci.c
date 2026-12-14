#include "../kernel/include/clock.h"
#include "../kernel/include/disk_endian.h"
#include "../kernel/include/elitebook_touchpad.h"
#include "../kernel/include/i2c_designware.h"
#include "../kernel/include/paging.h"
#include "../kernel/include/pci.h"
#include "../kernel/include/serial.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static pci_device_t target = {
    .slot = 0x15, .vendor = 0x8086, .device = 0xA878};
static uint8_t dsdt[262144], gnvs[16384], pnva[16384],
    hbnv[4096];
static uint32_t registers[1024], gpio = 0;
static uint8_t mmap_tag[40], mcfg[60];
static elitebook_nvs_t nvs;
static uint32_t config[64], bar_mask, high_mask;
static unsigned ticks, bar_assignments;
static int block_d0, clear_on_d0, map_fail,
    reject_assignment;
static int low_probe, high_probe;
#define APERTURE UINT64_C(0xC1000000)
#define SIDE UINT64_C(0xFD000000)

uint64_t clock_ms (
    void
)
{
    return ticks++;
}

const pci_device_t *pci_device_at (
    size_t index
)
{
    assert(index == 0);
    return &target;
}

size_t pci_device_count (
    void
)
{
    return 1;
}

size_t pci_discovered_count (
    void
)
{
    return pci_device_count();
}

uint32_t pci_read_config32 (
    const pci_device_t *pci, unsigned offset
)
{
    assert(pci == &target && offset < sizeof(config));
    if (offset == 0x10 && low_probe)
    {
        return bar_mask;
    }
    if (offset == 0x14 && high_probe)
    {
        return high_mask;
    }
    return config[offset / 4];
}

void pci_write_config16 (
    const pci_device_t *pci, unsigned offset, uint16_t value
)
{
    assert(pci == &target);
    if (offset == 0x84)
    {
        if (block_d0)
        {
            return;
        }
        if (clear_on_d0)
        {
            config[4] &= 15;
            config[5] = 0;
        }
    }
    config[offset / 4] =
        (config[offset / 4] & 0xFFFF0000) | value;
}

void pci_write_config32 (
    const pci_device_t *pci, unsigned offset, uint32_t value
)
{
    assert(pci == &target &&
           (offset == 0x10 || offset == 0x14));
    assert(!(config[1] & 7));
    if (offset == 0x10)
    {
        low_probe = value == UINT32_MAX;
        if (!low_probe && ((config[4] ^ value) & ~15U))
        {
            bar_assignments++;
            if (reject_assignment && value >= APERTURE)
            {
                return;
            }
        }
    }
    else
    {
        high_probe = value == UINT32_MAX;
    }
    if (value != UINT32_MAX)
    {
        config[offset / 4] = value;
    }
}

uint16_t pci_update_command (
    const pci_device_t *pci, uint16_t set, uint16_t clear
)
{
    assert(pci == &target);
    uint16_t command = (config[1] & ~clear) | set;
    pci_write_config16(pci, 4, command);
    return command;
}

const acpi_table_t *acpi_find (
    const char signature[4]
)
{
    if (!strncmp(signature, "FACP", 4))
    {
        return (const void *)dsdt;
    }
    return !strncmp(signature, "MCFG", 4)
               ? (const void *)mcfg
               : NULL;
}

const acpi_table_t *acpi_dsdt (
    const acpi_table_t *fadt
)
{
    return fadt;
}

int boot_acpi_nvs_contains (
    const boot_info_t *boot, uint64_t base, size_t length
)
{
    (void)boot;
    return (base == nvs.gpdi.base &&
            length == nvs.gpdi.size) ||
           (base == nvs.sideband.base &&
            length == nvs.sideband.size) ||
           (base == nvs.mmio32.base &&
            length == nvs.mmio32.size);
}

const mb_tag_t *boot_find (
    const boot_info_t *boot, uint32_t type
)
{
    (void)boot;
    return type == MB_MEMORY_MAP ? (const void *)mmap_tag
                                 : NULL;
}

void *vm_map_physical (
    uint64_t base, size_t size, vm_memory_type_t type
)
{
    if (type == VM_RAM)
    {
        assert(boot_acpi_nvs_contains(NULL, base, size));
        if (base == nvs.gpdi.base)
        {
            return gnvs;
        }
        return base == nvs.sideband.base ? pnva : hbnv;
    }
    if (base == elitebook_touchpad_pad(SIDE, 1) &&
        size == 4)
    {
        return &gpio;
    }
    if (!map_fail &&
        base == (((uint64_t)config[5] << 32) |
                 (config[4] & ~15U)) &&
        size == sizeof(registers) &&
        (config[1] & PCI_COMMAND_MEMORY))
    {
        return registers;
    }
    return NULL;
}

int vm_unmap (
    void *pointer, size_t size
)
{
    (void)pointer;
    (void)size;
    return 1;
}

int dw_i2c_open (
    dw_i2c_t *bus, uint8_t address
)
{
    assert(address == 0x2C && bus->context == registers &&
           registers[0x204 / 4] == 3);
    return 1;
}

void dw_i2c_close (
    dw_i2c_t *bus
)
{
    assert(bus->context == registers);
}

int dw_i2c_transfer (
    dw_i2c_t *bus,
    const uint8_t *out,
    size_t written,
    uint8_t *in,
    size_t requested,
    unsigned timeout
)
{
    (void)bus;
    (void)out;
    (void)written;
    (void)in;
    (void)requested;
    (void)timeout;
    assert(0);
    return 0;
}

void serial_write_char (
    char c
)
{
    putchar(c);
}
void serial_write_string (
    const char *s
)
{
    fputs(s, stdout);
}
void serial_write_hex32 (
    uint32_t n
)
{
    printf("%08x", n);
}
void serial_write_hex64 (
    uint64_t n
)
{
    printf("%016llx", (unsigned long long)n);
}

static void store64 (
    uint8_t *bytes, uint64_t value
)
{
    store32(bytes, value);
    store32(bytes + 4, value >> 32);
}

static void setup (
    uint64_t base, unsigned power
)
{
    memset(config, 0, sizeof(config));
    config[1] = 0x100002;
    config[4] = (uint32_t)base | 4;
    config[5] = base >> 32;
    config[0x2C / 4] = 0x8D84103C;
    config[0x34 / 4] = 0x80;
    config[0x80 / 4] = 1;
    config[0x84 / 4] = power;
    bar_mask = 0xFFFFF004;
    high_mask = UINT32_MAX;
    low_probe = high_probe = 0;
    block_d0 = clear_on_d0 = map_fail = reject_assignment =
        0;
    bar_assignments = 0;
    store64(mmap_tag + 24, 0x100000);
}

static void check (
    const char *name, const char *expected, uint64_t address
)
{
    printf("\n%s\n", name);
    uint64_t before =
        ((uint64_t)config[5] << 32) | (config[4] & ~15U);
    uint16_t command = config[1];
    elitebook_touchpad_capture();
    hid_i2c_pointer_t device = {0};
    const char *error =
        elitebook_touchpad_bind(NULL, &device);
    if (expected)
    {
        assert(error && strstr(error, expected) &&
               !device.transfer);
        puts(error);
    }
    else
    {
        assert(!error && device.transfer);
        assert((((uint64_t)registers[0x244 / 4] << 32) |
                registers[0x240 / 4]) == address);
        device.close(device.context);
    }
    if (!clear_on_d0)
    {
        assert((((uint64_t)config[5] << 32) |
                (config[4] & ~15U)) == before);
    }
    assert((uint16_t)config[1] == command);
}

int main (
    int argc, char **argv
)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    size_t length = fread(dsdt, 1, sizeof(dsdt), file);
    fclose(file);
    const acpi_table_t *table = (const void *)dsdt;
    assert(table->length == length &&
           elitebook_touchpad_nvs(table, &nvs));
    assert(nvs.mmio32.size && nvs.chipset.size);
    store32(gnvs + nvs.gpdi.offset, 1);
    store64(pnva + nvs.sideband.offset, SIDE);
    store32(hbnv + nvs.mmio32.offset, APERTURE);
    store32(hbnv + nvs.mmio32_length.offset, 4096);
    store32(mmap_tag, MB_MEMORY_MAP);
    store32(mmap_tag + 4, sizeof(mmap_tag));
    store32(mmap_tag + 8, 24);
    store32(mcfg + 4, sizeof(mcfg));
    store64(mcfg + 44, 0xE0000000);
    mcfg[55] = 255;

    setup(0x8080020000ULL, 0);
    check("D0, firmware-assigned 64-bit BAR",
          NULL,
          0x8080020000ULL);
    assert(!bar_assignments);

    setup(APERTURE, 3);
    check("D3hot, BAR survives D0", NULL, APERTURE);
    assert(!bar_assignments);

    setup(0, 3);
    check("D3hot, BAR already clear at enumeration",
          NULL,
          APERTURE);
    assert(bar_assignments == 2);

    setup(APERTURE, 0);
    // Simulate the firmware sequence before Kernos gets
    // control.
    config[0x84 / 4] = 3;
    config[4] &= 15;
    config[5] = 0;
    check("Simulated pre-boot _PS3 with matching "
          "D3hot/zero BAR snapshot",
          NULL,
          APERTURE);

    setup(APERTURE + 0x1000, 3);
    clear_on_d0 = 1;
    check("Firmware clears BAR at D0 transition in this "
          "model",
          NULL,
          APERTURE);

    setup(0, 0);
    check("D0, firmware left BAR unassigned",
          NULL,
          APERTURE);

    setup(0, 3);
    block_d0 = 1;
    check("D0 request rejected", "did not enter D0", 0);

    setup(0, 0);
    store64(mmap_tag + 16, APERTURE);
    check("Aperture overlaps boot memory map",
          "no verified aperture",
          0);
    assert(!bar_assignments);
    store64(mmap_tag + 16, 0);

    setup(0, 0);
    reject_assignment = 1;
    check("BAR assignment ignored by PCI function",
          "readback failed",
          0);

    setup(0, 0);
    bar_mask = 0xFFFFFF04;
    check("BAR smaller than LPSS register window",
          "type or size invalid",
          0);

    setup(0, 0);
    map_fail = 1;
    check("Mapping failure rolls back assigned BAR",
          "MMIO mapping failed",
          0);
    assert(bar_assignments == 2);
    puts("EliteBook PCI resource tests passed");
}
