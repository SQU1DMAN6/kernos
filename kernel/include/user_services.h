#ifndef KERNOS_USER_SERVICES_H
#define KERNOS_USER_SERVICES_H

#include "file_ops.h"
#include "process_api.h"
#include "system.h"

enum
{
    USER_FILE_OPEN = 5,
    USER_FILE_READ,
    USER_FILE_CLOSE,
    USER_FILE_STAT,
    USER_PATH,
    USER_FILE_SAVE,
    USER_TERMINAL_STATE,
    USER_TERMINAL_ALTERNATE,
    USER_TERMINAL_PRESENT,
    USER_TERMINAL_KEY,
    USER_SPAWN,
    USER_WAIT,
    USER_YIELD,
    USER_EVENT,
    USER_FOCUS,
    USER_SURFACE
};

typedef struct
{
    const void *data;
    size_t size;
    uint64_t replace;
} user_save_request_t;

#endif
