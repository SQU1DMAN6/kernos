#ifndef KERNOS_SURFACE_SESSION_H
#define KERNOS_SURFACE_SESSION_H

#include "surface.h"

int surface_session_owner (const process_surfaces_t *owner);

typedef struct
{
    uint64_t handle, owner_pid;
    process_surface_t *surface;
    uintptr_t address;
} surface_view_t;

int64_t
surface_session_begin (const surface_caller_t *caller);
int64_t
surface_session_get (const surface_caller_t *caller);
int surface_session_end (process_surfaces_t *owner);
int64_t surface_replace (const surface_caller_t *caller,
                         process_surface_t *previous,
                         process_surface_t *replacement,
                         uint64_t id);
int64_t surface_publish (const surface_caller_t *caller,
                         process_surface_t *surface,
                         uint64_t id,
                         int publish);
surface_view_t *
surface_view_find (process_surfaces_t *owner,
                   uint64_t handle);
int64_t surface_view_next (process_surfaces_t *owner,
                           uint64_t after);
int64_t surface_view_map (surface_view_t *view);
void surface_view_unmap (surface_view_t *view);
void surface_view_revoke (const process_surface_t *surface);

#endif
