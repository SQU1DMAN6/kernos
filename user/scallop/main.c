#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../lib/config.h"
#include "../lib/process.h"
#include "desktop.h"

static desktop_t desktop;

static uint64_t stamp (
    void
)
{
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

static void redraw (
    desktop_t *d
)
{
    damage(
        d, (rect_t){0, 0, d->canvas.width, d->canvas.height}
    );
}

static int max (
    int a, int b
)
{
    return a > b ? a : b;
}

static int clamp (
    int64_t value, int low, int high
)
{
    return value < low    ? low
           : value > high ? high
                          : (int)value;
}

static window_t *find_window (
    desktop_t *d, uint64_t view
)
{
    for (unsigned i = 0; i < d->used; i++)
    {
        if (d->windows[i].view == view)
        {
            return &d->windows[i];
        }
    }
    return 0;
}

static void set_focus (
    desktop_t *d, window_t *w
)
{
    if (!w || w->view != d->focus)
    {
        d->capture = 0;
    }
    window_t *former = find_window(d, d->focus);
    if (former)
    {
        damage(d, former->frame);
    }
    if (!w)
    {
        d->focus = 0;
        proc_focus(kernos_call(KERNOS_GETPID, 0, 0, 0));
        return;
    }
    window_t selected = *w;
    selected.hidden = 0;
    unsigned index = w - d->windows;
    for (unsigned i = index; i + 1 < d->used; i++)
    {
        d->windows[i] = d->windows[i + 1];
    }
    d->windows[d->used - 1] = selected;
    d->focus = selected.view;
    proc_focus(selected.pid);
    damage(d, selected.frame);
}

static void focus_last (
    desktop_t *d
)
{
    for (unsigned i = d->used; i; i--)
    {
        if (!d->windows[i - 1].hidden)
        {
            set_focus(d, &d->windows[i - 1]);
            return;
        }
    }
    set_focus(d, 0);
}

static void message (
    desktop_t *d, const char *text
)
{
    d->message = text;
    damage(d,
           (rect_t){0,
                    0,
                    d->canvas.width,
                    ui_px(d, d->appearance.panel)});
}

static void resize (
    desktop_t *d, window_t *w, rect_t f
)
{
    damage(d, w->frame);
    f.w = clamp(f.w, ui_px(d, 112), d->canvas.width);
    f.h = clamp(f.h,
                ui_px(d, 72),
                d->canvas.height -
                    ui_px(d, d->appearance.panel));
    f.x = clamp(f.x, 0, d->canvas.width - f.w);
    f.y = clamp(f.y,
                ui_px(d, d->appearance.panel),
                d->canvas.height - f.h);
    w->frame = f;
    damage(d, f);
    const process_window_request_t geometry = {
        .header = PROCESS_REQUEST(process_window_request_t),
        .pid = w->pid,
        .display_width = d->canvas.width,
        .display_height = d->canvas.height,
        .logical_width = d->canvas.width * 100 / d->scale,
        .logical_height = d->canvas.height * 100 / d->scale,
        .content_width = f.w - 2 * ui_px(d, BORDER),
        .content_height = f.h -
                          ui_px(d, d->appearance.title) -
                          ui_px(d, BORDER),
        .scale = d->scale,
        .glyph_width = ui_px(d, 8),
        .glyph_height = ui_px(d, 16),
    };
    kernos_call(USER_PROCESS_V1,
                PROCESS_WINDOW_SET,
                &geometry,
                sizeof(geometry));
}

static child_t *find_child (
    desktop_t *d, uint64_t pid
)
{
    for (unsigned i = 0; i < WINDOW_LIMIT; i++)
    {
        if (d->children[i].pid == pid)
        {
            return &d->children[i];
        }
    }
    return 0;
}

void surface_changes (
    desktop_t *d
)
{
    gfx_info_request_t fresh[WINDOW_LIMIT];
    unsigned count = 0;
    int wallpaper_seen = 0;
    for (unsigned i = 0; i < d->used; i++)
    {
        window_t *w = &d->windows[i];
        w->seen = !w->width && find_child(d, w->pid);
    }
    int64_t handle = 0;
    while ((handle = gfx_next_view(handle)) > 0 &&
           count < WINDOW_LIMIT)
    {
        gfx_info_request_t info;
        if (gfx_info(handle, &info))
        {
            continue;
        }
        if (info.owner_pid == d->wallpaper_pid)
        {
            if (info.width == d->canvas.width &&
                info.height == d->canvas.height)
            {
                wallpaper_seen = 1;
                if (d->wallpaper_view != info.handle ||
                    d->wallpaper_revision != info.revision)
                {
                    d->wallpaper_view = info.handle;
                    d->wallpaper_revision = info.revision;
                    redraw(d);
                }
            }
            continue;
        }
        fresh[count++] = info;
        window_t *w = find_window(d, handle);
        if (w)
        {
            w->seen = 1;
            if (w->revision != info.revision)
            {
                w->revision = info.revision;
                if (!w->hidden)
                {
                    damage(d, w->frame);
                }
            }
        }
    }
    if (!wallpaper_seen && d->wallpaper_view)
    {
        d->wallpaper_view = 0;
        redraw(d);
    }
    for (unsigned i = 0; i < count; i++)
    {
        const gfx_info_request_t *info = &fresh[i];
        if (find_window(d, info->handle))
        {
            continue;
        }
        window_t *replacement = 0;
        unsigned previous = 0, incoming = 0;
        for (unsigned j = 0; j < count; j++)
        {
            incoming +=
                fresh[j].owner_pid == info->owner_pid;
        }
        for (unsigned j = 0; j < d->used; j++)
        {
            if (d->windows[j].pid == info->owner_pid)
            {
                previous++;
                if (!d->windows[j].seen ||
                    !d->windows[j].width)
                {
                    replacement = &d->windows[j];
                }
            }
        }
        if (replacement && previous == 1 && incoming == 1)
        {
            if (d->focus == replacement->view)
            {
                d->focus = info->handle;
            }
            if (d->drag_view == replacement->view)
            {
                d->drag_view = info->handle;
            }
            if (d->capture == replacement->view)
            {
                d->capture = info->handle;
            }
            if (!replacement->width)
            {
                rect_t frame = replacement->frame;
                frame.w =
                    max(frame.w,
                        info->width + 2 * ui_px(d, BORDER));
                frame.h =
                    max(frame.h,
                        info->height +
                            ui_px(d, d->appearance.title) +
                            ui_px(d, BORDER));
                resize(d, replacement, frame);
            }
            replacement->view = info->handle;
            replacement->width = info->width;
            replacement->height = info->height;
            replacement->revision = info->revision;
            replacement->seen = 1;
            damage(d, replacement->frame);
        }
    }
    for (unsigned i = 0; i < d->used;)
    {
        if (d->windows[i].seen)
        {
            i++;
            continue;
        }
        window_t *old = &d->windows[i];
        child_t *child = find_child(d, old->pid);
        if (child)
        {
            child->remembered = old->frame;
            child->hidden = old->hidden;
        }
        damage(d, old->frame);
        if (old->view == d->drag_view)
        {
            d->drag = 0;
        }
        for (unsigned j = i + 1; j < d->used; j++)
        {
            d->windows[j - 1] = d->windows[j];
        }
        d->used--;
    }
    if (d->focus && !find_window(d, d->focus))
    {
        focus_last(d);
    }
    for (unsigned i = 0;
         i < count && d->used < WINDOW_LIMIT;
         i++)
    {
        const gfx_info_request_t *info = &fresh[i];
        if (find_window(d, info->handle))
        {
            continue;
        }
        unsigned shift = d->used % 8 * 26;
        window_t *w = &d->windows[d->used++];
        *w = (window_t){.view = info->handle,
                        .pid = info->owner_pid,
                        .width = info->width,
                        .height = info->height,
                        .revision = info->revision};
        child_t *child = find_child(d, w->pid);
        rect_t frame = {
            ui_px(d, 46 + shift),
            ui_px(d, 65 + shift),
            max(ui_px(d, 280),
                info->width + 2 * ui_px(d, BORDER)),
            max(ui_px(d, 160),
                info->height +
                    ui_px(d, d->appearance.title) +
                    ui_px(d, BORDER))};
        if (child && child->remembered.w)
        {
            frame = child->remembered;
            w->hidden = child->hidden;
            child->remembered = (rect_t){0};
        }
        resize(d, w, frame);
        if (!w->hidden)
        {
            set_focus(d, w);
        }
    }
    if (d->menu == 2 && d->selected >= (int)d->used)
    {
        d->selected = d->used ? d->used - 1 : 0;
        d->first = 0;
    }
}

static int route (
    uint64_t operation, uint64_t pid
)
{
    process_focus_request_t request = {
        .header = PROCESS_REQUEST(process_focus_request_t),
        .pid = pid};
    if (operation == PROCESS_ROUTE_INPUT)
    {
        request.header.size = sizeof(request.header);
        return kernos_call(USER_PROCESS_V1,
                           operation,
                           &request,
                           sizeof(request.header));
    }
    return kernos_call(USER_PROCESS_V1,
                       operation,
                       &request,
                       sizeof(request));
}

static void forward (
    user_event_t event
)
{
    const process_event_request_t request = {
        .header = PROCESS_REQUEST(process_event_request_t),
        .event = event};
    kernos_call(USER_PROCESS_V1,
                PROCESS_FORWARD_EVENT,
                &request,
                sizeof(request));
}

static void launch (
    desktop_t *d,
    const char *path,
    const char *name,
    const app_t *entry,
    const char *document
)
{
    if (d->used == WINDOW_LIMIT)
    {
        message(d, "Window limit reached");
        return;
    }
    for (unsigned i = 0; i < WINDOW_LIMIT; i++)
    {
        if (!d->children[i].pid)
        {
            int64_t pid;
            if (entry || document)
            {
                const char *args[PROCESS_ARGUMENT_LIMIT];
                unsigned count =
                    entry ? entry->argument_count : 0;
                if (document &&
                    count == PROCESS_ARGUMENT_LIMIT)
                {
                    message(
                        d, "Application arguments are full"
                    );
                    return;
                }
                for (unsigned j = 0; j < count; j++)
                {
                    args[j] = entry->arguments +
                              entry->argument_offsets[j];
                }
                if (document)
                {
                    args[count++] = document;
                }
                pid = proc_spawn_context(
                    path,
                    args,
                    count,
                    entry && entry->directory[0]
                        ? entry->directory
                        : 0
                );
            }
            else
            {
                pid = proc_spawn(path);
            }
            if (pid < 0)
            {
                message(d, "Unable to launch application");
                return;
            }
            child_t *child = &d->children[i];
            *child = (child_t){.pid = pid};
            unsigned n = 0;
            while (name[n] && n + 1 < sizeof(child->name))
            {
                child->name[n] = name[n];
                n++;
            }
            child->name[n] = 0;
            unsigned shift = d->used % 8 * 26;
            window_t *w = &d->windows[d->used++];
            *w = (window_t){.pid = pid,
                            .view = (1ULL << 63) |
                                    (uint64_t)pid};
            resize(d,
                   w,
                   (rect_t){ui_px(d, 46 + shift),
                            ui_px(d, 65 + shift),
                            ui_px(d, 280),
                            ui_px(d, 160)});
            set_focus(d, w);
            message(d, 0);
            return;
        }
    }
    message(d, "Application limit reached");
}

static const app_t *associated_app (
    desktop_t *d, const char *config, const char *suffix
)
{
    char text[4096];
    if (config_read(config, text, sizeof(text)) < 0)
    {
        return 0;
    }
    for (char *line = text; *line;)
    {
        char *end = line, *equals = 0;
        while (*end && *end != '\n')
        {
            if (*end == '=' && !equals)
            {
                equals = end;
            }
            end++;
        }
        char *next = *end ? end + 1 : end;
        if (end > line && end[-1] == '\r')
        {
            end--;
        }
        *end = 0;
        if (equals && *line != '#')
        {
            *equals++ = 0;
            if (strcmp(line, suffix))
            {
                for (unsigned i = 0; i < d->app_count; i++)
                {
                    if (strcmp(d->apps[i].id, equals))
                    {
                        return &d->apps[i];
                    }
                }
            }
        }
        line = next;
    }
    return 0;
}

static void open_document (
    desktop_t *d
)
{
    char path[FS_MAX_PATH];
    if (proc_clipboard(PROCESS_NEXT_DOCUMENT,
                       path,
                       sizeof(path)) < 0)
    {
        return;
    }
    char suffix[FS_MAX_NAME] = {0};
    const char *extension = path;
    for (const char *p = path; *p; p++)
    {
        if (*p == '/' || *p == '.')
        {
            extension = p;
        }
    }
    if (*extension == '.' &&
        strlen(extension + 1) < FS_MAX_NAME)
    {
        for (unsigned i = 0; extension[i + 1]; i++)
        {
            char ch = extension[i + 1];
            suffix[i] = ch >= 'A' && ch <= 'Z'
                            ? ch + 'a' - 'A'
                            : ch;
        }
    }
    if (*suffix && !discover(d))
    {
        static const char *const locations[] = {
            ASSOCIATION_OVERRIDE,
            ASSOCIATION_CONFIG,
            ASSOCIATION_CONFIG ".recovery",
            ASSOCIATION_DEFAULT};
        for (unsigned i = 0;
             i < sizeof(locations) / sizeof(*locations);
             i++)
        {
            const app_t *entry =
                associated_app(d, locations[i], suffix);
            if (entry)
            {
                launch(
                    d, entry->path, entry->name, entry, path
                );
                return;
            }
        }
    }
    launch(d, "RAM:/system/bin/qpad.elf", "QPad", 0, path);
}

static void collect (
    desktop_t *d
)
{
    user_exit_t wallpaper_result;
    if (d->wallpaper_pid &&
        !proc_wait(d->wallpaper_pid, &wallpaper_result))
    {
        d->wallpaper_pid = 0;
    }
    for (unsigned i = 0; i < WINDOW_LIMIT; i++)
    {
        child_t *c = &d->children[i];
        user_exit_t result;
        if (c->pid && !proc_wait(c->pid, &result))
        {
            c->pid = 0;
            if (result.faulted)
            {
                message(d, "Application faulted");
            }
            else if (result.status && result.status != 143)
            {
                message(d,
                        "Application exited with an error");
            }
        }
    }
}

static void menu (
    desktop_t *d, int which
)
{
    if (which == 1 && discover(d))
    {
        message(d, "Unable to read PATH");
    }
    if (which)
    {
        proc_focus(kernos_call(KERNOS_GETPID, 0, 0, 0));
        d->capture = 0;
    }
    else if (d->menu)
    {
        window_t *w = find_window(d, d->focus);
        if (w)
        {
            proc_focus(w->pid);
        }
    }
    d->menu = which;
    d->selected = d->first = 0;
    redraw(d);
}

static void menu_enter (
    desktop_t *d
)
{
    int which = d->menu;
    int selected = d->selected;
    menu(d, 0);
    if (which == 1)
    {
        if (selected == (int)d->app_count)
        {
            d->quitting = 1;
        }
        else if (selected < (int)d->app_count)
        {
            const app_t *entry = &d->apps[selected];
            launch(d, entry->path, entry->name, entry, 0);
        }
    }
    else if (which == 2 && selected < (int)d->used)
    {
        set_focus(d, &d->windows[selected]);
    }
}

static void minimise (
    desktop_t *d, window_t *w
)
{
    if (w)
    {
        w->hidden = 1;
        damage(d, w->frame);
        if (d->focus == w->view)
        {
            focus_last(d);
        }
    }
}

static void terminal (
    desktop_t *d
)
{
    if (d->terminal)
    {
        launch(d, d->terminal, "Terminal fixture", 0, 0);
        return;
    }
    launch(d,
           "RAM:/system/bin/qtterminal.elf",
           "Terminal",
           0,
           0);
}

static void start_drag (
    desktop_t *d, window_t *w, int mode
)
{
    if (w)
    {
        d->drag = mode;
        d->drag_view = w->view;
        d->original = w->frame;
        d->anchor_x = d->x;
        d->anchor_y = d->y;
    }
}

static int key (
    desktop_t *d, user_event_t e
)
{
    unsigned code = e.code;
    unsigned mods = e.modifiers;
    if ((mods & (INPUT_CTRL | INPUT_ALT)) ==
            (INPUT_CTRL | INPUT_ALT) &&
        code == 0x14)
    {
        terminal(d);
        return 1;
    }
    if ((mods & INPUT_CTRL) && code == 1)
    {
        menu(d, d->menu ? 0 : 1);
        return 1;
    }
    if (d->menu)
    {
        int total =
            d->menu == 1 ? d->app_count + 1 : d->used;
        if (code == 1)
        {
            menu(d, 0);
        }
        else if (code == 0x1C)
        {
            menu_enter(d);
        }
        else if (code == 0x14B || code == 0x14D ||
                 code == 0x0F)
        {
            menu(d, d->menu == 1 ? 2 : 1);
        }
        else if (total && (code == 0x148 || code == 0x150 ||
                           code == 0x147 || code == 0x14F))
        {
            d->selected =
                clamp(d->selected +
                          (code == 0x150 ? 1 : -1),
                      0,
                      total - 1);
            if (code == 0x147 || code == 0x14F)
            {
                d->selected = code == 0x147 ? 0 : total - 1;
            }
            int visible = (d->canvas.height -
                           ui_px(d, d->appearance.panel)) /
                          ui_px(d, 24);
            d->first =
                clamp(d->first,
                      max(0, d->selected - visible + 1),
                      d->selected);
            redraw(d);
        }
        return 1;
    }
    window_t *w = find_window(d, d->focus);
    if (d->drag >= 3)
    {
        window_t *dragged = find_window(d, d->drag_view);
        if (!dragged)
        {
            d->drag = 0;
            return 0;
        }
        rect_t f = dragged->frame;
        if (code == 1)
        {
            resize(d, dragged, d->original);
            d->drag = 0;
        }
        else if (code == 0x1C)
        {
            d->drag = 0;
        }
        else if (code == 0x14B || code == 0x14D ||
                 code == 0x148 || code == 0x150)
        {
            int x = code == 0x14B   ? -16
                    : code == 0x14D ? 16
                                    : 0;
            int y = code == 0x148   ? -16
                    : code == 0x150 ? 16
                                    : 0;
            if (d->drag == 3)
            {
                f.x += ui_px(d, x);
                f.y += ui_px(d, y);
            }
            else
            {
                f.w += ui_px(d, x);
                f.h += ui_px(d, y);
            }
            resize(d, dragged, f);
        }
        return 1;
    }
    if (mods & INPUT_ALT)
    {
        switch (code)
        {
        case 0x0F:
            for (unsigned i = 0; i < d->used; i++)
            {
                if (!d->windows[i].hidden &&
                    d->windows[i].view != d->focus)
                {
                    set_focus(d, &d->windows[i]);
                    break;
                }
            }
            return 1;
        case 0x3E:
            if (w)
            {
                route(PROCESS_TERMINATE, w->pid);
            }
            return 1;
        case 0x41:
        case 0x42:
            start_drag(d, w, code == 0x41 ? 3 : 4);
            return 1;
        case 0x43:
            minimise(d, w);
            return 1;
        default:
            break;
        }
    }
    return 0;
}

static void content_event (
    const desktop_t *d,
    const window_t *w,
    user_event_t e,
    int old_x,
    int old_y
)
{
    int64_t x = w->frame.x + ui_px(d, BORDER);
    int64_t y = w->frame.y + ui_px(d, d->appearance.title);
    int width = w->frame.w - 2 * ui_px(d, BORDER);
    int height = w->frame.h -
                 ui_px(d, d->appearance.title) -
                 ui_px(d, BORDER);
    e.x = ((d->x - x) * w->width / width) -
          ((old_x - x) * w->width / width);
    e.y = ((d->y - y) * w->height / height) -
          ((old_y - y) * w->height / height);
    if (w->width && w->height)
    {
        const process_pointer_t pointer = {
            .header = PROCESS_REQUEST(process_pointer_t),
            .relative = e,
            .x = clamp((d->x - x) * w->width / width,
                       0,
                       w->width - 1),
            .y = clamp((d->y - y) * w->height / height,
                       0,
                       w->height - 1),
        };
        kernos_call(USER_PROCESS_V1,
                    PROCESS_FORWARD_POINTER,
                    &pointer,
                    sizeof(pointer));
    }
}

static void pointer (
    desktop_t *d, user_event_t e
)
{
    int old_x = d->x, old_y = d->y;
    damage(d,
           (rect_t){d->x,
                    d->y,
                    pointer_px(d, 9),
                    pointer_px(d, 15)});
    d->pointer = 1;
    d->x =
        clamp((int64_t)d->x + e.x, 0, d->canvas.width - 1);
    d->y =
        clamp((int64_t)d->y + e.y, 0, d->canvas.height - 1);
    damage(d,
           (rect_t){d->x,
                    d->y,
                    pointer_px(d, 9),
                    pointer_px(d, 15)});
    int pressed = (e.buttons & 1) && !(d->buttons & 1);
    d->buttons = e.buttons;
    if (d->drag && d->drag < 3)
    {
        window_t *w = find_window(d, d->drag_view);
        if (w && (e.buttons & 1))
        {
            rect_t f = d->original;
            int x = d->x - d->anchor_x,
                y = d->y - d->anchor_y;
            if (d->drag == 1)
            {
                f.x += x;
                f.y += y;
            }
            else
            {
                f.w += x;
                f.h += y;
            }
            resize(d, w, f);
        }
        else
        {
            if (w && (e.flags & INPUT_POINTER_CANCEL))
            {
                resize(d, w, d->original);
            }
            d->drag = 0;
        }
        return;
    }
    if (d->capture)
    {
        const window_t *w = find_window(d, d->capture);
        if (w)
        {
            content_event(d, w, e, old_x, old_y);
        }
        if (!e.buttons || !w)
        {
            d->capture = 0;
        }
        return;
    }
    if (d->y < ui_px(d, d->appearance.panel) && pressed)
    {
        int which = d->x < ui_px(d, 92)    ? 1
                    : d->x < ui_px(d, 178) ? 2
                                           : 0;
        menu(d, d->menu == which ? 0 : which);
        return;
    }
    if (d->menu)
    {
        if (pressed)
        {
            int total =
                d->menu == 1 ? d->app_count + 1 : d->used;
            int x = d->menu == 1 ? 0 : ui_px(d, 92);
            int i = d->first +
                    (d->y - ui_px(d, d->appearance.panel)) /
                        ui_px(d, 24);
            if (d->x >= x && d->x < x + ui_px(d, 248) &&
                i < total)
            {
                d->selected = i;
                menu_enter(d);
            }
            else
            {
                menu(d, 0);
            }
        }
        return;
    }
    for (unsigned i = d->used; i; i--)
    {
        window_t *w = &d->windows[i - 1];
        rect_t f = w->frame;
        rect_t hit =
            intersection(f, (rect_t){d->x, d->y, 1, 1});
        if (w->hidden || !hit.w || !hit.h)
        {
            continue;
        }
        if (pressed)
        {
            uint64_t id = w->view;
            set_focus(d, w);
            w = find_window(d, id);
            if (d->y < f.y + ui_px(d, d->appearance.title))
            {
                if (d->x >= f.x + f.w - ui_px(d, 20))
                {
                    route(PROCESS_TERMINATE, w->pid);
                }
                else if (d->x >= f.x + f.w - ui_px(d, 44))
                {
                    minimise(d, w);
                }
                else
                {
                    start_drag(d, w, 1);
                }
                return;
            }
            if (d->x >= f.x + f.w - ui_px(d, 8) &&
                d->y >= f.y + f.h - ui_px(d, 8))
            {
                start_drag(d, w, 2);
                return;
            }
        }
        if (w->view == d->focus &&
            d->y >= f.y + ui_px(d, d->appearance.title))
        {
            if (e.buttons)
            {
                d->capture = w->view;
            }
            content_event(d, w, e, old_x, old_y);
        }
        return;
    }
}

static void input (
    desktop_t *d, user_event_t e
)
{
    if (e.type == INPUT_RESET)
    {
        memset(d->consumed, 0, sizeof(d->consumed));
        window_t *dragged =
            d->drag ? find_window(d, d->drag_view) : 0;
        if (dragged)
        {
            resize(d, dragged, d->original);
        }
        d->buttons = d->drag = 0;
        d->capture = 0;
    }
    else if (e.type == INPUT_POINTER)
    {
        pointer(d, e);
    }
    else if (e.type == INPUT_KEY &&
             e.code < sizeof(d->consumed))
    {
        if (!(e.flags & INPUT_PRESS))
        {
            if (d->consumed[e.code])
            {
                d->consumed[e.code] = 0;
                return;
            }
        }
        else if (d->consumed[e.code] || key(d, e))
        {
            d->consumed[e.code] = 1;
            return;
        }
        if (!d->menu)
        {
            forward(e);
        }
    }
}

static void print (
    const char *str
)
{
    kernos_call(KERNOS_WRITE, 1, str, strlen(str));
}

static void number (
    uint64_t value
)
{
    char bytes[21];
    unsigned i = sizeof(bytes) - 1;
    bytes[i] = 0;
    do
    {
        bytes[--i] = '0' + value % 10;
        value /= 10;
    } while (value);
    print(bytes + i);
}

static int desktop_scale (
    const char *value
)
{
    static const char *const names[] = {
        "100", "125", "150", "175", "200"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names);
         i++)
    {
        if (strcmp(value, names[i]))
        {
            return 100 + 25 * i;
        }
    }
    return 0;
}

static int desktop_font (
    const char *value
)
{
    if (strcmp(value, "kernos16x32"))
    {
        return 1;
    }
    return strcmp(value, "kernos8x16") ? 0 : -1;
}

static void apply_display (
    desktop_t *d, int override_scale, int override_font
)
{
    preferences_t display, appearance;
    preferences_load(PREF_DISPLAY, &display);
    preferences_load(PREF_APPEARANCE, &appearance);
    unsigned scale = override_scale
                         ? (unsigned)override_scale
                         : display.scale;
    unsigned font = override_font >= 0
                        ? (unsigned)override_font
                        : display.font;
    if (d->scale == scale && d->large_font == font &&
        appearance.panel == d->appearance.panel &&
        appearance.title == d->appearance.title &&
        appearance.pointer == d->appearance.pointer &&
        appearance.theme == d->appearance.theme)
    {
        return;
    }
    unsigned old_factor =
        d->scale * (d->large_font ? 2 : 1);
    unsigned factor = scale * (font ? 2 : 1);
    if ((uint64_t)d->canvas.width * 100 < factor * 360U ||
        (uint64_t)d->canvas.height * 100 < factor * 220U)
    {
        return;
    }
    d->scale = scale;
    d->large_font = font;
    d->appearance = appearance;
    d->capture = d->drag = 0;
    d->first = 0;
    for (unsigned i = 0; i < d->used; i++)
    {
        window_t *window = &d->windows[i];
        rect_t frame = window->frame;
        frame.x = (int64_t)frame.x * factor / old_factor;
        frame.y = (int64_t)frame.y * factor / old_factor;
        frame.w = (int64_t)frame.w * factor / old_factor;
        frame.h = (int64_t)frame.h * factor / old_factor;
        resize(d, window, frame);
    }
    redraw(d);
}

int main (
    int argc, char **argv
)
{
    desktop_t *d = &desktop;
    int override_scale = 0, override_font = -1;
    preferences_t display;
    preferences_load(PREF_DISPLAY, &display);
    preferences_load(PREF_APPEARANCE, &d->appearance);
    d->scale = display.scale;
    d->large_font = display.font;
    const char *config = 0;
    int wallpaper = 1;
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--no-wallpaper"))
        {
            wallpaper = 0;
        }
        else if (strcmp(argv[i], "--config") &&
                 i + 1 < argc)
        {
            config = argv[++i];
        }
        else if (strcmp(argv[i], "--scale") ||
                 strcmp(argv[i], "--font"))
        {
            int scale_option = strcmp(argv[i], "--scale");
            if (++i == argc)
            {
                print(
                    "Scallop needs a display option value\n"
                );
                return 1;
            }
            int value = scale_option
                            ? desktop_scale(argv[i])
                            : desktop_font(argv[i]);
            if (scale_option ? !value : value < 0)
            {
                print("Invalid Scallop display option\n");
                return 1;
            }
            if (scale_option)
            {
                d->scale = override_scale = value;
            }
            else
            {
                d->large_font = value;
                override_font = value;
            }
        }
        else
        {
            d->terminal = argv[i];
        }
    }
    gfx_display_t mode;
    if (gfx_display_info(&mode) || mode.width < 360 ||
        mode.height < 220 ||
        gfx_session(GFX_SESSION_BEGIN) <= 0 ||
        route(PROCESS_ROUTE_INPUT, 0) ||
        gfx_create(&d->canvas, mode.width, mode.height))
    {
        print("Scallop could not initialise the desktop\n");
        return 1;
    }
    if (mode.width < (unsigned)ui_px(d, 360) ||
        mode.height < (unsigned)ui_px(d, 220))
    {
        d->scale = 100;
        d->large_font = 0;
        d->message =
            "Display too small for requested scale or font";
    }
    d->x = mode.width / 2;
    d->y = mode.height / 2;
    redraw(d);
    if (paint(d) || gfx_acquire(&d->canvas))
    {
        print("Scallop could not acquire the display\n");
        return 2;
    }
    if (wallpaper)
    {
        const char *arguments[] = {config};
        int64_t worker =
            proc_spawn_args("RAM:/system/bin/wallpaper.elf",
                            arguments,
                            config ? 1 : 0);
        if (worker > 0)
        {
            d->wallpaper_pid = worker;
        }
    }
    const user_request_header_t clock =
        PROCESS_REQUEST(user_request_header_t);
    uint64_t next_display_update = 0;
    while (!d->quitting)
    {
        uint64_t now = kernos_call(USER_PROCESS_V1,
                                   PROCESS_TIME,
                                   &clock,
                                   sizeof(clock));
        if (now >= next_display_update)
        {
            next_display_update = now + 500;
            apply_display(d, override_scale, override_font);
        }
        user_event_t event;
        for (unsigned i = 0; i < 64 && !proc_event(&event);
             i++)
        {
            input(d, event);
        }
        collect(d);
        open_document(d);
        surface_changes(d);
        if (d->dirty.w)
        {
            uint64_t start = stamp();
            int status = paint(d);
            d->cycles += stamp() - start;
            if (status && status != K_NOENT)
            {
                print(
                    "Scallop could not present a frame\n"
                );
                return 3;
            }
        }
        proc_idle();
    }
    gfx_session(GFX_SESSION_END);
    print("Scallop frames ");
    number(d->frames);
    print(", pixels ");
    number(d->pixels);
    print(", composition TSC cycles ");
    number(d->cycles);
    print("\n");
    return 0;
}
