#ifndef KERNOS_STORAGE_API_H
#define KERNOS_STORAGE_API_H

#include "user_abi.h"

#define STORAGE_API_VERSION 1U
#define STORAGE_REQUEST(type)                              \
    {STORAGE_API_VERSION, sizeof(type), 0}
#define PARTUUID_BYTES 37

enum
{
    STORAGE_LIST_V1 = 1,
    STORAGE_AUTOMOUNT_V1 = 2
};

typedef struct
{
    user_request_header_t header;
    uint64_t index, capacity_bytes;
    uint32_t disk, partition, kind, transport;
    uint32_t filesystem, mode, sector_size, writable;
    int32_t probe_status;
    uint32_t reserved;
    uint8_t guid[16];
    char model[48];
} storage_list_request_t;

typedef struct
{
    user_request_header_t header;
    uint32_t writable;
    char uuid[PARTUUID_BYTES];
    uint8_t reserved[7];
} storage_mount_request_t;

_Static_assert(sizeof(storage_list_request_t) == 128,
               "Storage inventory request");
_Static_assert(sizeof(storage_mount_request_t) == 56,
               "Boot mount request");

#endif
