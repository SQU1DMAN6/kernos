#ifndef KERNOS_USER_PROCESS_H
#define KERNOS_USER_PROCESS_H

#include "../../kernel/include/process_api.h"
#include "../kernos.h"

static inline int64_t proc_spawn (
    const char *path
)
{
    const process_spawn_request_t request = {
        .header = PROCESS_REQUEST(process_spawn_request_t),
        .path = (uintptr_t)path};
    return kernos_call(USER_PROCESS_V1,
                       PROCESS_SPAWN,
                       &request,
                       sizeof(request));
}

static inline int64_t proc_spawn_args (
    const char *path,
    const char *const args[],
    unsigned count
)
{
    if (count > PROCESS_ARGUMENT_LIMIT)
    {
        return -1;
    }
    process_arguments_t request = {
        .header = PROCESS_REQUEST(process_arguments_t),
        .path = (uintptr_t)path,
        .count = count};
    for (unsigned i = 0; i < count; i++)
    {
        request.arguments[i] = (uintptr_t)args[i];
    }
    return kernos_call(USER_PROCESS_V1,
                       PROCESS_SPAWN_ARGS,
                       &request,
                       sizeof(request));
}

static inline int proc_wait (
    uint64_t pid, user_exit_t *result
)
{
    process_wait_request_t request = {
        .header = PROCESS_REQUEST(process_wait_request_t),
        .pid = pid};
    int status = kernos_call(USER_PROCESS_V1,
                             PROCESS_WAIT,
                             &request,
                             sizeof(request));
    if (!status)
    {
        *result = request.result;
    }
    return status;
}

static inline int proc_yield (
    void
)
{
    const user_request_header_t request =
        PROCESS_REQUEST(user_request_header_t);
    return kernos_call(USER_PROCESS_V1,
                       PROCESS_YIELD,
                       &request,
                       sizeof(request));
}

static inline int proc_event (
    user_event_t *event
)
{
    process_event_request_t request = {
        .header = PROCESS_REQUEST(process_event_request_t)};
    int status = kernos_call(USER_PROCESS_V1,
                             PROCESS_EVENT,
                             &request,
                             sizeof(request));
    if (!status)
    {
        *event = request.event;
    }
    return status;
}

static inline int proc_focus (
    uint64_t pid
)
{
    const process_focus_request_t request = {
        .header = PROCESS_REQUEST(process_focus_request_t),
        .pid = pid};
    return kernos_call(USER_PROCESS_V1,
                       PROCESS_FOCUS,
                       &request,
                       sizeof(request));
}

static inline int proc_idle (
    void
)
{
    const user_request_header_t request =
        PROCESS_REQUEST(user_request_header_t);
    return kernos_call(USER_PROCESS_V1,
                       PROCESS_IDLE,
                       &request,
                       sizeof(request));
}

#endif
