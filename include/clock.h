#ifndef KERNOS_CLOCK_H
#define KERNOS_CLOCK_H

#include <stdint.h>

void clock_init (void);
uint64_t clock_ms (void);

#endif
