#ifndef KERNOS_RAMFS_H
#define KERNOS_RAMFS_H

#include <stddef.h>

size_t ramfs_data_cost (size_t bytes);
size_t ramfs_node_cost (void);
void ramfs_discard_boot_files (void);

#endif
