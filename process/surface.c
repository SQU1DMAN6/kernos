#include "surface.h"
#include "../include/graphics.h"
#include "../include/pmm.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/surface_api.h"
#include "../include/terminal.h"
#include "io.h"

#define SURFACE_BASE (VM_USER_BASE + (1ULL << 32))
#define SURFACE_SLOT_SIZE (64ULL << 20)
#define SURFACE_DIMENSION_LIMIT 4096U
#define TASK_PAGE_LIMIT ((64ULL << 20) / PAGE_SIZE)
#define TOTAL_PAGE_LIMIT ((128ULL << 20) / PAGE_SIZE)
#define RESERVED_PAGES ((8ULL << 20) / PAGE_SIZE)

static uint64_t next_handle = 1;
static size_t used_pages;
static process_surface_t *display;

static int64_t create (
    process_surfaces_t *surfaces,
    vm_space_t *space,
    const surface_create_t *request
)
{
    uint32_t width = request->width;
    uint32_t height = request->height;
    if (!width || !height ||
        width > SURFACE_DIMENSION_LIMIT ||
        height > SURFACE_DIMENSION_LIMIT ||
        request->reserved)
    {
        return K_INVALID;
    }
    if (request->format != SURFACE_BGRA8888 ||
        !vm_nx_supported())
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
    surfaces->slots[slot] =
        (process_surface_t){.handle = next_handle,
                            .drawing = drawing,
                            .committed = committed,
                            .pages = pages,
                            .width = width,
                            .height = height};
    used_pages += charge;
    surfaces->pages += charge;
    return next_handle++;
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

static int64_t display_info (
    const vm_space_t *space, uintptr_t address, size_t size
)
{
    const framebuffer_mode_t *mode = graphics_mode();
    if (!mode)
    {
        return K_UNSUPPORTED;
    }
    if (size != sizeof(surface_display_t))
    {
        return K_INVALID;
    }
    if (!user_buffer(space, address, size, VM_USER_WRITE))
    {
        return K_RANGE;
    }
    const surface_display_t info = {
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
    memcpy((void *)address, &info, sizeof(info));
    return 0;
}

static int acquire_display (
    process_surface_t *surface, int foreground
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
    terminal_suspend_display(1);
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
    serial_write_string("[ SURFACE ] Display acquired\n");
    return 0;
}

static void release_display (
    void
)
{
    display = 0;
    terminal_suspend_display(0);
    render_terminal();
    serial_write_string("[ SURFACE ] Display released\n");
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
        return display_info(space, address, size);
    }
    if (operation == SURFACE_CREATE)
    {
        surface_create_t request;
        int result = read_request(
            space, address, size, &request, sizeof(request)
        );
        return result < 0
                   ? result
                   : create(surfaces, space, &request);
    }

    surface_commit_t request;
    size_t expected;
    switch (operation)
    {
    case SURFACE_MAP:
    case SURFACE_DESTROY:
    case SURFACE_ACQUIRE:
    case SURFACE_RELEASE:
        expected = sizeof(request.handle);
        break;
    case SURFACE_COMMIT:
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
    process_surface_t *surface = 0;
    for (unsigned slot = 0; slot < SURFACE_SLOTS; slot++)
    {
        if (request.handle &&
            surfaces->slots[slot].handle == request.handle)
        {
            surface = &surfaces->slots[slot];
            break;
        }
    }
    if (!surface)
    {
        return K_NOENT;
    }

    switch (operation)
    {
    case SURFACE_MAP:
        return surface->drawing;
    case SURFACE_DESTROY:
        destroy(surfaces, space, surface);
        return 0;
    case SURFACE_COMMIT:
        return commit(surface, request.rect);
    case SURFACE_ACQUIRE:
        return acquire_display(surface, foreground);
    case SURFACE_RELEASE:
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

void surface_close (
    process_surfaces_t *surfaces, vm_space_t *space
)
{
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
