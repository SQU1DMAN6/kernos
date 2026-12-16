#include "../../kernel/include/inspect_api.h"
#include "../../kernel/include/storage_api.h"
#include "../lib/admin.h"
#include "../lib/panel.h"
#include "../lib/process.h"

static gfx_surface_t surface;
static unsigned page, selected, top;
static uint32_t pointer_buttons;
static uint64_t selected_pid, target, request;
static int confirm, protected, approved;
static const char *message;
static const uint32_t ink = 0xFFE9F1EF;

static int64_t query (
    unsigned operation, const void *request, size_t size
)
{
    return kernos_call(
        USER_INSPECT_V1, operation, request, size
    );
}

static void field (
    unsigned y, const char *name, uint64_t value
)
{
    panel_text(&surface, 8, y, name, ink);
    panel_value(&surface, 240, y, value, ink);
}

static const char *state (
    unsigned value
)
{
    switch (value)
    {
    case INSPECT_RUNNABLE:
        return "Runnable";
    case INSPECT_IDLE:
        return "Idle";
    case INSPECT_EXITING:
        return "Exiting";
    default:
        return "Exited";
    }
}

static int draw (
    void
)
{
    inspect_summary_t summary = {
        .header = INSPECT_REQUEST(inspect_summary_t)};
    if (query(INSPECT_SUMMARY, &summary, sizeof(summary)) <=
        0)
    {
        return 1;
    }
    gfx_fill(&surface,
             (gfx_rect_t){
                 0, 0, surface.width, surface.height},
             0xFF141B25);
    gfx_fill(&surface,
             (gfx_rect_t){0, 0, surface.width, 24},
             0xFF25394B);
    panel_text(&surface,
               8,
               4,
               "1 Processes  2 Resources  3 Storage  4 "
               "Recent exits",
               ink);
    if (!page)
    {
        panel_text(&surface,
                   8,
                   27,
                   "PID      Parent   State       Owned "
                   "pages      Executable",
                   ink);
        inspect_process_t detail = {0};
        unsigned rows = (surface.height - 198) / 16;
        if (selected >= summary.processes)
        {
            selected = summary.processes
                           ? summary.processes - 1
                           : 0;
        }
        if (selected < top)
        {
            top = selected;
        }
        else if (selected >= top + rows)
        {
            top = selected - rows + 1;
        }
        for (unsigned i = top;
             i < summary.processes && i < top + rows;
             i++)
        {
            inspect_process_t process = {
                .header =
                    INSPECT_REQUEST(inspect_process_t),
                .generation = summary.generation,
                .index = i,
            };
            if (query(INSPECT_PROCESS,
                      &process,
                      sizeof(process)) <= 0)
            {
                break;
            }
            unsigned y = 48 + (i - top) * 16;
            if (i == selected)
            {
                gfx_fill(&surface,
                         (gfx_rect_t){
                             0, y, surface.width, 16},
                         0xFF006E77);
                detail = process;
            }
            panel_value(&surface, 8, y, process.pid, ink);
            panel_value(
                &surface, 80, y, process.parent, ink
            );
            panel_text(
                &surface, 150, y, state(process.state), ink
            );
            panel_value(
                &surface, 248, y, process.owned_pages, ink
            );
            const char *base = process.path;
            for (const char *p = base; *p; p++)
            {
                if (*p == '/')
                {
                    base = p + 1;
                }
            }
            panel_text(&surface, 400, y, base, ink);
        }
        selected_pid = detail.pid;
        protected = detail.protected_task;
        unsigned y = surface.height - 150;
        panel_text(&surface, 8, y, detail.path, ink);
        field(y + 16,
              "Surface pages",
              detail.surface_pages);
        panel_text(&surface,
                   8,
                   y + 32,
                   detail.terminal ? "Terminal attached"
                                   : "No terminal endpoint",
                   ink);
        panel_text(&surface,
                   8,
                   y + 48,
                   detail.protected_task
                       ? "Protected process"
                       : "Delete to request termination",
                   ink);
        inspect_context_t context = {
            .header = INSPECT_REQUEST(inspect_context_t),
            .generation = summary.generation,
            .pid = detail.pid};
        if (detail.pid && query(INSPECT_CONTEXT,
                                &context,
                                sizeof(context)) > 0)
        {
            field(y + 64,
                  "Graphics session",
                  context.graphics_session);
            panel_text(&surface,
                       8,
                       y + 80,
                       "Allocated / committed pages",
                       ink);
            panel_value(&surface,
                        248,
                        y + 80,
                        context.allocation_pages,
                        ink);
            panel_value(&surface,
                        320,
                        y + 80,
                        context.committed_pages,
                        ink);
        }
    }
    else if (page == 1)
    {
        field(36,
              "Managed physical pages",
              summary.total_pages);
        field(56,
              "Used physical pages",
              summary.total_pages - summary.free_pages);
        field(76,
              "Free physical pages",
              summary.free_pages);
        field(96,
              "Kernel heap used bytes",
              summary.heap_used);
        field(116,
              "Kernel heap total bytes",
              summary.heap_total);
        field(136, "Runnable processes", summary.runnable);
        field(156, "Idle processes", summary.idle);
        field(176,
              "Graphics sessions",
              summary.graphics_sessions);
        field(196, "Surface pages", summary.surface_pages);
        gfx_display_t display;
        if (!gfx_display_info(&display))
        {
            field(228, "Display width", display.width);
            field(248, "Display height", display.height);
            field(268,
                  "Framebuffer depth",
                  display.bits_per_pixel);
            field(288, "Framebuffer pitch", display.pitch);
        }
    }
    else if (page == 2)
    {
        panel_text(&surface,
                   8,
                   28,
                   "Volume   Transport     Type      "
                   "Access     Capacity MiB",
                   ink);
        unsigned y = 48;
        for (unsigned index = 0; y + 16 < surface.height;
             index++)
        {
            storage_list_request_t disk = {
                .header =
                    STORAGE_REQUEST(storage_list_request_t),
                .index = index,
            };
            if (kernos_call(USER_STORAGE_V1,
                            STORAGE_LIST_V1,
                            &disk,
                            sizeof(disk)) <= 0)
            {
                break;
            }
            if (disk.kind == 0)
            {
                panel_text(&surface, 8, y, disk.model, ink);
            }
            else
            {
                panel_value(
                    &surface, 8, y, disk.partition, ink
                );
                panel_text(&surface,
                           80,
                           y,
                           disk.transport == 1 ? "NVMe"
                                               : "SATA",
                           ink);
                panel_text(&surface,
                           192,
                           y,
                           disk.filesystem == 1 ? "FAT32"
                                                : "Unknown",
                           ink);
                panel_text(&surface,
                           272,
                           y,
                           disk.mode == 2   ? "RW"
                           : disk.mode == 1 ? "RO"
                                            : "-",
                           ink);
                panel_value(&surface,
                            360,
                            y,
                            disk.capacity_bytes /
                                (1024 * 1024),
                            ink);
            }
            y += 16;
        }
    }
    else
    {
        panel_text(
            &surface,
            8,
            28,
            "PID       Exit status or exception vector",
            ink
        );
        for (unsigned i = 0; i < summary.recent && i < 16;
             i++)
        {
            inspect_exit_t exit = {
                .header = INSPECT_REQUEST(inspect_exit_t),
                .index = i};
            if (query(INSPECT_EXIT, &exit, sizeof(exit)) <=
                0)
            {
                break;
            }
            unsigned y = 48 + i * 16;
            panel_value(&surface, 8, y, exit.pid, ink);
            panel_text(&surface,
                       80,
                       y,
                       exit.faulted ? "Fault" : "Exit",
                       ink);
            if (!exit.faulted && exit.status < 0)
            {
                panel_text(&surface, 144, y, "-", ink);
            }
            panel_value(&surface,
                        152,
                        y,
                        exit.faulted ? exit.vector
                        : exit.status < 0
                            ? -(int64_t)exit.status
                            : exit.status,
                        ink);
        }
    }
    if (page == 0)
    {
        if (confirm || request || approved)
        {
            field(surface.height - 24,
                  "Target PID",
                  target);
        }
        if (message)
        {
            panel_text(&surface,
                       8,
                       surface.height - 40,
                       message,
                       ink);
        }
    }
    return panel_present(&surface);
}

static void poll_action (
    void
)
{
    if (request)
    {
        int status = admin_result(request, 0);
        if (status == K_AGAIN)
        {
            return;
        }
        request = 0;
        approved = !status;
        message = status ? admin_message(status)
                         : "Termination approved; awaiting "
                           "exit record";
    }
    if (!approved)
    {
        return;
    }
    for (unsigned i = 0; i < 16; i++)
    {
        inspect_exit_t exit = {
            .header = INSPECT_REQUEST(inspect_exit_t),
            .index = i};
        if (query(INSPECT_EXIT, &exit, sizeof(exit)) <= 0)
        {
            break;
        }
        if (exit.pid == target)
        {
            message =
                exit.status == 143 && !exit.faulted
                    ? "Termination approved; exit confirmed"
                    : "Target exit recorded";
            approved = 0;
            break;
        }
    }
}

int main (
    void
)
{
    if (!panel_open(&surface, 640, 416))
    {
        return 1;
    }
    uint64_t updated = 0;
    const user_request_header_t timer =
        PROCESS_REQUEST(user_request_header_t);
    kernos_call(USER_PROCESS_V1,
                PROCESS_ENABLE_ABSOLUTE_POINTER,
                &timer,
                sizeof(timer));
    for (;;)
    {
        user_event_t event;
        while (!proc_event(&event))
        {
            if (event.type == INPUT_RESET)
            {
                pointer_buttons = 0;
            }
            else if (!page &&
                     event.type == INPUT_POINTER_ABSOLUTE)
            {
                if ((event.buttons & 1) &&
                    !(pointer_buttons & 1) &&
                    event.y >= 48 &&
                    event.y < (int)surface.height - 150 &&
                    !confirm && !request)
                {
                    selected = top + (event.y - 48) / 16;
                    updated = 0;
                }
                pointer_buttons = event.buttons;
            }
            if (event.type != INPUT_KEY ||
                !(event.flags & INPUT_PRESS))
            {
                continue;
            }
            if (event.code == 1 && request)
            {
                admin_result(request, 1);
                request = 0;
                message = "Request cancelled";
            }
            else if (confirm)
            {
                if (event.code == 0x1C)
                {
                    int64_t id =
                        admin_request(ADMIN_TERMINATE,
                                      target);
                    request = id > 0 ? id : 0;
                    message =
                        id > 0 ? "Press Ctrl+Alt+F12 for "
                                 "the administrator console"
                               : admin_message(id);
                    confirm = 0;
                }
                else if (event.code == 1)
                {
                    confirm = 0;
                    message = "Request cancelled";
                }
            }
            else if (event.code == 1)
            {
                return 0;
            }
            else if (!page && !request && !approved &&
                     event.code == 0x153 && selected_pid)
            {
                if (protected)
                {
                    message = "Protected process";
                }
                else
                {
                    target = selected_pid;
                    confirm = 1;
                    message = "Request termination? Enter "
                              "to confirm, Esc to cancel";
                }
            }
            else if (event.code >= 2 && event.code <= 5)
            {
                page = event.code - 2;
            }
            if (event.code == 0x148 && selected)
            {
                selected--;
            }
            if (event.code == 0x150 && selected < 15)
            {
                selected++;
            }
            updated = 0;
        }
        uint64_t now = kernos_call(USER_PROCESS_V1,
                                   PROCESS_TIME,
                                   &timer,
                                   sizeof(timer));
        if (now >= updated)
        {
            poll_action();
            if (draw())
            {
                return 2;
            }
            updated = now + 300;
        }
        proc_idle();
    }
}
