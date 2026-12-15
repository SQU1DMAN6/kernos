#ifndef KERNOS_USER_ABI_H
#define KERNOS_USER_ABI_H

#include <stdint.h>

enum
{
    USER_GRAPHICS_V1 = 21,
    USER_PROCESS_V1 = 22,
    USER_FILE_V1 = 23,
    USER_MEMORY_V1 = 24
};

typedef struct
{
    uint16_t version, size;
    uint32_t flags;
} user_request_header_t;

_Static_assert(sizeof(user_request_header_t) == 8,
               "User request header layout");

#endif
