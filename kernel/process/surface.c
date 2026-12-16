#include "surface.h"
#include "../include/graphics.h"
#include "../include/pmm.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/surface_api.h"
#include "../include/terminal.h"
#include "io.h"
#include "surface_session.h"

#define SURFACE_BASE (VM_USER_BASE + (1ULL << 32))
#define SURFACE_SLOT_SIZE (64ULL << 20)
#define SURFACE_DIMENSION_LIMIT 4096U
#define TASK_PAGE_LIMIT ((64ULL << 20) / PAGE_SIZE)
#define TOTAL_PAGE_LIMIT ((128ULL << 20) / PAGE_SIZE)
#define RESERVED_PAGES ((8ULL << 20) / PAGE_SIZE)

static uint64_t next_handle = 1;
static size_t used_pages;
static process_surface_t *display;
static process_surfaces_t *display_owner;

int64_t surface_new_handle (
    void
)
{
    if (next_handle > INT64_MAX)
    {
        return K_NOSPACE;
    }
    return next_handle++;
}

static int64_t create (
    process_surfaces_t *surfaces,
    vm_space_t *space,
    uint32_t width,
    uint32_t height,
    uint32_t format,
    uint32_t reserved
)
{
    if (!width || !height ||
        width > SURFACE_DIMENSION_LIMIT ||
        height > SURFACE_DIMENSION_LIMIT || reserved)
    {
        return K_INVALID;
    }
    if (format != GFX_BGRA8888 || !vm_nx_supported())
    {
        return K_UNSUPPORTED;
    }

    size_t bytes =
        (size_t)width * height * sizeof(uint32_t);
    size_t pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    size_t charge = 2 * pages;
    // Allow for the extra page tables needed by the drawing
    // buffer.
    if (charge > TASK_PAGE_LIMIT - surfaces->pages ||
        charge > TOTAL_PAGE_LIMIT - used_pages ||
        RESERVED_PAGES + charge + pages / 512 + 4 >
            pmm_available_pages() ||
        next_handle > INT64_MAX)
    {
        return K_NOMEM;
    }

    unsigned slot = 0;
    while (slot < SURFACE_SLOTS &&
           surfaces->slots[slot].handle)
    {
        slot++;
    }
    if (slot == SURFACE_SLOTS)
    {
        return K_NOSPACE;
    }

    uint32_t *committed = (uint32_t *)(uintptr_t)pmm_alloc(
        pages, BOOT_IDENTITY_LIMIT
    );
    if (!committed)
    {
        return K_NOMEM;
    }
    uintptr_t drawing =
        SURFACE_BASE + slot * SURFACE_SLOT_SIZE;
    size_t mapped = 0;
    while (mapped < pages &&
           vm_user_alloc(space,
                         drawing + mapped * PAGE_SIZE,
                         VM_USER_WRITE))
    {
        mapped++;
    }
    if (mapped != pages)
    {
        while (mapped)
        {
            vm_user_unmap(space,
                          drawing + --mapped * PAGE_SIZE);
        }
        pmm_free((uintptr_t)committed, pages);
        return K_NOMEM;
    }

    memset(committed, 0, pages * PAGE_SIZE);
    uint64_t handle = surface_new_handle();
    surfaces->slots[slot] =
        (process_surface_t){.handle = handle,
                            .drawing = drawing,
                            .committed = committed,
                            .pages = pages,
                            .width = width,
                            .height = height};
    used_pages += charge;
    surfaces->pages += charge;
    return handle;
}

static int read_request (
    const vm_space_t *space,
    uintptr_t address,
    size_t size,
    void *request,
    size_t expected
)
{
    if (size != expected)
    {
        return K_INVALID;
    }
    if (!user_buffer(space, address, size, 0))
    {
        return K_RANGE;
    }
    memcpy(request, (const void *)address, size);
    return 0;
}

static int display_info (
    gfx_display_t *info
)
{
    const framebuffer_mode_t *mode = graphics_mode();
    if (!mode)
    {
        return K_UNSUPPORTED;
    }
    *info = (gfx_display_t){
        .width = mode->width,
        .height = mode->height,
        .pitch = mode->pitch,
        .bits_per_pixel = mode->bpp,
        .red_position = mode->red.position,
        .red_size = mode->red.size,
        .green_position = mode->green.position,
        .green_size = mode->green.size,
        .blue_position = mode->blue.position,
        .blue_size = mode->blue.size};
    return 0;
}

void surface_restore_output (
    void
)
{
    process_surface_t *surface = display;
    if (!surface)
    {
        terminal_suspend_display(0);
        render_terminal();
        return;
    }
    if (surface->width < graphics_width() ||
        surface->height < graphics_height())
    {
        graphics_fill(0);
    }
    graphics_blit_bgra(0,
                       0,
                       surface->committed,
                       surface->width,
                       surface->width,
                       surface->height);
    graphics_present();
}

static int acquire_display (
    process_surfaces_t *owner,
    process_surface_t *surface,
    int foreground
)
{
    if (!foreground || (display && display != surface))
    {
        return K_BUSY;
    }
    if (display == surface)
    {
        return 0;
    }
    if (!graphics_mode())
    {
        return K_UNSUPPORTED;
    }

    display = surface;
    display_owner = owner;
    terminal_suspend_display(1);
    surface_restore_output();
    serial_write_string("[ SURFACE ] Display acquired\n");
    return 0;
}

static void release_display (
    void
)
{
    display = 0;
    display_owner = 0;
    terminal_suspend_display(0);
    render_terminal();
    serial_write_string("[ SURFACE ] Display released\n");
}

void surface_release_display (
    process_surfaces_t *owner
)
{
    if (display_owner == owner)
    {
        release_display();
    }
}

static void destroy (
    process_surfaces_t *surfaces,
    vm_space_t *space,
    process_surface_t *surface
)
{
    if (display == surface)
    {
        release_display();
    }
    surface_view_revoke(surface);
    for (size_t page = surface->pages; page > 0; page--)
    {
        vm_user_unmap(
            space, surface->drawing + (page - 1) * PAGE_SIZE
        );
    }
    pmm_free((uintptr_t)surface->committed, surface->pages);
    used_pages -= 2 * surface->pages;
    surfaces->pages -= 2 * surface->pages;
    *surface = (process_surface_t){0};
}

static int commit (
    process_surface_t *surface, surface_rect_t damage
)
{
    int64_t left = damage.x;
    int64_t top = damage.y;
    int64_t right = left + damage.width;
    int64_t bottom = top + damage.height;
    if (left < 0)
    {
        left = 0;
    }
    if (top < 0)
    {
        top = 0;
    }
    if (right > surface->width)
    {
        right = surface->width;
    }
    if (bottom > surface->height)
    {
        bottom = surface->height;
    }
    if (left >= right || top >= bottom)
    {
        return 0;
    }
    uint32_t width = right - left;
    size_t offset = (size_t)top * surface->width + left;
    const uint32_t *source =
        (const uint32_t *)surface->drawing;
    for (int64_t row = top; row < bottom; row++)
    {
        size_t at =
            (size_t)(row - top) * surface->width + offset;
        memcpy(surface->committed + at,
               source + at,
               (size_t)width * sizeof(*source));
    }
    surface->revision++;
    if (display == surface)
    {
        graphics_blit_bgra(left,
                           top,
                           surface->committed + offset,
                           surface->width,
                           width,
                           bottom - top);
        graphics_present();
    }
    return 0;
}

static process_surface_t *find_surface (
    process_surfaces_t *surfaces, uint64_t handle
)
{
    for (unsigned slot = 0; slot < SURFACE_SLOTS; slot++)
    {
        if (handle &&
            surfaces->slots[slot].handle == handle)
        {
            return &surfaces->slots[slot];
        }
    }
    return 0;
}

static int64_t owned_operation (
    process_surfaces_t *surfaces,
    vm_space_t *space,
    int foreground,
    uint64_t operation,
    process_surface_t *surface
)
{
    if (!surface)
    {
        return K_NOENT;
    }
    switch (operation)
    {
    case GFX_SURFACE_MAP:
        return surface->drawing;
    case GFX_SURFACE_DESTROY:
        destroy(surfaces, space, surface);
        return 0;
    case GFX_DISPLAY_ACQUIRE:
        return acquire_display(surfaces,
                               surface,
                               foreground);
    case GFX_DISPLAY_RELEASE:
        if (display != surface)
        {
            return K_BUSY;
        }
        release_display();
        return 0;
    default:
        return K_INVALID;
    }
}

static int64_t info_v1 (
    const surface_caller_t *caller,
    gfx_info_request_t *request,
    uintptr_t address
)
{
    if (request->reserved)
    {
        return K_INVALID;
    }
    const process_surface_t *surface =
        find_surface(caller->surfaces, request->handle);
    uint64_t owner = caller->pid;
    unsigned access = GFX_ACCESS_DRAWING;
    if (!surface)
    {
        surface_view_t *view =
            surface_view_find(caller->surfaces,
                              request->handle);
        if (!view)
        {
            return K_NOENT;
        }
        surface = view->surface;
        owner = view->owner_pid;
        access = GFX_ACCESS_COMMITTED;
    }
    request->owner_pid = owner;
    request->pitch = surface->width * sizeof(uint32_t);
    request->width = surface->width;
    request->height = surface->height;
    request->byte_length =
        (uint64_t)request->pitch * request->height;
    request->format = GFX_BGRA8888;
    request->access = access;
    request->revision = surface->revision;
    memcpy((void *)address, request, sizeof(*request));
    return 0;
}

static int read_view (
    const surface_caller_t *caller,
    const gfx_read_request_t *request
)
{
    const surface_view_t *view =
        surface_view_find(caller->surfaces,
                          request->handle);
    if (!view)
    {
        return K_NOENT;
    }
    const process_surface_t *surface = view->surface;
    gfx_rect_t source = request->source;
    if (request->reserved || !source.width ||
        !source.height || source.x < 0 || source.y < 0 ||
        (uint64_t)source.x + source.width >
            surface->width ||
        (uint64_t)source.y + source.height >
            surface->height)
    {
        return K_INVALID;
    }

    size_t row_bytes =
        (size_t)source.width * sizeof(uint32_t);
    size_t span =
        (size_t)(source.height - 1) * request->pitch +
        row_bytes;
    if (request->pitch < row_bytes ||
        span > request->capacity ||
        !user_buffer(caller->space,
                     request->destination,
                     span,
                     VM_USER_WRITE))
    {
        return K_RANGE;
    }
    for (uint32_t y = 0; y < source.height; y++)
    {
        const uint32_t *pixels =
            surface->committed +
            (size_t)(source.y + y) * surface->width +
            source.x;
        uint8_t *row =
            (uint8_t *)(uintptr_t)request->destination +
            (size_t)y * request->pitch;
        memcpy(row, pixels, row_bytes);
    }
    return 0;
}

static int64_t handle_v1 (
    const surface_caller_t *caller,
    uint64_t operation,
    uint64_t handle
)
{
    if (operation == GFX_VIEW_NEXT)
    {
        return surface_view_next(caller->surfaces, handle);
    }
    process_surface_t *owned =
        find_surface(caller->surfaces, handle);
    if (operation == GFX_VIEW_UNMAP ||
        (operation == GFX_SURFACE_MAP && !owned))
    {
        surface_view_t *view =
            surface_view_find(caller->surfaces, handle);
        if (!view)
        {
            return K_NOENT;
        }
        if (operation == GFX_SURFACE_MAP)
        {
            return surface_view_map(view);
        }
        surface_view_unmap(view);
        return 0;
    }
    return owned_operation(caller->surfaces,
                           caller->space,
                           caller->foreground,
                           operation,
                           owned);
}

int64_t surface_v1_call (
    const surface_caller_t *caller,
    uint64_t operation,
    uintptr_t address,
    size_t size
)
{
    union
    {
        user_request_header_t header;
        gfx_create_request_t create;
        gfx_display_request_t display;
        gfx_info_request_t info;
        gfx_commit_request_t commit;
        gfx_publish_request_t publish;
        gfx_replace_request_t replace;
        gfx_read_request_t read;
        gfx_handle_request_t value;
    } request;
    size_t expected;
    unsigned permissions = 0;
    switch (operation)
    {
    case GFX_DISPLAY_INFO:
        expected = sizeof(request.display);
        permissions = VM_USER_WRITE;
        break;
    case GFX_SURFACE_INFO:
        expected = sizeof(request.info);
        permissions = VM_USER_WRITE;
        break;
    case GFX_SURFACE_CREATE:
        expected = sizeof(request.create);
        break;
    case GFX_SURFACE_COMMIT:
        expected = sizeof(request.commit);
        break;
    case GFX_VIEW_READ:
        expected = sizeof(request.read);
        break;
    case GFX_SURFACE_PUBLISH:
    case GFX_SURFACE_UNPUBLISH:
        expected = sizeof(request.publish);
        break;
    case GFX_SURFACE_REPLACE:
        expected = sizeof(request.replace);
        break;
    case GFX_SESSION_BEGIN:
    case GFX_SESSION_GET:
    case GFX_SESSION_END:
        expected = sizeof(request.header);
        break;
    case GFX_SURFACE_MAP:
    case GFX_SURFACE_DESTROY:
    case GFX_DISPLAY_ACQUIRE:
    case GFX_DISPLAY_RELEASE:
    case GFX_VIEW_NEXT:
    case GFX_VIEW_UNMAP:
        expected = sizeof(request.value);
        break;
    default:
        return K_INVALID;
    }

    int status = user_request(caller->space,
                              address,
                              size,
                              &request,
                              expected,
                              GFX_API_VERSION,
                              permissions);
    if (status < 0)
    {
        return status;
    }

    switch (operation)
    {
    case GFX_DISPLAY_INFO:
        if (request.display.reserved)
        {
            return K_INVALID;
        }
        status = display_info(&request.display.display);
        if (!status)
        {
            memcpy((void *)address,
                   &request.display,
                   sizeof(request.display));
        }
        return status;
    case GFX_SURFACE_INFO:
        return info_v1(caller, &request.info, address);
    case GFX_SURFACE_CREATE:
        return create(caller->surfaces,
                      caller->space,
                      request.create.width,
                      request.create.height,
                      request.create.format,
                      request.create.reserved);
    case GFX_SURFACE_COMMIT:
    {
        process_surface_t *surface =
            find_surface(caller->surfaces,
                         request.commit.handle);
        return surface
                   ? commit(surface, request.commit.damage)
                   : K_NOENT;
    }
    case GFX_VIEW_READ:
        return read_view(caller, &request.read);
    case GFX_SURFACE_PUBLISH:
    case GFX_SURFACE_UNPUBLISH:
    {
        process_surface_t *surface =
            find_surface(caller->surfaces,
                         request.publish.handle);
        return surface
                   ? surface_publish(
                         caller,
                         surface,
                         request.publish.session,
                         operation == GFX_SURFACE_PUBLISH
                     )
                   : K_NOENT;
    }
    case GFX_SESSION_BEGIN:
        return surface_session_begin(caller);
    case GFX_SURFACE_REPLACE:
        return surface_replace(
            caller,
            find_surface(caller->surfaces,
                         request.replace.previous),
            find_surface(caller->surfaces,
                         request.replace.replacement),
            request.replace.session
        );
    case GFX_SESSION_GET:
        return surface_session_get(caller);
    case GFX_SESSION_END:
        return surface_session_end(caller->surfaces);
    default:
        return handle_v1(caller,
                         operation,
                         request.value.handle);
    }
}

int64_t surface_call (
    process_surfaces_t *surfaces,
    vm_space_t *space,
    int foreground,
    uint64_t operation,
    uintptr_t address,
    size_t size
)
{
    if (operation == SURFACE_DISPLAY)
    {
        surface_display_t info;
        if (size != sizeof(info))
        {
            return K_INVALID;
        }
        if (!user_buffer(
                space, address, size, VM_USER_WRITE
            ))
        {
            return K_RANGE;
        }
        int status = display_info(&info);
        if (!status)
        {
            memcpy((void *)address, &info, sizeof(info));
        }
        return status;
    }
    if (operation == SURFACE_CREATE)
    {
        surface_create_t request;
        int result = read_request(
            space, address, size, &request, sizeof(request)
        );
        return result < 0 ? result
                          : create(surfaces,
                                   space,
                                   request.width,
                                   request.height,
                                   request.format,
                                   request.reserved);
    }

    surface_commit_t request;
    size_t expected = sizeof(request.handle);
    switch (operation)
    {
    case SURFACE_MAP:
        operation = GFX_SURFACE_MAP;
        break;
    case SURFACE_DESTROY:
        operation = GFX_SURFACE_DESTROY;
        break;
    case SURFACE_ACQUIRE:
        operation = GFX_DISPLAY_ACQUIRE;
        break;
    case SURFACE_RELEASE:
        operation = GFX_DISPLAY_RELEASE;
        break;
    case SURFACE_COMMIT:
        operation = GFX_SURFACE_COMMIT;
        expected = sizeof(request);
        break;
    default:
        return K_INVALID;
    }
    int result = read_request(
        space, address, size, &request, expected
    );
    if (result < 0)
    {
        return result;
    }
    process_surface_t *surface =
        find_surface(surfaces, request.handle);
    if (operation == GFX_SURFACE_COMMIT)
    {
        return surface ? commit(surface, request.rect)
                       : K_NOENT;
    }
    return owned_operation(
        surfaces, space, foreground, operation, surface
    );
}

void surface_close (
    process_surfaces_t *surfaces, vm_space_t *space
)
{
    surface_session_end(surfaces);
    for (unsigned slot = 0; slot < SURFACE_SLOTS; slot++)
    {
        if (surfaces->slots[slot].handle)
        {
            destroy(surfaces,
                    space,
                    &surfaces->slots[slot]);
        }
    }
}
