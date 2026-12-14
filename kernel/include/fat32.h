#ifndef KERNOS_FAT32_H
#define KERNOS_FAT32_H

#include "block.h"
#include "vfs.h"

int fat32_probe (const block_device_t *partition);
int fat32_mount (const block_device_t *partition,
                 int writable,
                 const fs_ops_t **ops,
                 void **context);

#endif
