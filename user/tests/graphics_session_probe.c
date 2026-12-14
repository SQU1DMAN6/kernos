#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../lib/graphics.h"
#include "../lib/process.h"

#define PRINT(s)                                           \
    kernos_call(KERNOS_WRITE, 1, (s), sizeof(s) - 1)
#define WIDTH 128U
#define HEIGHT 96U
#define LEFT 40
#define TOP 32
#define BASE 0xFF101C2CU
#define GREEN 0xFF00FF00U
#define CYAN 0xFF00FFFFU
#define YELLOW 0xFFFFFF00U
#define PURPLE 0xFFFF00FFU
#define ORANGE 0xFFFF8000U

enum
{
    KEY_ESCAPE = 1,
    KEY_TAB = 15,
    KEY_T = 0x14
};

static int64_t handle_call (
    unsigned op, uint64_t handle
)
{
    const gfx_handle_request_t request = {
        .header = GFX_REQUEST(gfx_handle_request_t),
        .handle = handle};
    return kernos_call(
        USER_GRAPHICS_V1, op, &request, sizeof(request)
    );
}

static int invalid_requests (
    void
)
{
    gfx_create_request_t request = {
        .header = GFX_REQUEST(gfx_create_request_t),
        .width = 16,
        .height = 16,
        .format = GFX_BGRA8888};
    const gfx_display_request_t readable = {
        .header = GFX_REQUEST(gfx_display_request_t)};
    process_event_request_t event = {
        .header = PROCESS_REQUEST(process_event_request_t)};
    const process_spawn_request_t spawn = {
        .header = PROCESS_REQUEST(process_spawn_request_t),
        .path = 1};
    if (kernos_call(USER_GRAPHICS_V1,
                    GFX_SURFACE_CREATE,
                    &request,
                    sizeof(request) - 1) != K_INVALID ||
        kernos_call(USER_GRAPHICS_V1,
                    GFX_SURFACE_CREATE,
                    (void *)0xFFFFFFFFFC,
                    sizeof(request)) != K_RANGE ||
        kernos_call(USER_GRAPHICS_V1,
                    GFX_DISPLAY_INFO,
                    &readable,
                    sizeof(readable) - 1) != K_INVALID ||
        kernos_call(USER_GRAPHICS_V1,
                    GFX_DISPLAY_INFO,
                    (const void *)invalid_requests,
                    sizeof(readable)) != K_RANGE ||
        kernos_call(USER_GRAPHICS_V1,
                    UINT64_MAX,
                    &request,
                    sizeof(request)) != K_INVALID ||
        kernos_call(USER_PROCESS_V1,
                    PROCESS_SPAWN,
                    &spawn,
                    sizeof(spawn)) != K_RANGE ||
        kernos_call(USER_PROCESS_V1,
                    PROCESS_EVENT,
                    (const void *)invalid_requests,
                    sizeof(event)) != K_RANGE ||
        kernos_call(USER_PROCESS_V1,
                    UINT64_MAX,
                    &event,
                    sizeof(event)) != K_INVALID)
    {
        return 0;
    }

    request.header.version++;
    event.header.version++;
    if (kernos_call(USER_GRAPHICS_V1,
                    GFX_SURFACE_CREATE,
                    &request,
                    sizeof(request)) != K_UNSUPPORTED ||
        kernos_call(USER_PROCESS_V1,
                    PROCESS_EVENT,
                    &event,
                    sizeof(event)) != K_UNSUPPORTED)
    {
        return 0;
    }
    request.header = (user_request_header_t)GFX_REQUEST(
        gfx_create_request_t
    );
    event.header = (user_request_header_t)PROCESS_REQUEST(
        process_event_request_t
    );
    request.header.size++;
    event.header.flags = 1;
    if (kernos_call(USER_GRAPHICS_V1,
                    GFX_SURFACE_CREATE,
                    &request,
                    sizeof(request)) != K_INVALID ||
        kernos_call(USER_PROCESS_V1,
                    PROCESS_EVENT,
                    &event,
                    sizeof(event)) != K_INVALID)
    {
        return 0;
    }
    request.header.size = sizeof(request);
    request.reserved = 1;
    return kernos_call(USER_GRAPHICS_V1,
                       GFX_SURFACE_CREATE,
                       &request,
                       sizeof(request)) == K_INVALID;
}

static int64_t wait_view (
    uint64_t pid, uint64_t after
)
{
    for (;;)
    {
        int64_t view = gfx_next_view(after);
        if (view)
        {
            return view;
        }
        user_exit_t result;
        if (proc_wait(pid, &result) != K_AGAIN)
        {
            return K_NOENT;
        }
        proc_yield();
    }
}

static int mapped_view (
    uint64_t handle,
    uint64_t pid,
    uint64_t revision,
    const uint32_t **view
)
{
    gfx_info_request_t info;
    const gfx_commit_request_t damage = {
        .header = GFX_REQUEST(gfx_commit_request_t),
        .handle = handle,
        .damage = {0, 0, 1, 1}};
    const uint32_t *again;
    return !gfx_info(handle, &info) &&
           info.access == GFX_ACCESS_COMMITTED &&
           info.owner_pid == pid &&
           info.byte_length == WIDTH * HEIGHT * 4 &&
           info.width == WIDTH && info.height == HEIGHT &&
           info.pitch == WIDTH * 4 &&
           info.format == GFX_BGRA8888 &&
           info.revision == revision &&
           handle_call(GFX_SURFACE_DESTROY, handle) ==
               K_NOENT &&
           handle_call(GFX_DISPLAY_ACQUIRE, handle) ==
               K_NOENT &&
           kernos_call(USER_GRAPHICS_V1,
                       GFX_SURFACE_COMMIT,
                       &damage,
                       sizeof(damage)) == K_NOENT &&
           !gfx_view_map(handle, view) &&
           !gfx_view_map(handle, &again) &&
           again == *view &&
           (*view)[9 * WIDTH + 9] == GREEN;
}

static int snapshot_checks (
    uint64_t handle, const uint32_t *view
)
{
    uint32_t rows[] = {
        PURPLE, PURPLE, PURPLE, PURPLE, PURPLE};
    gfx_rect_t source = {0, 0, 1, 2};
    if (gfx_view_read(
            handle, source, rows, sizeof(rows), 12
        ) ||
        rows[0] != 0xFF0000C3 || rows[1] != PURPLE ||
        rows[2] != PURPLE || rows[3] != GREEN ||
        rows[4] != PURPLE)
    {
        return 0;
    }
    return gfx_view_read(handle, source, rows, 15, 12) ==
               K_RANGE &&
           gfx_view_read(
               handle, source, rows, sizeof(rows), 3
           ) == K_RANGE &&
           gfx_view_read(handle,
                         source,
                         (void *)view,
                         sizeof(rows),
                         12) == K_RANGE &&
           gfx_view_read(handle,
                         (gfx_rect_t){WIDTH - 1, 0, 2, 1},
                         rows,
                         sizeof(rows),
                         12) == K_INVALID;
}

static int collect (
    uint64_t child, int expected
)
{
    user_exit_t result;
    int status;
    do
    {
        status = proc_wait(child, &result);
        if (status == K_AGAIN)
        {
            proc_yield();
        }
    } while (status == K_AGAIN);
    return !status && !result.faulted &&
           result.status == expected &&
           proc_wait(child, &result) == K_NOENT;
}

static int mark (
    gfx_surface_t *canvas, int x, uint32_t colour
)
{
    gfx_fill(canvas, (gfx_rect_t){x, 80, 12, 12}, colour);
    return gfx_present(canvas);
}

static int focus_loop (
    gfx_surface_t *canvas, uint64_t child
)
{
    int pointer_seen = 0;
    uint32_t last_buttons = 0;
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
            return status;
        }
        if (event.type == INPUT_POINTER)
        {
            if ((event.x || event.y) && !pointer_seen)
            {
                pointer_seen = 1;
                if (mark(canvas, 270, YELLOW))
                {
                    return K_IO;
                }
            }
            if ((event.x || event.y) &&
                (event.buttons & 1) &&
                mark(canvas, 240, ORANGE))
            {
                return K_IO;
            }
            if (event.buttons != last_buttons)
            {
                last_buttons = event.buttons;
                if (mark(canvas,
                         300,
                         event.buttons & 1 ? GREEN : CYAN))
                {
                    return K_IO;
                }
            }
        }
        if (event.type == INPUT_RESET && pointer_seen)
        {
            last_buttons = 0;
            if (mark(canvas, 360, ORANGE))
            {
                return K_IO;
            }
        }
        if (event.type != INPUT_KEY)
        {
            continue;
        }
        if (event.code == KEY_T &&
            (!event.flags ||
             (event.modifiers & (INPUT_CTRL | INPUT_ALT)) ==
                 (INPUT_CTRL | INPUT_ALT)) &&
            mark(canvas, 330, event.flags ? PURPLE : CYAN))
        {
            return K_IO;
        }
        if (event.flags != INPUT_PRESS)
        {
            continue;
        }
        if (event.code == KEY_ESCAPE)
        {
            return KEY_ESCAPE;
        }
        if (event.code == KEY_TAB)
        {
            if (proc_focus(child) ||
                mark(canvas, 390, GREEN))
            {
                return K_IO;
            }
            return KEY_TAB;
        }
    }
}

static int exercise_updates (
    gfx_surface_t *canvas,
    uint64_t child,
    uint64_t handle,
    const uint32_t *view,
    int revoked,
    int publisher_exit
)
{
    gfx_info_request_t info;
    while (!gfx_info(handle, &info) && info.revision == 1 &&
           !revoked)
    {
        proc_yield();
    }
    uint32_t sample;
    if (!revoked)
    {
        if (gfx_info(handle, &info) || info.revision != 2 ||
            gfx_view_read(handle,
                          (gfx_rect_t){2, 2, 1, 1},
                          &sample,
                          sizeof(sample),
                          sizeof(sample)) ||
            sample != CYAN)
        {
            return 0;
        }
        gfx_pixel(canvas, LEFT + 2, TOP + 2, sample);
        if (gfx_view_read(handle,
                          (gfx_rect_t){9, 9, 1, 1},
                          &sample,
                          sizeof(sample),
                          sizeof(sample)) ||
            sample != GREEN || gfx_present(canvas))
        {
            return 0;
        }
    }

    while (!gfx_info(handle, &info))
    {
        proc_yield();
    }
    const uint32_t *current;
    if (gfx_view_map(handle, &current) != K_NOENT ||
        gfx_view_unmap(handle) != K_NOENT ||
        gfx_view_read(handle,
                      (gfx_rect_t){0, 0, 1, 1},
                      &sample,
                      sizeof(sample),
                      sizeof(sample)) != K_NOENT ||
        gfx_next_view(0) != 0)
    {
        return 0;
    }
    if (revoked)
    {
        return *(const volatile uint32_t *)view == CYAN;
    }
    if (mark(canvas, 420, ORANGE))
    {
        return 0;
    }
    int64_t next = wait_view(child, handle);
    if (next <= 0 ||
        !mapped_view(next, child, 2, &current) ||
        current[2 * WIDTH + 2] != CYAN ||
        mark(canvas, 450, YELLOW))
    {
        return 0;
    }
    int64_t other = wait_view(child, next);
    if (other <= 0 || gfx_next_view(0) != next ||
        gfx_next_view(next) != other ||
        gfx_next_view(other) || gfx_info(other, &info) ||
        info.width != 32 || info.height != 1 ||
        info.owner_pid != child ||
        info.access != GFX_ACCESS_COMMITTED ||
        gfx_view_map(other, &current) || current[0] ||
        mark(canvas, 470, GREEN))
    {
        return 0;
    }
    // The publisher can explicitly destroy the surface or
    // let process reaping destroy it. Either route must
    // invalidate the same view.
    if (!collect(child, 0) ||
        gfx_info(next, &info) != K_NOENT ||
        gfx_view_map(next, &current) != K_NOENT ||
        gfx_view_map(other, &current) != K_NOENT ||
        gfx_next_view(0) != 0)
    {
        return 0;
    }
    if (publisher_exit)
    {
        PRINT(
            "Publisher exit revoked its committed view\n"
        );
    }
    return 1;
}

int main (
    int argc, char **argv
)
{
    const char *mode = argc > 1 ? argv[1] : "normal";
    const char *client =
        argc > 2 ? argv[2]
                 : "RAM:/apps/tests/graphics_client.elf";
    int64_t session;
    gfx_display_t display;
    gfx_surface_t canvas;
    if (!invalid_requests() || gfx_display_info(&display) ||
        display.width < 480 || display.height < 240 ||
        gfx_create(&canvas,
                   display.width,
                   display.height) ||
        gfx_session(GFX_SESSION_GET) != K_NOENT ||
        gfx_next_view(0) != K_NOENT ||
        (session = gfx_session(GFX_SESSION_BEGIN)) <= 0 ||
        gfx_session(GFX_SESSION_GET) != session ||
        gfx_session(GFX_SESSION_BEGIN) != K_BUSY ||
        gfx_publish(GFX_SURFACE_PUBLISH,
                    canvas.handle,
                    session) != K_NOENT ||
        gfx_next_view(0))
    {
        return 40;
    }
    PRINT("Waiting for explicit surface publication\n");
    int64_t child = proc_spawn(client);
    if (child <= 0 || proc_focus(UINT64_MAX) != K_NOENT ||
        proc_focus(child))
    {
        return 41;
    }
    int64_t handle = wait_view(child, 0);
    const uint32_t *view;
    if (handle <= 0 || gfx_next_view(handle) ||
        !mapped_view(handle, child, 1, &view) ||
        view[0] != 0xFF0000C3 || gfx_view_unmap(handle) ||
        !mapped_view(handle, child, 1, &view))
    {
        return 42;
    }

    gfx_fill(&canvas,
             (gfx_rect_t){
                 0, 0, display.width, display.height},
             BASE);
    size_t start = TOP * (size_t)canvas.width + LEFT;
    size_t capacity =
        ((size_t)canvas.width * canvas.height - start) *
        sizeof(uint32_t);
    if (!snapshot_checks(handle, view) ||
        gfx_view_read(handle,
                      (gfx_rect_t){0, 0, WIDTH, HEIGHT},
                      canvas.pixels + start,
                      capacity,
                      canvas.width * sizeof(uint32_t)) ||
        proc_focus(kernos_call(KERNOS_GETPID, 0, 0, 0)) ||
        gfx_present(&canvas) || gfx_acquire(&canvas))
    {
        return 43;
    }

    int key = focus_loop(&canvas, child);
    if (key == KEY_TAB)
    {
        if (!exercise_updates(&canvas,
                              child,
                              handle,
                              view,
                              strcmp(mode, "revoked"),
                              strcmp(mode,
                                     "publisher-exit")))
        {
            return 44;
        }
        PRINT("Graphics API v1 session checks passed\n");
        return 0;
    }
    if (key != KEY_ESCAPE)
    {
        return 45;
    }
    if (strcmp(mode, "readonly"))
    {
        *(volatile uint32_t *)view = CYAN;
        return 46;
    }
    if (strcmp(mode, "nx"))
    {
        __asm__ volatile("call *%0" ::"r"(view) : "memory");
        return 47;
    }
    const uint32_t *previous_view = view;
    if (gfx_session(GFX_SESSION_END) ||
        gfx_session(GFX_SESSION_GET) != K_NOENT ||
        gfx_next_view(0) != K_NOENT ||
        gfx_view_map(handle, &view) != K_NOENT ||
        proc_focus(child))
    {
        return 48;
    }
    if (strcmp(mode, "closed-view"))
    {
        return *(const volatile uint32_t *)previous_view ==
               CYAN;
    }
    PRINT("Session closed while client was alive\n");
    if (!collect(child, 31) ||
        gfx_session(GFX_SESSION_BEGIN) <= session ||
        gfx_next_view(0) || gfx_session(GFX_SESSION_END))
    {
        return 49;
    }
    PRINT("Graphics API v1 session checks passed\n");
    return 0;
}
