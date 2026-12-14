#include "../include/elitebook_touchpad.h"
#include "../include/clock.h"
#include "../include/disk_endian.h"
#include "../include/i2c_designware.h"
#include "../include/paging.h"
#include "../include/pci.h"
#include "../include/serial.h"

#define LPSS_MAP_SIZE 4096
#define LPSS_RESET 0x204
#define LPSS_REMAP 0x240
#define LPSS_CAPABILITIES 0x2FC
#define LPSS_RESET_RELEASE 3
#define PAD_RX_STATE (1U << 1)
#define PAD_RX_DISABLED (1U << 9)
#define PAD_MODE_MASK (0xFU << 10)

// This file specifies a driver for me very own Melbourne
// High School-issued school laptop, the HP EliteBook.

// Honestly, Mr Gilbert approves of me hacking my own
// computer. So that's what I did. And I came up with this.

static struct
{
    dw_i2c_t bus;
    const pci_device_t *pci;
    uint16_t original_command;
    pci_memory_bar_t original_bar;
    int assigned;
    volatile const uint32_t *pad;
} touchpad;

static uint32_t mmio_read (
    void *context, unsigned offset
)
{
    return *(volatile const uint32_t *)((uint8_t *)context +
                                        offset);
}

static void mmio_write (
    void *context, unsigned offset, uint32_t value
)
{
    *(volatile uint32_t *)((uint8_t *)context + offset) =
        value;
}

static int transfer (
    void *context,
    const uint8_t *output,
    size_t written,
    uint8_t *input,
    size_t requested,
    unsigned timeout_ms
)
{
    return dw_i2c_transfer(context,
                           output,
                           written,
                           input,
                           requested,
                           timeout_ms);
}

static int pending (
    void *context
)
{
    (void)context;
    uint32_t pad = *touchpad.pad;
    return pad != UINT32_MAX && !(pad & PAD_RX_STATE);
}

static void close (
    void *context
)
{
    dw_i2c_t *bus = context;
    dw_i2c_close(bus);
    vm_unmap(bus->context, LPSS_MAP_SIZE);
    if (touchpad.assigned)
    {
        pci_write_config16(touchpad.pci,
                           4,
                           touchpad.original_command & ~7U);
        pci_set_bar(
            touchpad.pci, 0x10, &touchpad.original_bar, 0
        );
    }
    vm_unmap((void *)touchpad.pad, sizeof(*touchpad.pad));
    pci_update_command(touchpad.pci,
                       touchpad.original_command,
                       ~touchpad.original_command);
    touchpad.pad = 0;
}

static const pci_device_t *controller (
    void
)
{
    for (size_t i = 0; i < pci_device_count(); i++)
    {
        const pci_device_t *device = pci_device_at(i);
        if (!device->segment && !device->bus &&
            device->slot == 0x15 && !device->function &&
            device->vendor == 0x8086 &&
            device->device == 0xA878 &&
            pci_read_config32(device, 0x2C) == 0x8D84103C)
        {
            return device;
        }
    }
    return 0;
}

static unsigned pm_capability (
    const pci_device_t *device
)
{
    if (!(pci_read_config32(device, 4) & (1U << 20)))
    {
        return 0;
    }
    unsigned offset =
        pci_read_config32(device, 0x34) & 0xFC;
    for (unsigned i = 0;
         i < 48 && offset >= 0x40 && offset <= 0xF8;
         i++)
    {
        uint32_t cap = pci_read_config32(device, offset);
        if ((cap & 0xFF) == 1)
        {
            return offset + 4;
        }
        offset = (cap >> 8) & 0xFC;
    }
    return 0;
}

static void trace_pci (
    const pci_device_t *pci, const char *stage
)
{
    serial_write_string("[ TOUCHPAD ] PCI ");
    serial_write_string(stage);
    serial_write_string(" command ");
    serial_write_hex32(pci_read_config32(pci, 4) & 0xFFFFU);
    unsigned pm = pm_capability(pci);
    serial_write_string(" PMCSR ");
    if (pm)
    {
        serial_write_hex32(pci_read_config32(pci, pm) &
                           0xFFFFU);
    }
    else
    {
        serial_write_string("unavailable");
    }
    serial_write_string(" BAR0 low/high ");
    serial_write_hex32(pci_read_config32(pci, 0x10));
    serial_write_char('/');
    serial_write_hex32(pci_read_config32(pci, 0x14));
    serial_write_char('\n');
}

void elitebook_touchpad_capture (
    void
)
{
    const pci_device_t *pci = controller();
    if (pci)
    {
        trace_pci(pci, "enumerated");
        serial_write_string(
            "[ TOUCHPAD ] Pre-kernel _PS3 history "
            "unavailable; kernel does not invoke _PS3\n"
        );
    }
}

static int power_on (
    const pci_device_t *device
)
{
    unsigned offset = pm_capability(device);
    if (!offset)
    {
        return 1;
    }
    uint32_t pm = pci_read_config32(device, offset);
    if (pm == UINT32_MAX)
    {
        return 0;
    }
    if (pm & 3)
    {
        pci_write_config16(device, offset, pm & 0x7FFCU);
        uint64_t start = clock_ms();
        while (clock_ms() - start < 10)
        {
            __asm__ volatile("pause");
        }
    }
    return !(pci_read_config32(device, offset) & 3);
}

static int firmware_resources (
    elitebook_nvs_t *nvs
)
{
    const acpi_table_t *fadt = acpi_find("FACP");
    return fadt &&
           elitebook_touchpad_nvs(acpi_dsdt(fadt), nvs);
}

static int overlap (
    uint64_t address,
    uint64_t size,
    uint64_t base,
    uint64_t length
)
{
    if (!length)
    {
        return 0;
    }
    return address < base ? size > base - address
                          : length > address - base;
}

static int occupied (
    const boot_info_t *boot,
    const pci_device_t *target,
    uint64_t address,
    uint64_t size
)
{
    const mb_tag_t *tag = boot_find(boot, MB_MEMORY_MAP);
    if (!tag || tag->size < 16 ||
        pci_discovered_count() != pci_device_count())
    {
        return 1;
    }
    const uint8_t *bytes = (const uint8_t *)tag;
    unsigned stride = le32(bytes + 8);
    if (stride < 24 || (tag->size - 16) % stride)
    {
        return 1;
    }
    for (size_t i = 16; i < tag->size; i += stride)
    {
        if (overlap(address,
                    size,
                    le64(bytes + i),
                    le64(bytes + i + 8)))
        {
            return 1;
        }
    }

    // Exclude chipset ranges and PCI ECAM even when the
    // boot map omits I/O apertures.
    if (address + size > 0xFEC00000ULL)
    {
        return 1;
    }
    const acpi_table_t *mcfg = acpi_find("MCFG");
    if (!mcfg || mcfg->length < sizeof(*mcfg) + 8 ||
        (mcfg->length - sizeof(*mcfg) - 8) % 16)
    {
        return 1;
    }
    const uint8_t *entries = (const uint8_t *)(mcfg + 1);
    for (unsigned i = 8; i < mcfg->length - sizeof(*mcfg);
         i += 16)
    {
        unsigned last = entries[i + 11];
        if (overlap(address,
                    size,
                    le64(entries + i),
                    ((uint64_t)last + 1) << 20))
        {
            return 1;
        }
    }

    for (size_t i = 0; i < pci_device_count(); i++)
    {
        const pci_device_t *pci = pci_device_at(i);
        unsigned header =
            (pci_read_config32(pci, 0x0C) >> 16) & 0x7F;
        if (header > 1)
        {
            return 1;
        }
        for (unsigned index = 0; index < (header ? 2U : 6U);
             index++)
        {
            pci_memory_bar_t bar;
            unsigned offset = 0x10 + 4 * index;
            if (!pci_memory_bar(pci, offset, &bar))
            {
                continue;
            }
            // The actual assigned extent cannot exceed the
            // natural alignment of its base.
            if (!(pci == target && !index) && bar.base &&
                overlap(address,
                        size,
                        bar.base,
                        bar.base & -bar.base))
            {
                return 1;
            }
            index += bar.wide;
        }
        unsigned rom =
            pci_read_config32(pci, header ? 0x38 : 0x30);
        uint32_t base = rom & ~0x7FFU;
        if ((rom & 1) && base &&
            overlap(address, size, base, base & -base))
        {
            return 1;
        }
        if (header && (pci_read_config32(pci, 4) &
                       PCI_COMMAND_MEMORY))
        {
            for (unsigned offset = 0x20; offset <= 0x24;
                 offset += 4)
            {
                uint32_t window =
                    pci_read_config32(pci, offset);
                uint64_t first =
                    (uint64_t)(window & 0xFFF0U) << 16;
                uint64_t last =
                    (window & 0xFFF00000U) | 0xFFFFFU;
                if (offset == 0x24 && (window & 15) == 1)
                {
                    first |=
                        (uint64_t)pci_read_config32(pci,
                                                    0x28)
                        << 32;
                    last |=
                        (uint64_t)pci_read_config32(pci,
                                                    0x2C)
                        << 32;
                }
                if (first <= last &&
                    overlap(address,
                            size,
                            first,
                            last - first + 1))
                {
                    return 1;
                }
            }
        }
    }
    return 0;
}

static uint64_t allocate_bar (
    const boot_info_t *boot,
    const pci_device_t *pci,
    const elitebook_nvs_t *nvs,
    uint64_t size
)
{
    if (!nvs->mmio32.size || !nvs->chipset.size ||
        !boot_acpi_nvs_contains(boot,
                                nvs->mmio32.base,
                                nvs->mmio32.size) ||
        !boot_acpi_nvs_contains(boot,
                                nvs->chipset.base,
                                nvs->chipset.size))
    {
        return 0;
    }
    const uint8_t *bytes = vm_map_physical(
        nvs->chipset.base, nvs->chipset.size, VM_RAM
    );
    if (!bytes)
    {
        return 0;
    }
    unsigned chipset = le16(bytes + nvs->chipset.offset);
    vm_unmap((void *)bytes, nvs->chipset.size);
    bytes = vm_map_physical(nvs->mmio32.base,
                            nvs->mmio32.size,
                            VM_RAM);
    if (!bytes)
    {
        return 0;
    }
    uint64_t base = le32(bytes + nvs->mmio32.offset);
    uint64_t end =
        base + le32(bytes + nvs->mmio32_length.offset);
    vm_unmap((void *)bytes, nvs->mmio32.size);
    if (chipset == 4)
    {
        // Reproduce the PC00._CRS non-prefetchable
        // window adjustment from the captured 8D84 AML.
        const pci_device_t *mc = 0;
        for (size_t i = 0; i < pci_device_count(); i++)
        {
            const pci_device_t *entry = pci_device_at(i);
            if (!entry->segment && !entry->bus &&
                !entry->slot && !entry->function &&
                entry->vendor == 0x8086)
            {
                mc = entry;
                break;
            }
        }
        uint32_t mch = mc ? pci_read_config32(mc, 0x48) : 0;
        if (!(mch & 1) || mch == UINT32_MAX ||
            !(mch & ~0x7FFFU))
        {
            return 0;
        }
        uint64_t physical =
            (mch & ~0x7FFFU) + UINT64_C(0x6DAC);
        const volatile uint32_t *window =
            vm_map_physical(physical, 4, VM_DEVICE);
        if (!window)
        {
            return 0;
        }
        uint32_t limits = *window;
        vm_unmap((void *)window, 4);
        if (limits == UINT32_MAX)
        {
            return 0;
        }
        uint64_t first = (uint64_t)(limits & 0xFFFFU) << 16;
        uint64_t last = ((uint64_t)(limits >> 16) + 1)
                        << 16;
        if (first > base)
        {
            end = first < end ? first : end;
        }
        else
        {
            base = last > base ? last : base;
        }
    }
    serial_write_string(
        "[ TOUCHPAD ] Firmware PCI aperture "
    );
    serial_write_hex64(base);
    serial_write_char('/');
    serial_write_hex64(end);
    serial_write_char('\n');
    if (base < 0x100000 || end > (1ULL << 32) ||
        end <= base || end - base < size)
    {
        return 0;
    }
    if (!boot_acpi_nvs_contains(boot,
                                nvs->sideband.base,
                                nvs->sideband.size))
    {
        return 0;
    }
    bytes = vm_map_physical(nvs->sideband.base,
                            nvs->sideband.size,
                            VM_RAM);
    if (!bytes)
    {
        return 0;
    }
    uint64_t sideband = le64(bytes + nvs->sideband.offset);
    vm_unmap((void *)bytes, nvs->sideband.size);
    if (!elitebook_touchpad_pad(sideband, 1))
    {
        return 0;
    }
    for (unsigned i = 0; i < 2048; i++)
    {
        uint64_t candidate =
            ((end - size) & ~(size - 1)) - i * size;
        if (candidate < base || candidate >= end)
        {
            break;
        }
        if (!overlap(
                candidate, size, sideband, 0x10000000
            ) &&
            !occupied(boot, pci, candidate, size))
        {
            return candidate;
        }
    }
    return 0;
}

static const char *resolve_pin (
    const boot_info_t *boot, const elitebook_nvs_t *profile
)
{
    elitebook_nvs_t nvs = *profile;
    if (!boot_acpi_nvs_contains(boot,
                                nvs.gpdi.base,
                                nvs.gpdi.size) ||
        !boot_acpi_nvs_contains(boot,
                                nvs.sideband.base,
                                nvs.sideband.size))
    {
        return "GNVS or PNVA is outside ACPI NVS memory";
    }

    const uint8_t *bytes = vm_map_physical(nvs.gpdi.base,
                                           nvs.gpdi.size,
                                           VM_RAM);
    if (!bytes)
    {
        return "GNVS mapping failed";
    }
    uint32_t gpdi = le32(bytes + nvs.gpdi.offset);
    unsigned wiring = bytes[nvs.wiring.offset];
    vm_unmap((void *)bytes, nvs.gpdi.size);
    if (wiring > 1)
    {
        return "unknown TPDM firmware wiring";
    }
    serial_write_string(
        wiring ? "[ TOUCHPAD ] _CRS interrupt resource: "
                 "level active-low\n"
               : "[ TOUCHPAD ] _CRS GPIO resource: level "
                 "active-low\n"
    );
    bytes = vm_map_physical(nvs.sideband.base,
                            nvs.sideband.size,
                            VM_RAM);
    if (!bytes)
    {
        return "PNVA mapping failed";
    }
    uint64_t sideband = le64(bytes + nvs.sideband.offset);
    vm_unmap((void *)bytes, nvs.sideband.size);
    uint64_t pin = elitebook_touchpad_pad(sideband, gpdi);
    if (!pin)
    {
        return "invalid GPDI pad";
    }
    touchpad.pad = vm_map_physical(pin,
                                   sizeof(*touchpad.pad),
                                   VM_DEVICE);
    if (!touchpad.pad)
    {
        return "GPIO mapping failed";
    }
    uint32_t config = *touchpad.pad;
    if (config == UINT32_MAX ||
        (config & (PAD_RX_DISABLED | PAD_MODE_MASK)))
    {
        vm_unmap((void *)touchpad.pad,
                 sizeof(*touchpad.pad));
        touchpad.pad = 0;
        return "GPIO receiver unavailable";
    }
    serial_write_string("[ TOUCHPAD ] GPDI ");
    serial_write_hex32(gpdi);
    serial_write_string(" PADCFG ");
    serial_write_hex64(pin);
    serial_write_char('\n');
    return 0;
}

const char *elitebook_touchpad_bind (
    const boot_info_t *boot, hid_i2c_pointer_t *device
)
{
    const pci_device_t *pci = controller();
    if (!pci)
    {
        return 0;
    }
    elitebook_nvs_t nvs;
    if (!firmware_resources(&nvs))
    {
        return "8D84 firmware resources unavailable";
    }
    uint16_t old_command = pci_read_config32(pci, 4);
    const char *error = 0;
    void *mmio = 0;
    pci_memory_bar_t resource = {0};
    uint64_t bar = 0;
    int assigned = 0;
    trace_pci(pci, "before D0");
    int awake = power_on(pci);
    trace_pci(pci, "after D0 request");
    if (!awake)
    {
        return "DesignWare PCI function did not enter D0";
    }
    if (!pci_probe_bar(pci, 0x10, &resource) ||
        resource.size < LPSS_MAP_SIZE ||
        resource.size > 0x10000)
    {
        return "DesignWare BAR type or size invalid";
    }
    bar = resource.base;
    if (!bar)
    {
        bar = allocate_bar(boot, pci, &nvs, resource.size);
        if (!bar)
        {
            return "DesignWare BAR unassigned; no verified "
                   "aperture";
        }
        pci_write_config16(pci, 4, old_command & ~7U);
        if (!pci_set_bar(pci, 0x10, &resource, bar))
        {
            pci_write_config16(pci, 4, old_command);
            return "DesignWare BAR assignment readback "
                   "failed";
        }
        assigned = 1;
        trace_pci(pci, "after kernel BAR assignment");
    }
    error = resolve_pin(boot, &nvs);
    if (!error &&
        (!(pci_update_command(pci,
                              PCI_COMMAND_MEMORY |
                                  PCI_COMMAND_INTX_DISABLE,
                              PCI_COMMAND_MASTER) &
           PCI_COMMAND_MEMORY) ||
         !(mmio = vm_map_physical(bar,
                                  LPSS_MAP_SIZE,
                                  VM_DEVICE))))
    {
        error = "DesignWare MMIO mapping failed";
    }
    if (!error)
    {
        uint32_t caps = mmio_read(mmio, LPSS_CAPABILITIES);
        if (caps == UINT32_MAX || (caps & 0xF0))
        {
            error = "LPSS I2C capability unavailable";
        }
        else
        {
            mmio_write(mmio, LPSS_RESET, 0);
            mmio_write(mmio,
                       LPSS_RESET,
                       LPSS_RESET_RELEASE);
            mmio_write(mmio, LPSS_REMAP, bar);
            mmio_write(mmio, LPSS_REMAP + 4, bar >> 32);
            touchpad.bus = (dw_i2c_t){.context = mmio,
                                      .read = mmio_read,
                                      .write = mmio_write};
            if (dw_i2c_open(&touchpad.bus, 0x2C))
            {
                touchpad.pci = pci;
                touchpad.original_command = old_command;
                touchpad.original_bar = resource;
                touchpad.assigned = assigned;
                *device = (hid_i2c_pointer_t){
                    .context = &touchpad.bus,
                    .transfer = transfer,
                    .pending = pending,
                    .close = close};
                serial_write_string(
                    "[ TOUCHPAD ] DesignWare I2C0 BAR "
                );
                serial_write_hex64(bar);
                serial_write_char('\n');
                return 0;
            }
            error =
                "DesignWare controller did not initialise";
        }
    }
    if (mmio)
    {
        vm_unmap(mmio, LPSS_MAP_SIZE);
    }
    if (assigned)
    {
        pci_write_config16(pci, 4, old_command & ~7U);
        pci_set_bar(pci, 0x10, &resource, 0);
    }
    pci_update_command(pci, old_command, ~old_command);
    if (touchpad.pad)
    {
        vm_unmap((void *)touchpad.pad,
                 sizeof(*touchpad.pad));
        touchpad.pad = 0;
    }
    return error;
}
