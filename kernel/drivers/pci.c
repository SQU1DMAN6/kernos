#include "../include/pci.h"
#include "../include/acpi.h"
#include "../include/io.h"
#include "../include/paging.h"

#define CONFIG_ADDRESS 0xCF8
#define CONFIG_DATA 0xCFC
#define MAX_DEVICES 256

typedef struct
{
    uint64_t base;
    uint16_t segment;
    uint8_t first_bus, last_bus;
    uint32_t reserved;
} __attribute__((packed)) ecam_entry_t;

typedef struct
{
    volatile uint8_t *ecam;
    uint16_t segment;
    unsigned first_bus, last_bus;
} config_region_t;

static pci_device_t devices[MAX_DEVICES];
static volatile uint8_t *config_windows[MAX_DEVICES];
static size_t stored, discovered;
static int using_ecam, using_ports;

static uint32_t config_read (
    const config_region_t *region,
    unsigned bus,
    unsigned slot,
    unsigned function,
    unsigned offset
)
{
    if (region->ecam)
    {
        size_t address =
            ((size_t)(bus - region->first_bus) << 20) |
            (slot << 15) | (function << 12) | offset;
        return *(const volatile uint32_t *)(region->ecam +
                                            address);
    }
    uint32_t address = 0x80000000U | (bus << 16) |
                       (slot << 11) | (function << 8) |
                       offset;
    write_port32(CONFIG_ADDRESS, address);
    return read_port32(CONFIG_DATA);
}

static void scan (
    const config_region_t *region
)
{
    for (unsigned bus = region->first_bus;
         bus <= region->last_bus;
         bus++)
    {
        for (unsigned slot = 0; slot < 32; slot++)
        {
            uint32_t id =
                config_read(region, bus, slot, 0, 0);
            if ((uint16_t)id == 0xFFFF || !(uint16_t)id)
                continue;

            uint32_t header =
                config_read(region, bus, slot, 0, 0x0C);
            unsigned functions =
                header & (1U << 23) ? 8 : 1;
            for (unsigned function = 0;
                 function < functions;
                 function++)
            {
                if (function)
                    id = config_read(
                        region, bus, slot, function, 0
                    );
                if ((uint16_t)id == 0xFFFF || !(uint16_t)id)
                    continue;

                discovered++;
                if (stored == MAX_DEVICES)
                    continue;

                uint32_t class = config_read(
                    region, bus, slot, function, 8
                );
                if (region->ecam)
                {
                    size_t offset =
                        ((size_t)(bus - region->first_bus)
                         << 20) |
                        (slot << 15) | (function << 12);
                    config_windows[stored] =
                        region->ecam + offset;
                }
                devices[stored++] = (pci_device_t){
                    .segment = region->segment,
                    .bus = bus,
                    .slot = slot,
                    .function = function,
                    .vendor = id,
                    .device = id >> 16,
                    .class_code = class >> 24,
                    .subclass = class >> 16,
                    .interface = class >> 8,
                };
            }
        }
    }
}

void pci_init (
    void
)
{
    const acpi_table_t *mcfg = acpi_find("MCFG");
    size_t header_size = sizeof(acpi_table_t) + 8;
    // A successful ECAM mapping covers all buses advertised
    // in that region. Fall back to ports for any unmapped
    // buses on segment zero.
    uint8_t mapped[256] = {0};
    if (mcfg && mcfg->length >= header_size &&
        (mcfg->length - header_size) %
                sizeof(ecam_entry_t) ==
            0)
    {
        const ecam_entry_t *entries =
            (const void *)((const uint8_t *)mcfg +
                           header_size);
        size_t count =
            (mcfg->length - header_size) / sizeof(*entries);
        for (size_t i = 0; i < count; i++)
        {
            ecam_entry_t entry = entries[i];
            if (!entry.base ||
                (entry.base & ((1ULL << 20) - 1)) ||
                entry.first_bus > entry.last_bus ||
                entry.base >
                    UINT64_MAX -
                        ((uint64_t)entry.first_bus << 20))
                continue;

            uint64_t physical =
                entry.base +
                ((uint64_t)entry.first_bus << 20);
            size_t length = (size_t)(entry.last_bus -
                                     entry.first_bus + 1)
                            << 20;
            volatile uint8_t *ecam = vm_map_physical(
                physical, length, VM_DEVICE
            );
            if (!ecam)
                continue;

            config_region_t region = {ecam,
                                      entry.segment,
                                      entry.first_bus,
                                      entry.last_bus};
            scan(&region);
            using_ecam = 1;
            if (entry.segment == 0)
            {
                for (unsigned bus = region.first_bus;
                     bus <= region.last_bus;
                     bus++)
                    mapped[bus] = 1;
            }
        }
    }

    uint32_t previous = read_port32(CONFIG_ADDRESS);
    write_port32(CONFIG_ADDRESS, 0x80000000);
    int ports_present =
        read_port32(CONFIG_ADDRESS) == 0x80000000;
    if (ports_present)
    {
        for (unsigned bus = 0; bus < 256; bus++)
        {
            if (mapped[bus])
                continue;
            config_region_t region = {.first_bus = bus,
                                      .last_bus = bus};
            scan(&region);
            using_ports = 1;
        }
        write_port32(CONFIG_ADDRESS, previous);
    }
}

const pci_device_t *pci_device_at (
    size_t index
)
{
    return index < stored ? &devices[index] : 0;
}

size_t pci_device_count (
    void
)
{
    return stored;
}

size_t pci_discovered_count (
    void
)
{
    return discovered;
}

const char *pci_access_method (
    void
)
{
    if (using_ecam)
        return using_ports ? "ECAM and configuration ports"
                           : "ECAM";
    return using_ports ? "configuration ports"
                       : "unavailable";
}

const char *pci_device_class (
    const pci_device_t *device
)
{
    switch (device->class_code)
    {
    case 1:
        return "Storage";
    case 2:
        return "Network";
    case 3:
        return "Display";
    case 4:
        return "Multimedia";
    case 6:
        return "Bridge";
    case 0x0C:
        return device->subclass == 3 ? "USB" : "Serial bus";
    default:
        return "Other";
    }
}

static uint32_t port_config_address (
    const pci_device_t *device, unsigned offset
)
{
    return 0x80000000U | ((uint32_t)device->bus << 16) |
           (device->slot << 11) | (device->function << 8) |
           offset;
}

uint32_t pci_read_config32 (
    const pci_device_t *device, unsigned offset
)
{
    volatile uint8_t *window =
        config_windows[device - devices];
    if (offset >= 256 || (offset & 3))
        return UINT32_MAX;
    if (window)
        return *(volatile uint32_t *)(window + offset);

    uint32_t saved = read_port32(CONFIG_ADDRESS);
    write_port32(CONFIG_ADDRESS,
                 port_config_address(device, offset));
    uint32_t value = read_port32(CONFIG_DATA);
    write_port32(CONFIG_ADDRESS, saved);
    return value;
}

uint16_t pci_update_command (
    const pci_device_t *device, uint16_t set, uint16_t clear
)
{
    volatile uint8_t *window =
        config_windows[device - devices];
    // Use a word access so PCI Status write-one-to-clear
    // bits are untouched.
    if (window)
    {
        volatile uint16_t *command =
            (volatile uint16_t *)(window + 4);
        *command = (*command & ~clear) | set;
        return *command;
    }

    uint32_t saved = read_port32(CONFIG_ADDRESS);
    write_port32(CONFIG_ADDRESS,
                 port_config_address(device, 4));
    write_port16(CONFIG_DATA,
                 (read_port16(CONFIG_DATA) & ~clear) | set);
    uint16_t value = read_port16(CONFIG_DATA);
    write_port32(CONFIG_ADDRESS, saved);
    return value;
}

void pci_write_config16 (
    const pci_device_t *device,
    unsigned offset,
    uint16_t value
)
{
    if (offset >= 256 || (offset & 1))
    {
        return;
    }
    volatile uint8_t *window =
        config_windows[device - devices];
    if (window)
    {
        *(volatile uint16_t *)(window + offset) = value;
        return;
    }

    uint32_t saved = read_port32(CONFIG_ADDRESS);
    write_port32(CONFIG_ADDRESS,
                 port_config_address(device, offset & ~3U));
    write_port16(CONFIG_DATA + (offset & 2), value);
    write_port32(CONFIG_ADDRESS, saved);
}

void pci_write_config32 (
    const pci_device_t *device, unsigned offset, uint32_t value
)
{
    if (offset >= 256 || (offset & 3))
    {
        return;
    }
    volatile uint8_t *window = config_windows[device - devices];
    if (window)
    {
        *(volatile uint32_t *)(window + offset) = value;
        return;
    }
    uint32_t saved = read_port32(CONFIG_ADDRESS);
    write_port32(CONFIG_ADDRESS, port_config_address(device, offset));
    write_port32(CONFIG_DATA, value);
    write_port32(CONFIG_ADDRESS, saved);
}
