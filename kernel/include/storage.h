#ifndef KERNOS_STORAGE_H
#define KERNOS_STORAGE_H

#include "block.h"
#include "boot.h"

#include <stddef.h>
#include <stdint.h>

typedef enum
{
    STORAGE_DISK,
    STORAGE_PARTITION
} storage_kind_t;
typedef enum
{
    STORAGE_UNKNOWN,
    STORAGE_FAT32
} storage_fs_t;
typedef enum
{
    STORAGE_UNMOUNTED,
    STORAGE_RO,
    STORAGE_RW
} storage_mode_t;

typedef struct
{
    storage_kind_t kind;
    unsigned disk, number;
    block_transport_t transport;
    uint32_t namespace_id;
    uint64_t start_lba, end_lba, sectors;
    uint32_t sector_size;
    uint8_t guid[16], type_guid[16];
    char model[41];
    int table_status, writable;
    storage_fs_t filesystem;
    storage_mode_t mode;
} storage_info_t;

void storage_init (void);
void storage_poll (void);
// Returns 1 for an item, zero at the end, or a negative
// status.
int storage_list (size_t index, storage_info_t *info);
int storage_mount (unsigned partition, int writable);
int storage_unmount (unsigned partition);
int storage_find_uuid (const char *uuid,
                       unsigned *partition);
int storage_alias_root (unsigned partition);
int storage_boot_root (const boot_info_t *boot);
int storage_mount_uuid (const char *uuid, int writable);

#endif
