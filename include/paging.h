#ifndef PAGING_H
#define PAGING_H

#include <stdint.h>

// Map a framebuffer whose physical range extends above 4
// GiB.
volatile uint8_t *map_high_framebuffer (uint64_t address,
                                        uint64_t size);

#endif
