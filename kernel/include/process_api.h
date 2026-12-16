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
    PROCESS_SPAWN_ARGS = 10,
    PROCESS_SPAWN_CONTEXT = 11,
    PROCESS_WINDOW_SET = 12,
    PROCESS_WINDOW_GET = 13,
    PROCESS_SPAWN_TTY = 14,
    PROCESS_CLIPBOARD_READ = 15,
    PROCESS_CLIPBOARD_WRITE = 16,
    PROCESS_OPEN_DOCUMENT = 17,
    PROCESS_NEXT_DOCUMENT = 18,
    PROCESS_ENABLE_ABSOLUTE_POINTER = 19,
    PROCESS_FORWARD_POINTER = 20,
    PROCESS_TIME = 21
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
    INPUT_POINTER_ABSOLUTE = 4,
    INPUT_PRESS = 1,
    INPUT_REPEAT = 2,
    INPUT_POINTER_CANCEL = 4,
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
    process_arguments_t spawn;
    uint64_t directory;
} process_context_t;

_Static_assert(sizeof(process_context_t) == 96,
               "Spawn context request");

typedef struct
{
    process_context_t context;
    uint64_t tty;
} process_tty_request_t;

_Static_assert(sizeof(process_tty_request_t) == 104,
               "Spawn terminal child request");

typedef struct
{
    user_request_header_t header;
    uint64_t pid, revision;
    uint32_t display_width, display_height;
    uint32_t logical_width, logical_height;
    uint32_t content_width, content_height;
    uint32_t scale, glyph_width, glyph_height, reserved;
} process_window_request_t;

_Static_assert(sizeof(process_window_request_t) == 64,
               "Window configuration request");

#define PROCESS_CLIPBOARD_LIMIT 4096

typedef struct
{
    user_request_header_t header;
    uint64_t address, size;
} process_clipboard_t;

_Static_assert(sizeof(process_clipboard_t) == 24,
               "Clipboard request");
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
    user_event_t relative;
    int32_t x, y;
} process_pointer_t;

_Static_assert(sizeof(process_pointer_t) == 48,
               "Pointer forwarding request");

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
