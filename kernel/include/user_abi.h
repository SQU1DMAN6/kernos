#ifndef KERNOS_USER_ABI_H
#define KERNOS_USER_ABI_H

#include <stdint.h>

enum
{
    USER_GRAPHICS_V1 = 21,
    USER_PROCESS_V1 = 22,
    USER_FILE_V1 = 23,
    USER_MEMORY_V1 = 24,
    USER_STORAGE_V1 = 25,
    USER_TTY_V1 = 26,
    USER_INSPECT_V1 = 27,
    USER_ADMIN_V1 = 28
};

typedef struct
{
    uint16_t version, size;
    uint32_t flags;
} user_request_header_t;

_Static_assert(sizeof(user_request_header_t) == 8,
               "User request header layout");

#endif
