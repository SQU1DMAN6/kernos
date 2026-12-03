#ifndef KERNOS_XHCI_H
#define KERNOS_XHCI_H

#include <stdint.h>

unsigned xhci_init (void);
unsigned xhci_poll (void);
unsigned xhci_keyboard_count (void);
uint64_t xhci_keyboard_reports (void);

#endif
