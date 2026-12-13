#ifndef KERNOS_XHCI_H
#define KERNOS_XHCI_H

#include <stdint.h>

unsigned xhci_init (void);
unsigned xhci_poll (void);
unsigned xhci_keyboard_count (void);
uint64_t xhci_keyboard_reports (void);

typedef struct
{
    uint64_t transfers, decoded, motion, buttons, resets;
} xhci_pointer_stats_t;
xhci_pointer_stats_t xhci_pointer_stats (void);
#endif
