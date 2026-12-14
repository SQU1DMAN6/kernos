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

// Honestly, Mr Gilbert approves of me hacking my own computer.
// So that's what I did. And I came up with this.

static struct
{
    dw_i2c_t bus;
    const pci_device_t *pci;
    uint16_t original_command;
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

static int power_on (
    const pci_device_t *device
)
{
    if (!(pci_read_config32(device, 4) & (1U << 20)))
    {
        return 1;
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
            uint32_t pm =
                pci_read_config32(device, offset + 4);
            if (pm == UINT32_MAX)
            {
                return 0;
            }
            if (pm & 3)
            {
                // Preserve the fields other than power
                // state and PME.
                pci_write_config16(device,
                                   offset + 4,
                                   pm & 0x7EF8U);
                uint64_t start = clock_ms();
                while (clock_ms() - start < 10)
                {
                    __asm__ volatile("pause");
                }
            }
            return !(pci_read_config32(device, offset + 4) &
                     3);
        }
        offset = (cap >> 8) & 0xFC;
    }
    return 1;
}

static uint64_t controller_bar (
    const pci_device_t *device
)
{
    uint32_t bar = pci_read_config32(device, 0x10);
    unsigned type = (bar >> 1) & 3;
    if (bar == UINT32_MAX || (bar & 1) ||
        (type && type != 2))
    {
        return 0;
    }
    uint64_t physical = bar & ~0xFULL;
    if (type == 2)
    {
        physical |=
            (uint64_t)pci_read_config32(device, 0x14) << 32;
    }
    return physical >= PAGE_SIZE &&
                   !(physical & (PAGE_SIZE - 1))
               ? physical
               : 0;
}

static const char *resolve_pin (
    const boot_info_t *boot
)
{
    const acpi_table_t *fadt = acpi_find("FACP");
    elitebook_nvs_t nvs;
    if (!fadt ||
        !elitebook_touchpad_nvs(acpi_dsdt(fadt), &nvs))
    {
        return "8D84 DSDT GNVS layout unavailable";
    }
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
    vm_unmap((void *)bytes, nvs.gpdi.size);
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
    const char *error = resolve_pin(boot);
    if (error)
    {
        return error;
    }

    uint16_t old_command = pci_read_config32(pci, 4);
    uint64_t bar = power_on(pci) ? controller_bar(pci) : 0;
    void *mmio = 0;
    if (!bar)
    {
        error = "DesignWare BAR unavailable";
    }
    else if (!(pci_update_command(
                   pci,
                   PCI_COMMAND_MEMORY |
                       PCI_COMMAND_INTX_DISABLE,
                   PCI_COMMAND_MASTER
               ) &
               PCI_COMMAND_MEMORY) ||
             !(mmio = vm_map_physical(bar,
                                      LPSS_MAP_SIZE,
                                      VM_DEVICE)))
    {
        error = "DesignWare MMIO mapping failed";
    }
    else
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
    pci_update_command(pci, old_command, ~old_command);
    vm_unmap((void *)touchpad.pad, sizeof(*touchpad.pad));
    touchpad.pad = 0;
    return error;
}
