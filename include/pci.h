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

void pci_init (void);
const pci_device_t *pci_device_at (size_t index);
size_t pci_device_count (void);
size_t pci_discovered_count (void);
const char *pci_access_method (void);
const char *pci_device_class (const pci_device_t *device);

#endif
