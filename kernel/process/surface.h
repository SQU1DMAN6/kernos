#ifndef KERNOS_PROCESS_SURFACE_H
#define KERNOS_PROCESS_SURFACE_H

#include "../include/paging.h"

#define SURFACE_SLOTS 4

typedef struct
{
    uint64_t handle, revision;
    uintptr_t drawing;
    uint32_t *committed;
    size_t pages;
    uint32_t width, height;
} process_surface_t;

typedef struct
{
    process_surface_t slots[SURFACE_SLOTS];
    size_t pages;
} process_surfaces_t;

typedef struct
{
    process_surfaces_t *surfaces;
    vm_space_t *space;
    uint64_t pid, parent;
    int foreground;
} surface_caller_t;

int64_t surface_v1_call (const surface_caller_t *caller,
                         uint64_t operation,
                         uintptr_t address,
                         size_t size);
int64_t surface_new_handle (void);
void surface_restore_output (void);
void surface_release_display (process_surfaces_t *owner);

int64_t surface_call (process_surfaces_t *surfaces,
                      vm_space_t *space,
                      int foreground,
                      uint64_t operation,
                      uintptr_t address,
                      size_t size);
void surface_close (process_surfaces_t *surfaces,
                    vm_space_t *space);

#endif
