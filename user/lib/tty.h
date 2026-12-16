#ifndef KERNOS_USER_TTY_H
#define KERNOS_USER_TTY_H

#include "../../kernel/include/tty_api.h"
#include "process.h"

static inline int64_t tty_control (
    unsigned op,
    uint64_t handle,
    unsigned columns,
    unsigned rows
)
{
    tty_control_t request = {
        .header = TTY_REQUEST(tty_control_t),
        .handle = handle,
        .columns = columns,
        .rows = rows,
    };
    return kernos_call(
        USER_TTY_V1, op, &request, sizeof(request)
    );
}

static inline int64_t tty_buffer (
    unsigned op,
    uint64_t handle,
    const void *data,
    unsigned count
)
{
    tty_buffer_t request = {
        .header = TTY_REQUEST(tty_buffer_t),
        .handle = handle,
        .address = (uintptr_t)data,
        .count = count,
    };
    return kernos_call(
        USER_TTY_V1, op, &request, sizeof(request)
    );
}

static inline int64_t tty_spawn (
    uint64_t handle,
    const char *path,
    const char *cwd,
    char *const args[],
    unsigned count
)
{
    if (count > PROCESS_ARGUMENT_LIMIT)
    {
        return -1;
    }
    process_tty_request_t request = {
        .context =
            {
                .spawn = {.header = PROCESS_REQUEST(
                              process_tty_request_t
                          ),
                          .path = (uintptr_t)path,
                          .count = count},
                .directory = (uintptr_t)cwd,
            },
        .tty = handle,
    };
    for (unsigned i = 0; i < count; i++)
    {
        request.context.spawn.arguments[i] =
            (uintptr_t)args[i];
    }
    return kernos_call(USER_PROCESS_V1,
                       PROCESS_SPAWN_TTY,
                       &request,
                       sizeof(request));
}

#endif
