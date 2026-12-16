#ifndef KERNOS_TTY_API_H
#define KERNOS_TTY_API_H

#include "user_abi.h"

#define TTY_API_VERSION 1U
#define TTY_REQUEST(type) {TTY_API_VERSION, sizeof(type), 0}

enum
{
    TTY_CREATE = 1,
    TTY_CLOSE,
    TTY_RESIZE,
    TTY_SEND_KEYS,
    TTY_DRAIN,
    TTY_SNAPSHOT,
    TTY_ENABLE_RESIZE
};

typedef struct
{
    user_request_header_t header;
    uint64_t handle;
    uint32_t columns, rows;
} tty_control_t;

typedef struct
{
    user_request_header_t header;
    uint64_t handle, address;
    uint32_t count, reserved;
} tty_buffer_t;

typedef struct
{
    user_request_header_t header;
    uint64_t handle, address, revision;
    uint32_t capacity, columns, rows, alternate;
    uint32_t cursor_visible, cursor_column, cursor_row,
        reserved;
} tty_snapshot_t;

_Static_assert(sizeof(tty_control_t) == 24,
               "Terminal control");
_Static_assert(sizeof(tty_buffer_t) == 32,
               "Terminal buffer");
_Static_assert(sizeof(tty_snapshot_t) == 64,
               "Terminal capture");

#endif
