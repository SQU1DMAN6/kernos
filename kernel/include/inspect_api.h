#ifndef KERNOS_INSPECT_API_H
#define KERNOS_INSPECT_API_H

#include "user_abi.h"

#define INSPECT_API_VERSION 1U
#define INSPECT_REQUEST(type)                              \
    {INSPECT_API_VERSION, sizeof(type), 0}

enum
{
    INSPECT_SUMMARY = 1,
    INSPECT_PROCESS = 2,
    INSPECT_EXIT = 3,
    INSPECT_CONTEXT = 4,
};

enum
{
    INSPECT_RUNNABLE = 1,
    INSPECT_IDLE = 2,
    INSPECT_EXITING = 3,
    INSPECT_EXITED = 4,
};

typedef struct
{
    user_request_header_t header;
    uint64_t total_pages, free_pages, heap_used, heap_total;
    uint64_t generation, surface_pages, graphics_sessions;
    uint32_t processes, runnable, idle, recent;
} inspect_summary_t;

typedef struct
{
    user_request_header_t header;
    uint64_t generation, index, pid, parent, owned_pages,
        surface_pages;
    uint32_t state, terminal, protected_task, reserved;
    char path[512];
} inspect_process_t;

typedef struct
{
    user_request_header_t header;
    uint64_t index, pid, parent;
    int32_t status, faulted;
    uint32_t vector, reserved;
} inspect_exit_t;

typedef struct
{
    user_request_header_t header;
    uint64_t generation, pid, graphics_session;
    uint64_t allocation_pages, committed_pages;
} inspect_context_t;

_Static_assert(sizeof(inspect_context_t) == 48,
               "Process context");

_Static_assert(sizeof(inspect_summary_t) == 80,
               "Resource summary");
_Static_assert(sizeof(inspect_process_t) == 584,
               "Process inventory");
_Static_assert(sizeof(inspect_exit_t) == 48,
               "Recent process exit");

#endif
