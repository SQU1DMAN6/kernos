#ifndef KERNOS_USER_MEMORY_H
#define KERNOS_USER_MEMORY_H

#include "user_abi.h"

#define USER_MEMORY_VERSION 1U
#define USER_MEMORY_LIMIT (192ULL * 1024 * 1024)

enum
{
    USER_MEMORY_ALLOCATE = 1,
    USER_MEMORY_FREE = 2
};

typedef struct
{
    user_request_header_t header;
    uint64_t value;
} user_memory_request_t;

_Static_assert(sizeof(user_memory_request_t) == 16,
               "Memory request");

#endif
