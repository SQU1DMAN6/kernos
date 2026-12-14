#include "../include/pci.h"

int pci_memory_bar (
    const pci_device_t *device,
    unsigned offset,
    pci_memory_bar_t *bar
)
{
    *bar = (pci_memory_bar_t){
        .low = pci_read_config32(device, offset)};
    unsigned type = (bar->low >> 1) & 3;
    if (bar->low == UINT32_MAX || (bar->low & 1) ||
        (type && type != 2))
    {
        return 0;
    }
    bar->wide = type == 2;
    if (bar->wide)
    {
        bar->high = pci_read_config32(device, offset + 4);
    }
    bar->base =
        ((uint64_t)bar->high << 32) | (bar->low & ~15U);
    return 1;
}

int pci_probe_bar (
    const pci_device_t *device,
    unsigned offset,
    pci_memory_bar_t *bar
)
{
    if (!pci_memory_bar(device, offset, bar))
    {
        return 0;
    }
    uint16_t command = pci_read_config32(device, 4);
    pci_write_config16(device, 4, command & ~7U);
    if (pci_read_config32(device, 4) & 7U)
    {
        pci_write_config16(device, 4, command);
        return 0;
    }
    pci_write_config32(device, offset, UINT32_MAX);
    if (bar->wide)
    {
        pci_write_config32(device, offset + 4, UINT32_MAX);
    }
    uint32_t low = pci_read_config32(device, offset);
    uint32_t high =
        bar->wide ? pci_read_config32(device, offset + 4)
                  : UINT32_MAX;
    pci_write_config32(device, offset, bar->low);
    if (bar->wide)
    {
        pci_write_config32(device, offset + 4, bar->high);
    }
    pci_write_config16(device, 4, command);

    uint64_t mask = ((uint64_t)high << 32) | (low & ~15U);
    bar->size = ~mask + 1;
    return (low & 15) == (bar->low & 15) &&
           (low & ~15U || bar->wide) && bar->size &&
           !(bar->size & (bar->size - 1)) &&
           !(bar->base & (bar->size - 1)) &&
           pci_read_config32(device, offset) == bar->low &&
           (!bar->wide ||
            pci_read_config32(device, offset + 4) ==
                bar->high);
}

int pci_set_bar (
    const pci_device_t *device,
    unsigned offset,
    const pci_memory_bar_t *bar,
    uint64_t address
)
{
    if (!bar->size || (address & (bar->size - 1)) ||
        (!bar->wide && address > UINT32_MAX) ||
        (pci_read_config32(device, 4) & 7U))
    {
        return 0;
    }
    pci_write_config32(device,
                       offset,
                       (uint32_t)address | (bar->low & 15));
    if (bar->wide)
    {
        pci_write_config32(device,
                           offset + 4,
                           address >> 32);
    }
    pci_memory_bar_t current;
    if (pci_memory_bar(device, offset, &current) &&
        current.base == address)
    {
        return 1;
    }
    pci_write_config32(device, offset, bar->low);
    if (bar->wide)
    {
        pci_write_config32(device, offset + 4, bar->high);
    }
    return 0;
}
