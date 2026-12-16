#include "surface_session.h"
#include "../include/pmm.h"
#include "../include/process.h"
#include "../include/serial.h"
#include "../include/status.h"

#define VIEW_SLOTS 16
#define VIEW_BASE (VM_USER_BASE + (1ULL << 33))
#define VIEW_SLOT_SIZE (64ULL << 20)
#define VIEW_RESERVE_PAGES ((8ULL << 20) / PAGE_SIZE)

static struct
{
    uint64_t id, pid;
    process_surfaces_t *owner;
    vm_space_t *space;
    surface_view_t views[VIEW_SLOTS];
} session;

int surface_session_owner (
    const process_surfaces_t *owner
)
{
    return session.owner == owner;
}

int64_t surface_session_begin (
    const surface_caller_t *caller
)
{
    if (!caller->foreground || session.id)
    {
        return K_BUSY;
    }
    int64_t id = surface_new_handle();
    if (id < 0)
    {
        return id;
    }
    session.id = id;
    session.pid = caller->pid;
    session.owner = caller->surfaces;
    session.space = caller->space;
    serial_write_string("[ GRAPHICS ] Session opened\n");
    return id;
}

int64_t surface_session_get (
    const surface_caller_t *caller
)
{
    if (session.id && (session.owner == caller->surfaces ||
                       session.pid == caller->parent))
    {
        return session.id;
    }
    return K_NOENT;
}

static void unmap_pages (
    uintptr_t address, size_t pages
)
{
    while (pages)
    {
        vm_user_unmap(session.space,
                      address + --pages * PAGE_SIZE);
    }
}

void surface_view_unmap (
    surface_view_t *view
)
{
    if (view->address)
    {
        unmap_pages(view->address, view->surface->pages);
        view->address = 0;
    }
}

static void revoke_view (
    surface_view_t *view
)
{
    surface_view_unmap(view);
    *view = (surface_view_t){0};
}

int surface_session_end (
    process_surfaces_t *owner
)
{
    if (session.owner != owner)
    {
        return K_NOENT;
    }
    for (unsigned i = 0; i < VIEW_SLOTS; i++)
    {
        revoke_view(&session.views[i]);
    }
    process_release_routed_input();
    surface_release_display(owner);
    session.id = session.pid = 0;
    session.owner = 0;
    session.space = 0;
    serial_write_string("[ GRAPHICS ] Session closed\n");
    return 0;
}

void surface_view_revoke (
    const process_surface_t *surface
)
{
    for (unsigned i = 0; i < VIEW_SLOTS; i++)
    {
        if (session.views[i].surface == surface)
        {
            revoke_view(&session.views[i]);
            return;
        }
    }
}

int64_t surface_publish (
    const surface_caller_t *caller,
    process_surface_t *surface,
    uint64_t id,
    int publish
)
{
    if (!session.id || session.id != id ||
        session.pid != caller->parent)
    {
        return K_NOENT;
    }
    surface_view_t *free_view = 0;
    for (unsigned i = 0; i < VIEW_SLOTS; i++)
    {
        surface_view_t *view = &session.views[i];
        if (view->surface == surface)
        {
            if (publish)
            {
                return view->handle;
            }
            revoke_view(view);
            return 0;
        }
        if (!view->handle && !free_view)
        {
            free_view = view;
        }
    }
    if (!publish)
    {
        return K_NOENT;
    }
    if (!free_view)
    {
        return K_NOSPACE;
    }
    int64_t handle = surface_new_handle();
    if (handle < 0)
    {
        return handle;
    }
    *free_view = (surface_view_t){.handle = handle,
                                  .owner_pid = caller->pid,
                                  .surface = surface};
    return handle;
}

int64_t surface_replace (
    const surface_caller_t *caller,
    process_surface_t *previous,
    process_surface_t *replacement,
    uint64_t id
)
{
    if (!session.id || session.id != id ||
        session.pid != caller->parent)
    {
        return K_NOENT;
    }
    if (!previous || !replacement ||
        previous == replacement)
    {
        return K_INVALID;
    }
    surface_view_t *view = 0;
    for (unsigned i = 0; i < VIEW_SLOTS; i++)
    {
        surface_view_t *slot = &session.views[i];
        if (slot->surface == replacement)
        {
            return K_BUSY;
        }
        if (slot->surface == previous &&
            slot->owner_pid == caller->pid)
        {
            view = slot;
        }
    }
    if (!view)
    {
        return K_NOENT;
    }
    int64_t handle = surface_new_handle();
    if (handle < 0)
    {
        return handle;
    }
    surface_view_unmap(view);
    *view = (surface_view_t){.handle = handle,
                             .owner_pid = caller->pid,
                             .surface = replacement};
    return handle;
}

surface_view_t *surface_view_find (
    process_surfaces_t *owner, uint64_t handle
)
{
    if (session.owner == owner && handle)
    {
        for (unsigned i = 0; i < VIEW_SLOTS; i++)
        {
            if (session.views[i].handle == handle)
            {
                return &session.views[i];
            }
        }
    }
    return 0;
}

int64_t surface_view_next (
    process_surfaces_t *owner, uint64_t after
)
{
    if (session.owner != owner)
    {
        return K_NOENT;
    }
    uint64_t next = 0;
    for (unsigned i = 0; i < VIEW_SLOTS; i++)
    {
        uint64_t handle = session.views[i].handle;
        if (handle > after && (!next || handle < next))
        {
            next = handle;
        }
    }
    return next;
}

int64_t surface_view_map (
    surface_view_t *view
)
{
    if (view->address)
    {
        return view->address;
    }
    const process_surface_t *surface = view->surface;
    if (pmm_available_pages() <
        VIEW_RESERVE_PAGES + surface->pages / 512 + 4)
    {
        return K_NOMEM;
    }
    uintptr_t address =
        VIEW_BASE + (view - session.views) * VIEW_SLOT_SIZE;
    size_t pages = 0;
    while (
        pages < surface->pages &&
        vm_user_map_readonly(session.space,
                             address + pages * PAGE_SIZE,
                             (uintptr_t)surface->committed +
                                 pages * PAGE_SIZE)
    )
    {
        pages++;
    }
    if (pages != surface->pages)
    {
        unmap_pages(address, pages);
        return K_NOMEM;
    }
    view->address = address;
    return address;
}
