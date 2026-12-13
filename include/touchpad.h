#ifndef KERNOS_TOUCHPAD_H
#define KERNOS_TOUCHPAD_H

#include "boot.h"

typedef struct
{
    const char *status;
    uint64_t reports, ignored, errors, resets;
} touchpad_stats_t;

void touchpad_init (const boot_info_t *boot);
void touchpad_poll (void);
touchpad_stats_t touchpad_stats (void);

#endif
