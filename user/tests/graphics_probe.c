#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/surface_api.h"
#include "../../kernel/include/user_services.h"
#include "../kernos.h"
#include "../lib/graphics.h"

static const char probe_path[] =
    "RAM:/apps/tests/graphics_probe.elf";

// USER_EVENT reports set-1 key positions for every backend.
enum
{
    KEY_ESCAPE = 0x01,
    KEY_B = 0x30,
    KEY_SPACE = 0x39
};

enum
{
    BASE = 0xFF101C2C,
    RED = 0xFFFF0000,
    GREEN = 0xFF00FF00,
    BLUE = 0xFF0000FF,
    CYAN = 0xFF00FFFF,
    YELLOW = 0xFFFFFF00,
    MAGENTA = 0xFFFF00FF
};

static void print (
    const char *text
)
{
    kernos_call(KERNOS_WRITE, 1, text, strlen(text));
}

static int64_t call (
    unsigned op, const void *request, size_t bytes
)
{
    return kernos_call(USER_SURFACE, op, request, bytes);
}

static int rejection_checks (
    const surface_display_t *display
)
{
    surface_create_t invalid = {.format = SURFACE_BGRA8888};
    uint64_t missing = UINT64_MAX;
    if (call(SURFACE_CREATE, &invalid, sizeof(invalid)) !=
            K_INVALID ||
        call(SURFACE_CREATE,
             &invalid,
             sizeof(invalid) - 1) != K_INVALID ||
        call(SURFACE_CREATE,
             (const void *)1,
             sizeof(invalid)) != K_RANGE ||
        call(SURFACE_DISPLAY,
             (const void *)rejection_checks,
             sizeof(*display)) != K_RANGE ||
        call(SURFACE_MAP, &missing, sizeof(missing)) !=
            K_NOENT ||
        call(UINT32_MAX, 0, 0) != K_INVALID)
    {
        return 0;
    }
    invalid.width = UINT32_MAX;
    invalid.height = 1;
    if (call(SURFACE_CREATE, &invalid, sizeof(invalid)) !=
        K_INVALID)
    {
        return 0;
    }
    invalid.width = 1;
    invalid.format = 0;
    if (call(SURFACE_CREATE, &invalid, sizeof(invalid)) !=
        K_UNSUPPORTED)
    {
        return 0;
    }
    invalid.width = invalid.height = 4096;
    invalid.format = SURFACE_BGRA8888;
    return call(SURFACE_CREATE,
                &invalid,
                sizeof(invalid)) == K_NOMEM;
}

static int allocation_checks (
    void
)
{
    for (unsigned iteration = 0; iteration < 3; iteration++)
    {
        gfx_surface_t surfaces[4];
        for (unsigned i = 0; i < 4; i++)
        {
            if (gfx_create(&surfaces[i], 512, 1025) ||
                surfaces[i].pixels[0] ||
                surfaces[i].pixels[512 * 1025 - 1])
            {
                return 0;
            }
            surfaces[i].pixels[0] = RED;
        }
        gfx_surface_t extra;
        if (gfx_create(&extra, 1, 1) != K_NOSPACE)
        {
            return 0;
        }
        for (unsigned i = 0; i < 4; i++)
        {
            uint64_t stale = surfaces[i].handle;
            if (gfx_destroy(&surfaces[i]) ||
                call(SURFACE_MAP, &stale, sizeof(stale)) !=
                    K_NOENT)
            {
                return 0;
            }
        }
    }
    return 1;
}

static int child (
    void
)
{
    gfx_surface_t surface;
    if (gfx_create(&surface, 1, 1))
    {
        return 10;
    }
    uint64_t parent_handle = surface.handle - 1;
    const surface_commit_t commit = {
        .handle = parent_handle, .rect = {0, 0, 1, 1}};
    if (call(SURFACE_MAP,
             &parent_handle,
             sizeof(parent_handle)) != K_NOENT ||
        call(SURFACE_DESTROY,
             &parent_handle,
             sizeof(parent_handle)) != K_NOENT ||
        call(SURFACE_COMMIT, &commit, sizeof(commit)) !=
            K_NOENT ||
        gfx_acquire(&surface) != K_BUSY)
    {
        return 11;
    }
    surface.pixels[0] = MAGENTA;
    return 0;
}

static int isolation_check (
    gfx_surface_t *surface
)
{
    surface->pixels[0] = RED;
    int64_t pid = kernos_call(
        USER_SPAWN, (uintptr_t)probe_path, 0, 0
    );
    if (pid <= 0)
    {
        return 0;
    }
    user_exit_t result = {0};
    int64_t status;
    do
    {
        kernos_call(USER_YIELD, 0, 0, 0);
        status = kernos_call(
            USER_WAIT, pid, &result, sizeof(result)
        );
    } while (status == K_AGAIN);
    return status == 0 && !result.faulted &&
           !result.status && surface->pixels[0] == RED;
}

static int draw_scene (
    gfx_surface_t *surface
)
{
    gfx_fill(surface,
             (surface_rect_t){
                 0, 0, surface->width, surface->height},
             BASE);
    gfx_fill(surface,
             (surface_rect_t){-12, -9, 20, 17},
             YELLOW);
    gfx_fill(surface,
             (surface_rect_t){20, 24, 116, 30},
             RED);
    gfx_fill(surface,
             (surface_rect_t){136, 24, 116, 30},
             GREEN);
    gfx_fill(surface,
             (surface_rect_t){252, 24, 116, 30},
             BLUE);

    gfx_surface_t tile;
    if (gfx_create(&tile, 2, 2))
    {
        return 0;
    }
    gfx_pixel(&tile, 0, 0, RED);
    gfx_pixel(&tile, 1, 0, GREEN);
    gfx_pixel(&tile, 0, 1, BLUE);
    gfx_pixel(&tile, 1, 1, YELLOW);
    if (gfx_scale(surface,
                  (surface_rect_t){32, 80, 160, 100},
                  &tile,
                  (surface_rect_t){0, 0, 2, 2},
                  0) ||
        gfx_scale(surface,
                  (surface_rect_t){-8, 230, 16, 4},
                  &tile,
                  (surface_rect_t){0, 0, 2, 2},
                  0) ||
        surface->pixels[230 * surface->width] != GREEN)
    {
        return 0;
    }

    gfx_pixel(&tile, 0, 0, 0x80FF0000);
    gfx_pixel(&tile, 1, 0, 0x800000FF);
    gfx_copy(
        &tile, 1, 0, &tile, (surface_rect_t){0, 0, 1, 1}, 1
    );
    if (tile.pixels[1] != 0xC0AA0055)
    {
        return 0;
    }
    gfx_fill(surface,
             (surface_rect_t){224, 80, 104, 100},
             BLUE);
    if (gfx_scale(surface,
                  (surface_rect_t){246, 102, 60, 56},
                  &tile,
                  (surface_rect_t){0, 0, 1, 1},
                  1))
    {
        return 0;
    }

    gfx_copy(surface,
             56,
             200,
             surface,
             (surface_rect_t){32, 80, 160, 16},
             0);
    gfx_copy(surface,
             64,
             204,
             surface,
             (surface_rect_t){56, 200, 160, 16},
             0);
    gfx_copy(surface,
             -1,
             236,
             &tile,
             (surface_rect_t){-1, 1, 3, 1},
             0);
    if (surface->pixels[236 * surface->width] != BLUE ||
        surface->pixels[236 * surface->width + 1] !=
            YELLOW ||
        gfx_destroy(&tile))
    {
        return 0;
    }
    return gfx_present(surface) == 0;
}

static int partial_update (
    gfx_surface_t *surface
)
{
    // This drawing-buffer write is outside both damage
    // rectangles.
    surface->pixels[150 * surface->width + 205] = MAGENTA;
    gfx_fill(surface,
             (surface_rect_t){20, 24, 34, 30},
             CYAN);
    gfx_pixel(surface, 199, 150, YELLOW);
    surface
        ->pixels[(size_t)surface->width * surface->height -
                 1] = GREEN;
    const surface_commit_t edge = {
        .handle = surface->handle,
        .rect = {surface->width - 1,
                 surface->height - 1,
                 UINT32_MAX,
                 UINT32_MAX}};
    surface->pixels[0] = CYAN;
    const surface_commit_t corner = {
        .handle = surface->handle,
        .rect = {-16, -16, 17, 17}};
    const surface_commit_t empty = {
        .handle = surface->handle,
        .rect = {INT32_MIN, INT32_MIN, 1, 1}};
    return !gfx_present(surface) &&
           !call(SURFACE_COMMIT, &edge, sizeof(edge)) &&
           !call(SURFACE_COMMIT, &corner, sizeof(corner)) &&
           !call(SURFACE_COMMIT, &empty, sizeof(empty));
}

static int benchmark (
    gfx_surface_t *surface
)
{
    for (unsigned i = 0; i < 300; i++)
    {
        gfx_fill(surface,
                 (surface_rect_t){32, 80, 160, 100},
                 i % 2 ? BLUE : GREEN);
        if (gfx_present(surface))
        {
            return 0;
        }
    }
    gfx_pixel(surface, 300, 200, CYAN);
    return gfx_present(surface) == 0;
}

int main (
    int argc, char **argv
)
{
    if (argc == 1)
    {
        return child();
    }
    surface_display_t display;
    if (gfx_display_info(&display) || display.width < 368 ||
        display.height < 240 ||
        display.pitch <
            (uint64_t)display.width *
                ((display.bits_per_pixel + 7) / 8) ||
        !display.red_size || !display.green_size ||
        !display.blue_size || display.reserved)
    {
        return 1;
    }

    gfx_surface_t surface;
    if (!rejection_checks(&display) ||
        !allocation_checks() ||
        gfx_create(&surface,
                   display.width,
                   display.height) ||
        !isolation_check(&surface) ||
        !draw_scene(&surface) || gfx_acquire(&surface))
    {
        return 2;
    }

    for (;;)
    {
        user_event_t event = {0};
        int64_t status = kernos_call(
            USER_EVENT, 0, &event, sizeof(event)
        );
        if (status == K_AGAIN)
        {
            kernos_call(USER_YIELD, 0, 0, 0);
            continue;
        }
        if (status < 0)
        {
            return 3;
        }
        if (event.type != INPUT_KEY ||
            !(event.flags & INPUT_PRESS))
        {
            continue;
        }
        if (event.code == KEY_SPACE &&
            !partial_update(&surface))
        {
            return 4;
        }
        if (event.code == KEY_B && !benchmark(&surface))
        {
            return 5;
        }
        if (event.code == KEY_ESCAPE)
        {
            break;
        }
    }

    if (strcmp(argv[1], "fault"))
    {
        __asm__ volatile("ud2");
    }
    if (strcmp(argv[1], "nx"))
    {
        surface.pixels[0] =
            0xC3; // RET if the page is executable.
        __asm__ volatile("call *%0" ::"r"(surface.pixels)
                         : "memory");
        return 6;
    }
    if (strcmp(argv[1], "revoke"))
    {
        volatile uint32_t *unmapped = surface.pixels;
        if (gfx_destroy(&surface))
        {
            return 7;
        }
        return *unmapped ? 8 : 9;
    }
    if (strcmp(argv[1], "demo") &&
        (gfx_release(&surface) || gfx_destroy(&surface)))
    {
        return 12;
    }
    print("Graphics surface checks passed\n");
    return 0;
}
