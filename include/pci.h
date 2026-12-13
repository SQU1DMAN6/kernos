#ifndef PCI_H
#define PCI_H

#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint16_t segment;
    uint8_t bus, slot, function;
    uint16_t vendor, device;
    uint8_t class_code, subclass, interface;
} pci_device_t;

#define PCI_COMMAND_MEMORY 0x0002
#define PCI_COMMAND_MASTER 0x0004
#define PCI_COMMAND_INTX_DISABLE 0x0400

void pci_init (void);
uint32_t pci_read_config32 (const pci_device_t *device,
                            unsigned offset);
void pci_write_config16 (const pci_device_t *device,
                         unsigned offset,
                         uint16_t value);
uint16_t pci_update_command (const pci_device_t *device,
                             uint16_t set,
                             uint16_t clear);
const pci_device_t *pci_device_at (size_t index);
size_t pci_device_count (void);
size_t pci_discovered_count (void);
const char *pci_access_method (void);
const char *pci_device_class (const pci_device_t *device);

#endif
