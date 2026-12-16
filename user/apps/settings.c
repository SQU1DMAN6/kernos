#include "../../kernel/include/inspect_api.h"
#include "../../kernel/include/keyboard_map.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../lib/admin.h"
#include "../lib/config.h"
#include "../lib/panel.h"
#include "../lib/preferences.h"
#include "../lib/process.h"

enum
{
    DISPLAY,
    WALLPAPER,
    SYSTEM,
    TERMINAL,
    APPLICATIONS,
    APPEARANCE,
    PAGE_COUNT
};

static const char *const pages[] = {"Display",
                                    "Wallpaper",
                                    "System",
                                    "Terminal",
                                    "Applications",
                                    "Appearance"};
static const unsigned fields[] = {2, 4, 2, 3, 1, 4};
static const unsigned headings[] = {
    8, 96, 200, 280, 376, 504};
static const char *const modes[] = {
    "fill", "fit", "stretch", "tile"};
static const char *const origins[] = {"centre", "top-left"};
static const char *const backgrounds[] = {
    "183745", "102030", "3A2922", "000000"};
static const char *const font_labels[] = {"Kernos8x16",
                                          "Kernos16x32"};
static const unsigned scrollbacks[] = {32, 64, 128, 256};
static const uint32_t ink = 0xFFE9F1EF;

static gfx_surface_t surface;
static preferences_t display, appearance, terminal;
static unsigned page, selected, mode, origin, background;
static char image[FS_MAX_PATH] = "default",
            association[80] = "txt=qpad";
static char entry[FS_MAX_PATH],
    wallpaper_colour[7] = "183745";
static unsigned editing, length, pointer_buttons,
    confirm_power;
static uint64_t power_request;
static const char *message;

static void label (
    unsigned x, unsigned y, const char *value
)
{
    panel_text(&surface, x, y, value, ink);
}

static void row (
    unsigned index,
    const char *title,
    const char *value,
    unsigned number
)
{
    unsigned y = 44 + 28 * index;
    if (index == selected)
    {
        gfx_fill(&surface,
                 (gfx_rect_t){0, y - 4, surface.width, 24},
                 0xFF006E77);
    }
    label(8, y, title);
    if (value)
    {
        label(242, y, value);
    }
    else
    {
        panel_value(&surface, 242, y, number, ink);
    }
}

static void system_page (
    void
)
{
    row(0, "P Shut down", "Administrator approval", 0);
    row(1, "R Restart", "Administrator approval", 0);
    fs_info_t info = {0};
    int status = kernos_call(
        USER_FILE_STAT, (uintptr_t)"X:/", &info, 0
    );
    label(8,
          116,
          status < 0      ? "Persistent root unavailable"
          : info.readonly ? "X:/ mounted read-only"
                          : "X:/ mounted read/write");
    inspect_summary_t summary = {
        .header = INSPECT_REQUEST(inspect_summary_t)};
    if (kernos_call(USER_INSPECT_V1,
                    INSPECT_SUMMARY,
                    &summary,
                    sizeof(summary)) > 0)
    {
        label(8, 138, "Managed physical MiB");
        panel_value(&surface,
                    242,
                    138,
                    summary.total_pages / 256,
                    ink);
        label(8, 156, "Free physical MiB");
        panel_value(&surface,
                    242,
                    156,
                    summary.free_pages / 256,
                    ink);
    }
}

static int draw (
    void
)
{
    gfx_fill(&surface,
             (gfx_rect_t){
                 0, 0, surface.width, surface.height},
             0xFF141B25);
    gfx_fill(&surface,
             (gfx_rect_t){0, 0, surface.width, 25},
             0xFF25394B);
    for (unsigned i = 0; i < PAGE_COUNT; i++)
    {
        if (i == page)
        {
            gfx_fill(&surface,
                     (gfx_rect_t){headings[i] - 4,
                                  0,
                                  (strlen(pages[i]) + 3) *
                                      8,
                                  25},
                     0xFF006E77);
        }
        char number[] = {'1' + i, 0};
        label(headings[i], 4, number);
        label(headings[i] + 16, 4, pages[i]);
    }
    switch (page)
    {
    case DISPLAY:
        row(0, "Desktop scale", 0, display.scale);
        row(1, "Bitmap font", font_labels[display.font], 0);
        break;
    case WALLPAPER:
        row(0, "Wallpaper mode", modes[mode], 0);
        row(1, "Image file", image, 0);
        row(2, "Image position", origins[origin], 0);
        row(3, "Background RGB", wallpaper_colour, 0);
        break;
    case SYSTEM:
        system_page();
        break;
    case TERMINAL:
        row(0,
            "Terminal font",
            font_labels[terminal.font],
            0);
        row(1, "Scrollback lines", 0, terminal.scrollback);
        row(2,
            "Terminal theme",
            preference_themes[terminal.theme],
            0);
        break;
    case APPLICATIONS:
        row(0, "File association", association, 0);
        label(8,
              80,
              "Enter a suffix and desktop entry ID, e.g. "
              "txt=qpad");
        break;
    case APPEARANCE:
        row(0,
            "Desktop theme",
            preference_themes[appearance.theme],
            0);
        row(1, "Panel height", 0, appearance.panel);
        row(2, "Title bar height", 0, appearance.title);
        row(3, "Pointer scale", 0, appearance.pointer);
        break;
    }
    if (page != SYSTEM)
    {
        label(8,
              180,
              "Arrows Change   Enter Edit   A Apply   S "
              "Save to X:/");
    }
    if (editing)
    {
        label(8,
              202,
              editing == 1 ? "Image:" : "Association:");
        label(120, 202, entry);
    }
    else if (message)
    {
        label(8, 210, message);
    }
    return panel_present(&surface);
}

static void image_setting (
    const char *path
)
{
    char text[1024];
    if (config_read(path, text, sizeof(text)) < 0)
    {
        return;
    }
    for (char *line = text; *line;)
    {
        char *end = line;
        while (*end && *end != '\n')
        {
            end++;
        }
        char *next = *end ? end + 1 : end;
        if (end > line && end[-1] == '\r')
        {
            end--;
        }
        *end = 0;
        if (strncmp(line, "image=", 6) &&
            strlen(line + 6) < FS_MAX_PATH)
        {
            strcpy(image, line + 6);
        }
        else if (strncmp(line, "mode=", 5))
        {
            for (unsigned i = 0; i < 4; i++)
            {
                if (strcmp(line + 5, modes[i]))
                {
                    mode = i;
                }
            }
        }
        else if (strncmp(line, "position=", 9))
        {
            origin = strcmp(line + 9, "top-left");
        }
        else if (strncmp(line, "background=", 11) &&
                 strlen(line + 11) == 6)
        {
            strcpy(wallpaper_colour, line + 11);
        }
        line = next;
    }
}

static int save_wallpaper (
    int permanent
)
{
    if (!strcmp(image, "default"))
    {
        const char *args[] = {"--validate", image};
        int64_t pid = proc_spawn_args(
            "RAM:/system/bin/wallpaper.elf", args, 2
        );
        if (pid < 0)
        {
            return pid;
        }
        user_exit_t result;
        int status;
        while ((status = proc_wait(pid, &result)) ==
               K_AGAIN)
        {
            proc_idle();
        }
        if (status < 0 || result.faulted || result.status)
        {
            return status < 0 ? status : K_CORRUPT;
        }
    }
    const char *const values[] = {"image=",
                                  image,
                                  "\nmode=",
                                  modes[mode],
                                  "\nposition=",
                                  origins[origin],
                                  "\nbackground=",
                                  wallpaper_colour,
                                  "\n"};
    char text[FS_MAX_PATH + 80] = {0};
    for (unsigned i = 0;
         i < sizeof(values) / sizeof(*values);
         i++)
    {
        strcpy(text + strlen(text), values[i]);
    }
    if (permanent)
    {
        char previous[sizeof(text)];
        const char *recovery = WALLPAPER_CONFIG ".recovery";
        int bytes = config_read(WALLPAPER_CONFIG,
                                previous,
                                sizeof(previous));
        int status = 0;
        if (bytes >= 0 || config_read(recovery,
                                      previous,
                                      sizeof(previous)) < 0)
        {
            status = configuration_save(
                recovery, bytes >= 0 ? previous : text
            );
        }
        if (!status)
        {
            status =
                configuration_save(WALLPAPER_CONFIG, text);
        }
        if (status < 0)
        {
            return status;
        }
    }
    return configuration_save(WALLPAPER_OVERRIDE, text);
}

static int valid_association (
    char *text
)
{
    unsigned before = 0, after = 0;
    for (char *p = text; *p; p++)
    {
        if (*p >= 'A' && *p <= 'Z')
        {
            *p += 'a' - 'A';
        }
        if (*p == '=' && before && !after)
        {
            after = 1;
        }
        else if ((*p >= 'a' && *p <= 'z') ||
                 (*p >= '0' && *p <= '9') || *p == '-' ||
                 *p == '_' || (*p == '.' && after))
        {
            if (after)
            {
                after++;
            }
            else
            {
                before++;
            }
        }
        else
        {
            return 0;
        }
    }
    return after > 1;
}

static int save_association (
    int permanent
)
{
    char text[4096], updated[4096];
    const char *path = permanent ? ASSOCIATION_CONFIG
                                 : ASSOCIATION_OVERRIDE;
    int status = config_read(path, text, sizeof(text));
    if (status < 0 && status != K_NOENT)
    {
        return status;
    }
    if (status == K_NOENT)
    {
        text[0] = 0;
    }
    unsigned prefix = 1;
    while (association[prefix - 1] != '=')
    {
        prefix++;
    }
    size_t used = strlen(association);
    memcpy(updated, association, used);
    updated[used++] = '\n';
    for (const char *line = text; *line;)
    {
        const char *end = line;
        while (*end && *end != '\n')
        {
            end++;
        }
        if (*end)
        {
            end++;
        }
        size_t bytes = end - line;
        if (bytes < prefix ||
            !strncmp(line, association, prefix))
        {
            if (bytes >= sizeof(updated) - used)
            {
                return K_NOSPACE;
            }
            memcpy(updated + used, line, bytes);
            used += bytes;
        }
        line = end;
    }
    updated[used] = 0;
    if (permanent)
    {
        status =
            configuration_save(ASSOCIATION_CONFIG
                               ".recovery",
                               text[0] ? text : updated);
        if (!status)
        {
            status = configuration_save(path, updated);
        }
        if (status < 0)
        {
            return status;
        }
        // The saved rule must also supersede a temporary
        // rule.
        return save_association(0);
    }
    return configuration_save(path, updated);
}

static int step (
    unsigned value, int by, unsigned min, unsigned max
)
{
    int next = (int)value + by;
    return next<(int)min ? max : next>(int) max ? min
                                                : next;
}

static void change (
    int direction
)
{
    switch (page)
    {
    case DISPLAY:
        if (!selected)
        {
            display.scale = step(
                display.scale, 25 * direction, 100, 200
            );
        }
        else
        {
            display.font ^= 1;
        }
        break;
    case WALLPAPER:
        if (selected == 0)
        {
            mode = step(mode, direction, 0, 3);
        }
        else if (selected == 1)
        {
            strcpy(image, "default");
        }
        else if (selected == 2)
        {
            origin ^= 1;
        }
        else
        {
            background = step(background, direction, 0, 3);
            strcpy(wallpaper_colour,
                   backgrounds[background]);
        }
        break;
    case TERMINAL:
        if (!selected)
        {
            terminal.font ^= 1;
        }
        else if (selected == 1)
        {
            unsigned index = 0;
            while (index < 3 &&
                   scrollbacks[index] < terminal.scrollback)
            {
                index++;
            }
            terminal.scrollback =
                scrollbacks[step(index, direction, 0, 3)];
        }
        else
        {
            terminal.theme =
                step(terminal.theme, direction, 0, 2);
        }
        break;
    case APPEARANCE:
        if (!selected)
        {
            appearance.theme =
                step(appearance.theme, direction, 0, 2);
        }
        else if (selected == 1)
        {
            appearance.panel = step(
                appearance.panel, direction * 6, 24, 48
            );
        }
        else if (selected == 2)
        {
            appearance.title = step(
                appearance.title, direction * 4, 24, 40
            );
        }
        else
        {
            appearance.pointer = step(
                appearance.pointer, direction * 25, 100, 200
            );
        }
        break;
    }
}

static void save (
    int permanent
)
{
    int status;
    switch (page)
    {
    case DISPLAY:
        status = preferences_save(PREF_DISPLAY,
                                  &display,
                                  permanent);
        break;
    case TERMINAL:
        status = preferences_save(PREF_TERMINAL,
                                  &terminal,
                                  permanent);
        break;
    case APPEARANCE:
        status = preferences_save(PREF_APPEARANCE,
                                  &appearance,
                                  permanent);
        break;
    case WALLPAPER:
        status = save_wallpaper(permanent);
        break;
    case APPLICATIONS:
        status = save_association(permanent);
        break;
    default:
        return;
    }
    message = status < 0  ? sys_error(status)
              : permanent ? "Settings saved"
                          : "Settings applied";
}

static char event_char (
    const user_event_t *event
)
{
    if (event->code >= 128 ||
        (event->modifiers & (INPUT_CTRL | INPUT_ALT)))
    {
        return 0;
    }
    return event->modifiers & INPUT_SHIFT
               ? keyboard_shift_map[event->code]
               : keyboard_map[event->code];
}

static void edit_key (
    const user_event_t *event
)
{
    if (event->code == 1)
    {
        editing = 0;
    }
    else if (event->code == 0x1C)
    {
        if (editing == 1)
        {
            if (!strcmp(entry, "default") &&
                !strncmp(entry, "RAM:/", 5) &&
                !strncmp(entry, "X:/", 3) &&
                !(entry[0] >= '0' && entry[0] <= '9'))
            {
                message = "Enter a volume-qualified image "
                          "path or default";
            }
            else
            {
                strcpy(image, entry);
            }
        }
        else if (valid_association(entry))
        {
            strcpy(association, entry);
        }
        else
        {
            message = "Expected suffix=desktop-entry-id";
        }
        editing = 0;
    }
    else if (event->code == 0x0E && length)
    {
        entry[--length] = 0;
    }
    else if (length + 1 < (editing == 1
                               ? sizeof(entry)
                               : sizeof(association)))
    {
        char ch = event_char(event);
        if (ch >= 32 && ch < 127)
        {
            entry[length++] = ch;
            entry[length] = 0;
        }
    }
}

static void ask_power (
    unsigned action
)
{
    confirm_power = action;
    message =
        action == ADMIN_POWEROFF
            ? "Shut down? Enter to confirm, Esc to cancel"
            : "Restart? Enter to confirm, Esc to cancel";
}

static int key (
    const user_event_t *event
)
{
    unsigned code = event->code;
    if (editing)
    {
        edit_key(event);
        return 1;
    }
    if (power_request)
    {
        if (code == 1)
        {
            admin_result(power_request, 1);
            power_request = 0;
            message = "Request cancelled";
        }
        return 1;
    }
    if (confirm_power)
    {
        if (code == 0x1C)
        {
            int64_t id = admin_request(confirm_power, 0);
            power_request = id > 0 ? id : 0;
            message = id > 0 ? "Press Ctrl+Alt+F12 for the "
                               "administrator console"
                             : admin_message(id);
            confirm_power = 0;
        }
        else if (code == 1)
        {
            confirm_power = 0;
            message = "Request cancelled";
        }
        return 1;
    }
    message = 0;
    if (code == 1)
    {
        return 0;
    }
    if (code >= 2 && code < 2 + PAGE_COUNT)
    {
        page = code - 2;
        selected = 0;
    }
    else if (code == 0x148 || code == 0x150)
    {
        selected = step(selected,
                        code == 0x148 ? -1 : 1,
                        0,
                        fields[page] - 1);
    }
    else if (code == 0x14B || code == 0x14D)
    {
        change(code == 0x14B ? -1 : 1);
    }
    else if (page == SYSTEM &&
             (code == 0x19 || code == 0x13 || code == 0x1C))
    {
        ask_power(code == 0x19 ||
                          (code == 0x1C && !selected)
                      ? ADMIN_POWEROFF
                      : ADMIN_REBOOT);
    }
    else if (code == 0x1C &&
             ((page == WALLPAPER && selected == 1) ||
              page == APPLICATIONS))
    {
        editing = page == WALLPAPER ? 1 : 2;
        length = 0;
        entry[0] = 0;
    }
    else if (page != SYSTEM &&
             (code == 0x1E || code == 0x1F))
    {
        save(code == 0x1F);
    }
    return 1;
}

static int pointer (
    const user_event_t *event
)
{
    int press =
        (event->buttons & 1) && !(pointer_buttons & 1);
    pointer_buttons = event->buttons;
    if (!press || editing || confirm_power || power_request)
    {
        return 0;
    }
    if (event->y < 26)
    {
        for (unsigned i = PAGE_COUNT; i; i--)
        {
            if (event->x >= (int)headings[i - 1] - 4)
            {
                page = i - 1;
                selected = 0;
                break;
            }
        }
    }
    else if (event->y >= 40 &&
             event->y < (int)(40 + 28 * fields[page]))
    {
        selected = (event->y - 40) / 28;
        if (page != SYSTEM && event->x >= 240)
        {
            change(1);
        }
    }
    return 1;
}

int main (
    void
)
{
    if (!panel_open(&surface, 640, 240))
    {
        return 1;
    }
    preferences_load(PREF_DISPLAY, &display);
    preferences_load(PREF_TERMINAL, &terminal);
    preferences_load(PREF_APPEARANCE, &appearance);
    image_setting(WALLPAPER_DEFAULT);
    image_setting(WALLPAPER_CONFIG);
    image_setting(WALLPAPER_OVERRIDE);
    const user_request_header_t request =
        PROCESS_REQUEST(user_request_header_t);
    kernos_call(USER_PROCESS_V1,
                PROCESS_ENABLE_ABSOLUTE_POINTER,
                &request,
                sizeof(request));
    int dirty = 1;
    for (;;)
    {
        if (power_request)
        {
            int status = admin_result(power_request, 0);
            if (status != K_AGAIN)
            {
                power_request = 0;
                message = admin_message(status);
                dirty = 1;
            }
        }
        user_event_t event;
        if (!proc_event(&event))
        {
            if (event.type == INPUT_KEY &&
                (event.flags & INPUT_PRESS))
            {
                if (!key(&event))
                {
                    return 0;
                }
                dirty = 1;
            }
            else if (event.type == INPUT_RESET)
            {
                pointer_buttons = 0;
            }
            else if (event.type == INPUT_POINTER_ABSOLUTE)
            {
                dirty |= pointer(&event);
            }
        }
        if (dirty && draw())
        {
            return 2;
        }
        dirty = 0;
        proc_idle();
    }
}
