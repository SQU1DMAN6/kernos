#ifndef KERNOS_PROCESS_API_H
#define KERNOS_PROCESS_API_H

#include "user_abi.h"

#define PROCESS_API_VERSION 1U
#define PROCESS_REQUEST(type)                              \
    {PROCESS_API_VERSION, sizeof(type), 0}

enum
{
    PROCESS_SPAWN = 1,
    PROCESS_WAIT = 2,
    PROCESS_YIELD = 3,
    PROCESS_EVENT = 4,
    PROCESS_FOCUS = 5,
    PROCESS_ROUTE_INPUT = 6,
    PROCESS_FORWARD_EVENT = 7,
    PROCESS_TERMINATE = 8,
    PROCESS_IDLE = 9,
    PROCESS_SPAWN_ARGS = 10
};

typedef struct
{
    uint64_t vector, error, rip, address;
    int32_t status, faulted;
} user_exit_t;

enum
{
    INPUT_KEY = 1,
    INPUT_POINTER = 2,
    INPUT_RESET = 3,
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
    user_request_header_t header;
    uint64_t path;
} process_spawn_request_t;

#define PROCESS_ARGUMENT_LIMIT 8

typedef struct
{
    user_request_header_t header;
    uint64_t path;
    uint32_t count, reserved;
    uint64_t arguments[PROCESS_ARGUMENT_LIMIT];
} process_arguments_t;

_Static_assert(sizeof(process_arguments_t) == 88,
               "Spawn arguments request");

typedef struct
{
    user_request_header_t header;
    uint64_t pid;
    user_exit_t result;
} process_wait_request_t;

typedef struct
{
    user_request_header_t header;
    user_event_t event;
} process_event_request_t;

typedef struct
{
    user_request_header_t header;
    uint64_t pid;
} process_focus_request_t;

_Static_assert(sizeof(process_spawn_request_t) == 16,
               "Spawn request layout");
_Static_assert(sizeof(process_wait_request_t) == 56,
               "Wait request layout");
_Static_assert(sizeof(process_event_request_t) == 40,
               "Event request layout");
_Static_assert(sizeof(process_focus_request_t) == 16,
               "Focus request layout");

#endif
