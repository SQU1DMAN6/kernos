// This client uses the public request layouts and the
// syscall stub. The QEMU test builds it without linking the
// Kernos drawing library.
#include "../../kernel/include/graphics_api.h"
#include "../../kernel/include/status.h"
#include "../lib/process.h"

#define PRINT(s)                                           \
    kernos_call(KERNOS_WRITE, 1, (s), sizeof(s) - 1)
#define WIDTH 128
#define HEIGHT 96

enum
{
    KEY_P = 0x19,
    KEY_U = 0x16,
    KEY_R = 0x13,
    KEY_D = 0x20,
    KEY_E = 0x12,
    KEY_X = 0x2D,
    KEY_M = 0x32
};

static int64_t call (
    unsigned op, const void *request, size_t bytes
)
{
    return kernos_call(
        USER_GRAPHICS_V1, op, request, bytes
    );
}

static int64_t handle_call (
    unsigned op, uint64_t handle
)
{
    const gfx_handle_request_t request = {
        .header = GFX_REQUEST(gfx_handle_request_t),
        .handle = handle};
    return call(op, &request, sizeof(request));
}

static int64_t session_call (
    unsigned op
)
{
    const user_request_header_t request =
        GFX_REQUEST(user_request_header_t);
    return call(op, &request, sizeof(request));
}

static int64_t publish (
    unsigned op, uint64_t handle, uint64_t session
)
{
    const gfx_publish_request_t request = {
        .header = GFX_REQUEST(gfx_publish_request_t),
        .handle = handle,
        .session = session};
    return call(op, &request, sizeof(request));
}

static int commit (
    uint64_t handle, gfx_rect_t damage
)
{
    const gfx_commit_request_t request = {
        .header = GFX_REQUEST(gfx_commit_request_t),
        .handle = handle,
        .damage = damage};
    return call(GFX_SURFACE_COMMIT,
                &request,
                sizeof(request));
}

static int extra_surface (
    uint64_t session
)
{
    const gfx_create_request_t request = {
        .header = GFX_REQUEST(gfx_create_request_t),
        .width = 32,
        .height = 1,
        .format = GFX_BGRA8888};
    int64_t handle =
        call(GFX_SURFACE_CREATE, &request, sizeof(request));
    return handle > 0 &&
           publish(GFX_SURFACE_PUBLISH, handle, session) >
               0;
}

int main (
    void
)
{
    int64_t session = session_call(GFX_SESSION_GET);
    if (session <= 0 ||
        session_call(GFX_SESSION_BEGIN) != K_BUSY ||
        session_call(GFX_SESSION_END) != K_NOENT ||
        handle_call(GFX_VIEW_NEXT, 0) != K_NOENT)
    {
        return 20;
    }
    const gfx_create_request_t create = {
        .header = GFX_REQUEST(gfx_create_request_t),
        .width = WIDTH,
        .height = HEIGHT,
        .format = GFX_BGRA8888};
    int64_t handle =
        call(GFX_SURFACE_CREATE, &create, sizeof(create));
    if (handle <= 0)
    {
        return 21;
    }
    gfx_info_request_t info = {
        .header = GFX_REQUEST(gfx_info_request_t),
        .handle = handle};
    int64_t address = handle_call(GFX_SURFACE_MAP, handle);
    if (address <= 0 ||
        call(GFX_SURFACE_INFO, &info, sizeof(info)) ||
        info.access != GFX_ACCESS_DRAWING ||
        info.width != WIDTH || info.height != HEIGHT ||
        info.pitch != WIDTH * 4 || info.revision ||
        info.owner_pid !=
            (uint64_t)kernos_call(KERNOS_GETPID, 0, 0, 0) ||
        handle_call(GFX_DISPLAY_ACQUIRE, handle) !=
            K_BUSY ||
        publish(GFX_SURFACE_PUBLISH,
                handle,
                (uint64_t)session + 1) != K_NOENT)
    {
        return 22;
    }

    uint32_t *pixels = (uint32_t *)(uintptr_t)address;
    if (pixels[0] || pixels[WIDTH * HEIGHT - 1])
    {
        return 23;
    }
    for (unsigned y = 0; y < HEIGHT; y++)
    {
        for (unsigned x = 0; x < WIDTH; x++)
        {
            pixels[y * WIDTH + x] =
                y >= HEIGHT / 2
                    ? (x < WIDTH / 2 ? 0xFF0000FF
                                     : 0xFFFFFF00)
                    : (x < WIDTH / 2 ? 0xFF00FF00
                                     : 0xFFFF0000);
        }
    }
    pixels[0] = 0xFF0000C3;
    if (commit(handle, (gfx_rect_t){0, 0, WIDTH, HEIGHT}) ||
        commit(handle, (gfx_rect_t){INT32_MIN, 1, 10, 1}))
    {
        return 24;
    }
    pixels[WIDTH * 9 + 9] = 0xFFFF00FF;
    PRINT("Client ready to publish\n");

    for (;;)
    {
        user_event_t event;
        int status = proc_event(&event);
        if (status == K_AGAIN)
        {
            proc_yield();
            continue;
        }
        if (status < 0)
        {
            return 25;
        }
        if (event.type != INPUT_KEY ||
            event.flags != INPUT_PRESS)
        {
            continue;
        }
        switch (event.code)
        {
        case KEY_P:
        {
            int64_t view = publish(GFX_SURFACE_PUBLISH,
                                   handle,
                                   session);
            if (view <= 0 || view == handle ||
                publish(GFX_SURFACE_PUBLISH,
                        handle,
                        session) != view ||
                handle_call(GFX_SURFACE_MAP, view) !=
                    K_NOENT)
            {
                return 26;
            }
            break;
        }
        case KEY_U:
            pixels[WIDTH * 2 + 2] = 0xFF00FFFF;
            if (commit(handle, (gfx_rect_t){-3, -4, 9, 8}))
            {
                return 27;
            }
            break;
        case KEY_R:
            if (publish(GFX_SURFACE_UNPUBLISH,
                        handle,
                        session) ||
                publish(GFX_SURFACE_UNPUBLISH,
                        handle,
                        session) != K_NOENT)
            {
                return 28;
            }
            break;
        case KEY_D:
            if (handle_call(GFX_SURFACE_DESTROY, handle) ||
                handle_call(GFX_SURFACE_MAP, handle) !=
                    K_NOENT)
            {
                return 29;
            }
            return 0;
        case KEY_E:
            if (session_call(GFX_SESSION_GET) != K_NOENT ||
                publish(GFX_SURFACE_PUBLISH,
                        handle,
                        session) != K_NOENT)
            {
                return 30;
            }
            return 31;
        case KEY_M:
            if (!extra_surface(session))
            {
                return 32;
            }
            break;
        case KEY_X:
            return 0;
        }
    }
}
