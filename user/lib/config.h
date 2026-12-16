#ifndef KERNOS_CONFIG_H
#define KERNOS_CONFIG_H

#include <stddef.h>

// Reads NUL-free text into storage including a final NUL.
// Returns the length, or a negative Kernos status.
int config_read (const char *path,
                 char *text,
                 size_t capacity);

#endif
