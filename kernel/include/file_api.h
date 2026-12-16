#ifndef KERNOS_FILE_API_H
#define KERNOS_FILE_API_H

#include "user_abi.h"

#define FILE_API_VERSION 1
#define FILE_REQUEST(type)                                 \
    {FILE_API_VERSION, sizeof(type), 0}

enum
{
    FILE_PATH_SNAPSHOT = 1,
    FILE_READ_DIRECTORY = 2,
    FILE_READ_AT = 3,
    FILE_REVISION = 4,
    FILE_STAGE_BEGIN = 5,
    FILE_STAGE_APPEND = 6,
    FILE_STAGE_COMMIT = 7,
    FILE_STAGE_ABORT = 8,
    FILE_CREATE = 9,
    FILE_MKDIR = 10,
    FILE_DELETE = 11,
    FILE_RMDIR = 12,
    FILE_RENAME = 13,
    FILE_FIND_EXECUTABLE = 14,
    FILE_MOVE_VERIFIED_DELETE = 15,
    FILE_REMOVE_TREE = 16,
    FILE_MOVE_VERIFIED_TREE = 17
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

typedef struct
{
    user_request_header_t header;
    uint64_t handle, offset, address, size;
} file_data_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t path, revision;
} file_revision_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t path, expected_revision;
    uint32_t replace, reserved;
} file_stage_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t path, destination;
} file_path_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t source, destination, source_revision,
        destination_revision;
} file_move_verified_t;

_Static_assert(sizeof(file_move_verified_t) == 40,
               "Verified move request");
_Static_assert(sizeof(file_path_snapshot_t) == 24,
               "PATH request");
_Static_assert(sizeof(file_directory_t) == 296,
               "Directory request");
_Static_assert(sizeof(file_data_request_t) == 40,
               "File data request");
_Static_assert(sizeof(file_revision_request_t) == 24,
               "File revision request");
_Static_assert(sizeof(file_stage_request_t) == 32,
               "Staged save request");
_Static_assert(sizeof(file_path_request_t) == 24,
               "File path request");

#endif
