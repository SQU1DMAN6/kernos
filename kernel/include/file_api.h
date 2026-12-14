#ifndef KERNOS_FILE_API_H
#define KERNOS_FILE_API_H

#include "user_abi.h"

#define FILE_API_VERSION 1
#define FILE_REQUEST(type)                                 \
    {FILE_API_VERSION, sizeof(type), 0}

enum
{
    FILE_PATH_SNAPSHOT = 1,
    FILE_READ_DIRECTORY = 2
};

typedef struct
{
    user_request_header_t header;
    uint64_t address, capacity;
} file_path_snapshot_t;

typedef struct
{
    user_request_header_t header;
    uint64_t path, cookie, size;
    uint32_t type, readonly;
    char name[256];
} file_directory_t;

_Static_assert(sizeof(file_path_snapshot_t) == 24,
               "PATH request");
_Static_assert(sizeof(file_directory_t) == 296,
               "Directory request");

#endif
