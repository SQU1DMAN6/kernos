#ifndef KERNOS_ADMIN_API_H
#define KERNOS_ADMIN_API_H

#include "user_abi.h"

#define ADMIN_API_VERSION 1U
#define ADMIN_REQUEST(type)                                \
    {ADMIN_API_VERSION, sizeof(type), 0}

enum
{
    ADMIN_SUBMIT = 1,
    ADMIN_STATUS = 2,
    ADMIN_CANCEL = 3,
};

enum
{
    ADMIN_TERMINATE = 1,
    ADMIN_POWEROFF = 2,
    ADMIN_REBOOT = 3,
};

typedef struct
{
    user_request_header_t header;
    uint64_t target;
    uint32_t action, reserved;
} admin_submit_t;

typedef struct
{
    user_request_header_t header;
    uint64_t request;
} admin_status_t;

_Static_assert(sizeof(admin_submit_t) == 24,
               "Administrator action request");
_Static_assert(sizeof(admin_status_t) == 16,
               "Administrator status request");

#endif
