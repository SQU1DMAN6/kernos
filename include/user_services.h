#ifndef KERNOS_USER_SERVICES_H
#define KERNOS_USER_SERVICES_H

#include "file_ops.h"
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
    uint64_t vector, error, rip, address;
    int32_t status, faulted;
} user_exit_t;

enum
{
    INPUT_KEY = 1,
    INPUT_POINTER,
    INPUT_RESET,
    INPUT_PRESS = 1,
    INPUT_REPEAT = 2,
    INPUT_SHIFT = 1,
    INPUT_CTRL = 2,
    INPUT_ALT = 4,
    INPUT_SUPER = 8
};

typedef struct
{
    uint32_t type, code, flags, modifiers;
    int32_t x, y, wheel;
    uint32_t buttons;
} user_event_t;

typedef struct
{
    const void *data;
    size_t size;
    uint64_t replace;
} user_save_request_t;

#endif
