#include "../../kernel/include/command.h"
#include "../../kernel/include/file_api.h"
#include "../../kernel/include/kernos16x32.h"
#include "../../kernel/include/kernos8x16.h"
#include "../../kernel/include/keyboard_map.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../../kernel/include/word_edit.h"
#include "../lib/config.h"
#include "../lib/graphics.h"
#include "../lib/preferences.h"
#include "../lib/tty.h"

#define TAB_LIMIT 8
#define LINE_LIMIT 256
#define HISTORY_LIMIT 24
#define SCROLL_LIMIT 256
#define COLUMNS_LIMIT 160
#define ROWS_LIMIT 64
#define PATH_LIMIT 4609
#define INPUT_SIZE 256
#define BAR_HEIGHT 24

typedef struct
{
    uint64_t tty, child, revision;
    char cwd[FS_MAX_PATH], path[PATH_LIMIT];
    char text[SCROLL_LIMIT][LINE_LIMIT];
    uint8_t continued[SCROLL_LIMIT];
    char history[HISTORY_LIMIT][INPUT_SIZE];
    char line[INPUT_SIZE], paste[INPUT_SIZE];
    unsigned anchor, paste_count;
    int selecting, following, alternate_active, interrupted;
    uint64_t row;
    unsigned written, history_count, history_pos;
    unsigned length, cursor, view_top;
} tab_t;

static tab_t tabs[TAB_LIMIT];
static unsigned current, columns, rows, large_font;
static unsigned theme, scrollback = SCROLL_LIMIT;
static uint64_t last_preferences;
static unsigned preferred_font;
static unsigned order[TAB_LIMIT], tab_count;
static uint32_t pointer_buttons;
static char expanded[8192],
    alternate[COLUMNS_LIMIT * ROWS_LIMIT];
static char visible[ROWS_LIMIT][COLUMNS_LIMIT + 1];
static gfx_surface_t canvas;
static uint64_t session, geometry_revision;

static void selection (
    const tab_t *tab, unsigned *first, unsigned *count
)
{
    unsigned anchor =
        tab->selecting ? tab->anchor : tab->cursor;
    *first = anchor < tab->cursor ? anchor : tab->cursor;
    *count = anchor > tab->cursor ? anchor - tab->cursor
                                  : tab->cursor - anchor;
}

static int insert (
    tab_t *tab, const char *data, unsigned bytes
)
{
    unsigned at, replaced;
    selection(tab, &at, &replaced);
    if (tab->length - replaced + bytes >= INPUT_SIZE)
    {
        return 0;
    }
    memmove(tab->line + at + bytes,
            tab->line + at + replaced,
            tab->length - at - replaced + 1);
    if (bytes)
    {
        memcpy(tab->line + at, data, bytes);
    }
    tab->length = tab->length - replaced + bytes;
    tab->cursor = at + bytes;
    tab->selecting = 0;
    return 1;
}

static void output_row (
    tab_t *tab, int continuation
)
{
    unsigned slot = ++tab->row % SCROLL_LIMIT;
    tab->continued[slot] = continuation;
    tab->text[slot][0] = 0;
    tab->written = 0;
}

static void write_text (
    tab_t *tab, const char *bytes, size_t size
)
{
    for (size_t i = 0; i < size; i++)
    {
        unsigned char ch = bytes[i];
        if (ch == '\n')
        {
            output_row(tab, 0);
            continue;
        }
        if (ch == '\r')
        {
            tab->written = 0;
            continue;
        }
        if (ch == '\b')
        {
            if (tab->written)
            {
                tab->written--;
            }
            continue;
        }
        if (tab->written == LINE_LIMIT - 1)
        {
            output_row(tab, 1);
        }
        // A carriage return or backspace moves the write
        // cursor so the next byte can overwrite a cell.
        char *line = tab->text[tab->row % SCROLL_LIMIT];
        if (!line[tab->written])
        {
            line[tab->written + 1] = 0;
        }
        line[tab->written++] = ch < 32 ? ' ' : ch;
    }
}

static void print (
    tab_t *tab, const char *text
)
{
    write_text(tab, text, strlen(text));
}

static int qualified (
    const char *path
)
{
    while (*path && *path != ':' && *path != '/')
    {
        path++;
    }
    return *path == ':';
}

static int resolve_at (
    const char *cwd, const char *path, char out[FS_MAX_PATH]
)
{
    char joined[FS_MAX_PATH];
    if (!qualified(path))
    {
        size_t prefix = strlen(cwd);
        if (*path == '/')
        {
            prefix = 0;
            while (cwd[prefix] && cwd[prefix] != '/')
            {
                prefix++;
            }
        }
        int slash = *path != '/' && prefix &&
                    cwd[prefix - 1] != '/';
        if (prefix + slash + strlen(path) >= sizeof(joined))
        {
            return K_PATH;
        }
        memcpy(joined, cwd, prefix);
        if (slash)
        {
            joined[prefix++] = '/';
        }
        strcpy(joined + prefix, path);
        path = joined;
    }
    return kernos_call(USER_PATH, (uintptr_t)path, out, 0);
}

static int resolve (
    const tab_t *tab,
    const char *path,
    char out[FS_MAX_PATH]
)
{
    return resolve_at(tab->cwd, path, out);
}

static int resolve_executable (
    const tab_t *tab,
    const char *path,
    char out[FS_MAX_PATH]
)
{
    int status = resolve(tab, path, out);
    if (status == K_NOTDIR || status == K_PATH)
    {
        return K_NOENT;
    }
    if (status < 0)
    {
        return status;
    }
    fs_info_t info = {0};
    status = kernos_call(
        USER_FILE_STAT, (uintptr_t)out, &info, 0
    );
    return status < 0             ? status
           : info.type == FS_FILE ? 0
                                  : K_NOENT;
}

static int find_program (
    const tab_t *tab,
    const char *directory,
    size_t prefix,
    const char *name,
    char out[FS_MAX_PATH]
)
{
    size_t length = strlen(name);
    if (prefix + length + 2 > FS_MAX_PATH)
    {
        return K_NOENT;
    }
    char candidate[FS_MAX_PATH];
    if (prefix)
    {
        memcpy(candidate, directory, prefix);
        if (candidate[prefix - 1] != '/')
        {
            candidate[prefix++] = '/';
        }
    }
    strcpy(candidate + prefix, name);
    char *suffix = candidate + prefix + length;
    if ((length < 4 || !strcmp(suffix - 4, ".elf")) &&
        prefix + length + sizeof(".elf") <= FS_MAX_PATH)
    {
        strcpy(suffix, ".elf");
        int status =
            resolve_executable(tab, candidate, out);
        if (status != K_NOENT)
        {
            return status;
        }
        *suffix = 0;
    }
    return resolve_executable(tab, candidate, out);
}

static int executable (
    const tab_t *tab,
    const char *name,
    char out[FS_MAX_PATH],
    int explicit_run
)
{
    for (const char *p = name; *p; p++)
    {
        if (*p == ':' || *p == '/')
        {
            return resolve_executable(tab, name, out);
        }
    }
    if (explicit_run)
    {
        int status = find_program(tab, "", 0, name, out);
        if (status != K_NOENT)
        {
            return status;
        }
    }
    const char *directory = tab->path;
    while (*directory && *directory != '\n')
    {
        directory++;
    }
    while (*directory)
    {
        const char *start = ++directory;
        while (*directory && *directory != '\n')
        {
            directory++;
        }
        int status = find_program(
            tab, start, directory - start, name, out
        );
        if (status != K_NOENT)
        {
            return status;
        }
    }
    return K_NOENT;
}

static int load_path (
    tab_t *tab, const char *name
)
{
    char file[FS_MAX_PATH], data[4097],
        replacement[PATH_LIMIT];
    if (resolve(tab, name, file) < 0 ||
        config_read(file, data, sizeof(data)) < 0)
    {
        return K_PATH;
    }
    strcpy(replacement, file);
    size_t used = strlen(file);
    for (char *line = data; *line;)
    {
        char *end = line;
        while (*end && *end != '\n')
        {
            end++;
        }
        char *next = *end ? end + 1 : end;
        while (line < end &&
               (*line == ' ' || *line == '\t'))
        {
            line++;
        }
        while (end > line &&
               (end[-1] == '\r' || end[-1] == ' ' ||
                end[-1] == '\t'))
        {
            end--;
        }
        *end = 0;
        if (*line)
        {
            char path[FS_MAX_PATH];
            if ((*line != '/' && !qualified(line)) ||
                resolve_at(file, line, path) < 0 ||
                used + strlen(path) + 2 >
                    sizeof(replacement))
            {
                return K_PATH;
            }
            replacement[used++] = '\n';
            strcpy(replacement + used, path);
            used += strlen(path);
        }
        line = next;
    }
    strcpy(tab->path, replacement);
    return 0;
}

static void console_write (
    void *context, const char *text
)
{
    print(context, text);
}

static void console_clear (
    void *context
)
{
    tab_t *tab = context;
    tab->row = tab->written = tab->view_top = 0;
    tab->following = 1;
    tab->continued[0] = 0;
    tab->text[0][0] = 0;
}

static int console_pwd (
    void *context, char path[FS_MAX_PATH]
)
{
    tab_t *tab = context;
    strcpy(path, tab->cwd);
    return 0;
}

static int console_cd (
    void *context, const char *path
)
{
    tab_t *tab = context;
    char canonical[FS_MAX_PATH];
    int status = resolve(tab, path, canonical);
    if (status < 0)
    {
        return status;
    }
    fs_info_t info = {0};
    status = kernos_call(
        USER_FILE_STAT, (uintptr_t)canonical, &info, 0
    );
    if (status < 0 || info.type != FS_DIRECTORY)
    {
        return status < 0 ? status : K_NOTDIR;
    }
    strcpy(tab->cwd, canonical);
    return 0;
}

static int console_cat (
    void *context, const char *path
)
{
    tab_t *tab = context;
    char canonical[FS_MAX_PATH];
    int status = resolve(tab, path, canonical);
    if (status < 0)
    {
        return status;
    }
    int64_t fd = kernos_call(
        USER_FILE_OPEN, (uintptr_t)canonical, 0, 0
    );
    if (fd < 0)
    {
        return fd;
    }
    char bytes[1024];
    int64_t size;
    int ended = 1;
    while ((size = kernos_call(
                USER_FILE_READ, fd, bytes, sizeof(bytes)
            )) > 0)
    {
        for (int64_t i = 0; i < size; i++)
        {
            uint8_t byte = bytes[i];
            if (byte < 32 && byte != '\n' && byte != '\r' &&
                byte != '\t')
            {
                print(tab,
                      "Binary contents can be viewed in "
                      "QPad.\n");
                kernos_call(USER_FILE_CLOSE, fd, 0, 0);
                return 0;
            }
        }
        write_text(tab, bytes, size);
        ended = bytes[size - 1] == '\n';
        proc_yield();
    }
    if (!ended)
    {
        print(tab, "\n");
    }
    kernos_call(USER_FILE_CLOSE, fd, 0, 0);
    return size;
}

static int console_set_path (
    void *context, const char *path
)
{
    return load_path(context, path);
}

static int console_readdir (
    void *context,
    const char *path,
    uint64_t *cookie,
    fs_info_t *info
)
{
    char canonical[FS_MAX_PATH];
    int status = resolve(context, path, canonical);
    if (status < 0)
    {
        return status;
    }
    file_directory_t request = {
        .header = FILE_REQUEST(file_directory_t),
        .path = (uintptr_t)canonical,
        .cookie = *cookie};
    status = kernos_call(USER_FILE_V1,
                         FILE_READ_DIRECTORY,
                         &request,
                         sizeof(request));
    if (status > 0)
    {
        *cookie = request.cookie;
        info->type = request.type;
        strcpy(info->name, request.name);
        proc_yield();
    }
    return status;
}

static int console_stat (
    void *context, const char *path, fs_info_t *info
)
{
    char canonical[FS_MAX_PATH];
    int status = resolve(context, path, canonical);
    return status < 0 ? status
                      : kernos_call(USER_FILE_STAT,
                                    (uintptr_t)canonical,
                                    info,
                                    0);
}

static void run (
    tab_t *tab
)
{
    char *argv[PROCESS_ARGUMENT_LIMIT + 2];
    int argc = command_parse(tab->line,
                             argv,
                             PROCESS_ARGUMENT_LIMIT + 2,
                             expanded,
                             sizeof(expanded),
                             tab->path);
    if (argc <= 0)
    {
        if (argc < 0)
        {
            print(tab, "Invalid command line\n");
        }
        return;
    }
    const command_console_t console = {
        .context = tab,
        .write = console_write,
        .clear = console_clear,
        .pwd = console_pwd,
        .cd = console_cd,
        .cat = console_cat,
        .set_path = console_set_path,
        .readdir = console_readdir,
        .stat = console_stat};
    if (argc == 1 && strcmp(argv[0], "cwd"))
    {
        argv[0] = "pwd";
    }
    int builtin;
    if (command_builtin(&console, argc, argv, &builtin))
    {
        if (builtin < 0)
        {
            print(tab, sys_error(builtin));
            print(tab, "\n");
        }
        return;
    }
    const char *cmd = argv[0];
    if (strcmp(cmd, "help"))
    {
        print(tab,
              "help  echo  clear  pwd  cd  ls  stat  cat  "
              "setpath  run  exit\n");
    }
    else
    {
        unsigned first = strcmp(cmd, "run") ? 1 : 0;
        char path[FS_MAX_PATH];
        if ((unsigned)argc <= first)
        {
            print(tab, "Usage: run PROGRAM [ARG ...]\n");
            return;
        }
        int status =
            executable(tab, argv[first], path, first != 0);
        if (status < 0)
        {
            print(tab, sys_error(status));
            print(tab, "\n");
            return;
        }
        int64_t pid = tty_spawn(tab->tty,
                                path,
                                tab->cwd,
                                argv + first + 1,
                                argc - first - 1);
        if (pid < 0)
        {
            print(tab, sys_error(pid));
            print(tab, "\n");
            return;
        }
        tab->child = pid;
    }
}

static unsigned font_width (
    void
)
{
    return large_font ? 16 : 8;
}

static void glyph (
    int x, int y, uint8_t ch, uint32_t colour
)
{
    const uint8_t *bitmap = large_font
                                ? kernos_font16x32[ch]
                                : kernos_font8x16[ch];
    unsigned width = font_width();
    for (unsigned row = 0; row < width * 2; row++)
    {
        for (unsigned column = 0; column < width; column++)
        {
            if (bitmap[row * (width / 8) + column / 8] &
                (0x80 >> (column % 8)))
            {
                gfx_pixel(
                    &canvas, x + column, y + row, colour
                );
            }
        }
    }
}

static void text (
    unsigned x, unsigned y, const char *line, unsigned max
)
{
    unsigned width = font_width();
    for (unsigned i = 0; i < max && line[i]; i++)
    {
        glyph(x + i * width,
              y,
              line[i],
              terminal_colours[theme].text);
    }
}

typedef struct
{
    unsigned row, column, first, shown;
} transcript_t;

static void flow (
    transcript_t *state, const char *text, size_t size
)
{
    while (size)
    {
        if (state->column == columns)
        {
            state->row++;
            state->column = 0;
        }
        unsigned room = columns - state->column;
        unsigned count = size < room ? size : room;
        if (state->row >= state->first &&
            state->row - state->first < state->shown)
        {
            memcpy(visible[state->row - state->first] +
                       state->column,
                   text,
                   count);
        }
        state->column += count;
        text += count;
        size -= count;
    }
}

static unsigned cell_index (
    const transcript_t *state
)
{
    return state->row * columns + state->column;
}

static void transcript (
    const tab_t *tab,
    transcript_t *state,
    unsigned *caret,
    unsigned *input
)
{
    uint64_t first = tab->row >= scrollback
                         ? tab->row - scrollback + 1
                         : 0;
    for (uint64_t row = first; row <= tab->row; row++)
    {
        unsigned slot = row % SCROLL_LIMIT;
        if (row != first && !tab->continued[slot])
        {
            state->row++;
            state->column = 0;
        }
        const char *line = tab->text[slot];
        flow(state, line, strlen(line));
    }
    if (!tab->child)
    {
        flow(state, tab->cwd, strlen(tab->cwd));
        flow(state, " => ", 4);
        *input = cell_index(state);
        *caret = *input + tab->cursor;
        flow(state, tab->line, tab->length);
    }
}

static unsigned latest_top (
    const tab_t *tab, unsigned *caret, unsigned *input
)
{
    transcript_t state = {0};
    transcript(tab, &state, caret, input);
    // Include the empty editing cell at the end of a full
    // row so the caret can advance onto the next line.
    unsigned last = tab->child
                        ? state.row
                        : cell_index(&state) / columns;
    return last + 1 > rows ? last + 1 - rows : 0;
}

static int scroll (
    tab_t *tab, int64_t amount
)
{
    unsigned caret, input;
    unsigned bottom = latest_top(tab, &caret, &input);
    unsigned current_top =
        tab->following || tab->view_top > bottom
            ? bottom
            : tab->view_top;
    int64_t top =
        amount ? (int64_t)current_top - amount : bottom;
    if (top < 0)
    {
        top = 0;
    }
    if ((uint64_t)top > bottom)
    {
        top = bottom;
    }
    tab->view_top = top;
    tab->following = tab->view_top == bottom;
    return 1;
}

static void paint_transcript (
    tab_t *tab,
    unsigned width,
    unsigned height,
    int caret_visible
)
{
    unsigned caret = 0, input = 0;
    unsigned top = latest_top(tab, &caret, &input);
    if (tab->following)
    {
        if (!tab->child && caret / columns < top)
        {
            top = caret / columns;
        }
    }
    else if (tab->view_top < top)
    {
        top = tab->view_top;
    }
    else
    {
        tab->following = 1;
    }

    memset(visible, 0, sizeof(visible));
    transcript_t state = {.first = top, .shown = rows};
    transcript(tab, &state, &caret, &input);
    if (!tab->child)
    {
        unsigned start, count;
        selection(tab, &start, &count);
        for (unsigned i = 0; i < count; i++)
        {
            unsigned index = input + start + i;
            unsigned row = index / columns;
            if (row >= top && row - top < rows)
            {
                gfx_fill(&canvas,
                         (gfx_rect_t){
                             (index % columns) * width,
                             BAR_HEIGHT +
                                 (row - top) * height,
                             width,
                             height},
                         terminal_colours[theme].accent);
            }
        }
    }
    for (unsigned row = 0; row < rows; row++)
    {
        text(0,
             BAR_HEIGHT + row * height,
             visible[row],
             columns);
    }
    if (!tab->child && tab->following && caret_visible &&
        caret / columns >= top &&
        caret / columns - top < rows)
    {
        unsigned y = BAR_HEIGHT +
                     (caret / columns - top + 1) * height -
                     2;
        gfx_fill(&canvas,
                 (gfx_rect_t){
                     caret % columns * width, y, width, 2},
                 0xFF82DDD1);
    }
}

static int paint (
    int caret_visible
)
{
    tab_t *tab = &tabs[order[current]];
    gfx_fill(&canvas,
             (gfx_rect_t){
                 0, 0, canvas.width, canvas.height},
             terminal_colours[theme].background);
    gfx_fill(&canvas,
             (gfx_rect_t){0, 0, canvas.width, BAR_HEIGHT},
             terminal_colours[theme].panel);
    for (unsigned i = 0; i < tab_count; i++)
    {
        unsigned x = (uint64_t)canvas.width * i / tab_count;
        unsigned w =
            (uint64_t)canvas.width * (i + 1) / tab_count -
            x;
        if (i == current)
        {
            gfx_fill(&canvas,
                     (gfx_rect_t){x, 0, w, BAR_HEIGHT},
                     terminal_colours[theme].accent);
        }
        char title[] = "Terminal 1";
        title[9] += i;
        text(x + 4, 2, title, (w - 4) / font_width());
    }
    tty_snapshot_t snapshot = {
        .header = TTY_REQUEST(tty_snapshot_t),
        .handle = tab->tty,
        .address = (uintptr_t)alternate,
        .capacity = sizeof(alternate),
    };
    int64_t captured = kernos_call(USER_TTY_V1,
                                   TTY_SNAPSHOT,
                                   &snapshot,
                                   sizeof(snapshot));
    unsigned width = font_width(), height = width * 2;
    tab->alternate_active = captured > 0;
    if (tab->alternate_active)
    {
        for (unsigned r = 0; r < snapshot.rows && r < rows;
             r++)
        {
            for (unsigned c = 0;
                 c < snapshot.columns && c < columns;
                 c++)
            {
                glyph(c * width,
                      BAR_HEIGHT + r * height,
                      alternate[r * snapshot.columns + c],
                      terminal_colours[theme].text);
            }
        }
        if (snapshot.cursor_visible)
        {
            gfx_fill(&canvas,
                     (gfx_rect_t){
                         snapshot.cursor_column * width,
                         BAR_HEIGHT +
                             (snapshot.cursor_row + 1) *
                                 height -
                             2,
                         width,
                         2},
                     0xFF82DDD1);
        }
    }
    else
    {
        paint_transcript(tab, width, height, caret_visible);
    }
    if (tab->paste_count)
    {
        unsigned y = canvas.height - height;
        gfx_fill(&canvas,
                 (gfx_rect_t){0, y, canvas.width, height},
                 terminal_colours[theme].panel);
        text(0,
             y,
             "Multiline paste: Enter to confirm, Esc to "
             "cancel",
             columns);
    }
    gfx_damage(&canvas,
               (gfx_rect_t){
                   0, 0, canvas.width, canvas.height});
    return gfx_present(&canvas);
}

static int open_tab (
    void
)
{
    if (tab_count == TAB_LIMIT)
    {
        return 0;
    }
    unsigned slot = 0;
    while (tabs[slot].tty)
    {
        slot++;
    }
    tab_t *tab = &tabs[slot];
    memset(tab, 0, sizeof(*tab));
    int64_t tty = tty_control(TTY_CREATE, 0, columns, rows);
    if (tty < 0)
    {
        return 0;
    }
    tab->tty = tty;
    tab->following = 1;
    strcpy(tab->cwd, "RAM:/");
    file_path_snapshot_t snapshot = {
        .header = FILE_REQUEST(file_path_snapshot_t),
        .address = (uintptr_t)tab->path,
        .capacity = sizeof(tab->path),
    };
    kernos_call(USER_FILE_V1,
                FILE_PATH_SNAPSHOT,
                &snapshot,
                sizeof(snapshot));
    current = tab_count;
    order[tab_count++] = slot;
    print(tab, "Kernos graphical terminal\n");
    return 1;
}

static void close_tab (
    void
)
{
    tab_t *tab = &tabs[order[current]];
    if (tab->child)
    {
        proc_terminate(tab->child);
        user_exit_t result;
        while (proc_wait(tab->child, &result) == K_AGAIN)
        {
            proc_idle();
        }
    }
    tty_control(TTY_CLOSE, tab->tty, 0, 0);
    tab->tty = 0;
    for (unsigned i = current + 1; i < tab_count; i++)
    {
        order[i - 1] = order[i];
    }
    tab_count--;
    if (current && current == tab_count)
    {
        current--;
    }
}

static int configure (
    unsigned pixel_width,
    unsigned pixel_height,
    unsigned font
)
{
    unsigned cell = font ? 16 : 8;
    unsigned next_columns = pixel_width / cell;
    unsigned next_rows =
        pixel_height > BAR_HEIGHT
            ? (pixel_height - BAR_HEIGHT) / (cell * 2)
            : 0;
    if (next_columns < 12 || next_rows < 4)
    {
        return 0;
    }
    if (next_columns > COLUMNS_LIMIT)
    {
        next_columns = COLUMNS_LIMIT;
    }
    if (next_rows > ROWS_LIMIT)
    {
        next_rows = ROWS_LIMIT;
    }
    if (pixel_width != canvas.width ||
        pixel_height != canvas.height)
    {
        gfx_surface_t next;
        if (gfx_create(&next, pixel_width, pixel_height))
        {
            return 0;
        }
        const gfx_replace_request_t request = {
            .header = GFX_REQUEST(gfx_replace_request_t),
            .previous = canvas.handle,
            .replacement = next.handle,
            .session = session,
        };
        int64_t view =
            canvas.handle ? kernos_call(USER_GRAPHICS_V1,
                                        GFX_SURFACE_REPLACE,
                                        &request,
                                        sizeof(request))
                          : gfx_publish(GFX_SURFACE_PUBLISH,
                                        next.handle,
                                        session);
        if (view <= 0)
        {
            gfx_destroy(&next);
            return 0;
        }
        if (canvas.handle)
        {
            gfx_destroy(&canvas);
        }
        canvas = next;
    }
    for (unsigned i = 0; i < tab_count; i++)
    {
        tty_control(TTY_RESIZE,
                    tabs[order[i]].tty,
                    next_columns,
                    next_rows);
    }
    large_font = font;
    columns = next_columns;
    rows = next_rows;
    return 1;
}

static uint16_t key_value (
    const user_event_t *event
)
{
    switch (event->code)
    {
    case 0x147:
        return TERM_KEY_HOME;
    case 0x148:
        return TERM_KEY_UP;
    case 0x149:
        return TERM_KEY_PAGE_UP;
    case 0x14B:
        return TERM_KEY_LEFT;
    case 0x14D:
        return TERM_KEY_RIGHT;
    case 0x14F:
        return TERM_KEY_END;
    case 0x150:
        return TERM_KEY_DOWN;
    case 0x151:
        return TERM_KEY_PAGE_DOWN;
    case 0x153:
        return TERM_KEY_DELETE;
    default:
        if (event->code < 128)
        {
            unsigned char *map =
                event->modifiers & INPUT_SHIFT
                    ? keyboard_shift_map
                    : keyboard_map;
            return map[event->code];
        }
        return 0;
    }
}

static void paste_text (
    tab_t *tab
)
{
    if (tab->child)
    {
        uint16_t keys[INPUT_SIZE];
        for (unsigned i = 0; i < tab->paste_count; i++)
        {
            keys[i] = (uint8_t)tab->paste[i];
        }
        if (tty_buffer(TTY_SEND_KEYS,
                       tab->tty,
                       keys,
                       tab->paste_count) < 0)
        {
            print(tab, "Terminal input queue is full\n");
        }
    }
    else
    {
        for (unsigned i = 0; i < tab->paste_count; i++)
        {
            if (tab->paste[i] == '\n')
            {
                tab->paste[i] = ' ';
            }
        }
        if (!insert(tab, tab->paste, tab->paste_count))
        {
            print(
                tab,
                "Clipboard does not fit in the input line\n"
            );
        }
        else
        {
            tab->following = 1;
        }
    }
    tab->paste_count = 0;
}

static void read_clipboard (
    tab_t *tab
)
{
    char bytes[PROCESS_CLIPBOARD_LIMIT];
    int64_t count = proc_clipboard(PROCESS_CLIPBOARD_READ,
                                   bytes,
                                   sizeof(bytes));
    if (count > INPUT_SIZE)
    {
        print(tab,
              "Clipboard is too large for this terminal\n");
        return;
    }
    int multiline = 0;
    for (int64_t i = 0; i < count; i++)
    {
        unsigned char ch = bytes[i];
        if (ch == '\r')
        {
            if (i + 1 < count && bytes[i + 1] == '\n')
            {
                continue;
            }
            ch = '\n';
        }
        if (ch == '\n')
        {
            multiline = 1;
        }
        else if (ch < 32 || ch >= 127)
        {
            ch = ' ';
        }
        tab->paste[tab->paste_count++] = ch;
    }
    if (tab->paste_count && !multiline)
    {
        paste_text(tab);
    }
}

static int key (
    const user_event_t *event
)
{
    unsigned code = event->code,
             shift = event->modifiers & INPUT_SHIFT,
             control = event->modifiers & INPUT_CTRL;
    if (control && shift && code == 0x14)
    {
        return open_tab();
    }
    if (control && shift && code == 0x11)
    {
        close_tab();
        return 1;
    }
    if (control && code == 0x0F)
    {
        current = (current + (shift ? tab_count - 1 : 1)) %
                  tab_count;
        return 1;
    }
    if (control && (code == 0x0C || code == 0x0D))
    {
        return configure(canvas.width,
                         canvas.height,
                         code == 0x0D);
    }
    tab_t *tab = &tabs[order[current]];
    if (tab->paste_count)
    {
        if (code == 0x1C)
        {
            paste_text(tab);
        }
        else if (code == 1)
        {
            tab->paste_count = 0;
        }
        return 1;
    }
    if (control && shift && code == 0x2E)
    {
        unsigned first, count;
        selection(tab, &first, &count);
        if (count)
        {
            proc_clipboard(PROCESS_CLIPBOARD_WRITE,
                           tab->line + first,
                           count);
        }
        return 1;
    }
    if (control && shift && code == 0x2F)
    {
        read_clipboard(tab);
        return 1;
    }
    if (control && code == 0x2E && tab->child)
    {
        tab->interrupted = !proc_terminate(tab->child);
        return 1;
    }
    uint16_t value = key_value(event);
    if (!value)
    {
        return 0;
    }
    if (!tab->alternate_active &&
        (value == TERM_KEY_PAGE_UP ||
         value == TERM_KEY_PAGE_DOWN))
    {
        return scroll(tab,
                      value == TERM_KEY_PAGE_UP
                          ? (int)rows
                          : -(int)rows);
    }
    if (!tab->alternate_active && (shift || control) &&
        (value == TERM_KEY_UP || value == TERM_KEY_DOWN))
    {
        int step = shift && control ? (int)rows : 1;
        return scroll(tab,
                      value == TERM_KEY_UP ? step : -step);
    }
    if (tab->child)
    {
        tty_buffer(TTY_SEND_KEYS, tab->tty, &value, 1);
        return 0;
    }
    if (value == 27)
    {
        return scroll(tab, 0);
    }
    if (value == '\n')
    {
        if (strcmp(tab->line, "exit"))
        {
            close_tab();
            return 1;
        }
        print(tab, tab->cwd);
        print(tab, " => ");
        print(tab, tab->line);
        print(tab, "\n");
        if (tab->length)
        {
            strcpy(tab->history[tab->history_count++ %
                                HISTORY_LIMIT],
                   tab->line);
        }
        tab->history_pos = tab->history_count;
        run(tab);
        tab->length = tab->cursor = 0;
        tab->selecting = 0;
        tab->line[0] = 0;
    }
    else if (value == TERM_KEY_UP || value == TERM_KEY_DOWN)
    {
        unsigned first =
            tab->history_count > HISTORY_LIMIT
                ? tab->history_count - HISTORY_LIMIT
                : 0;
        if (value == TERM_KEY_UP &&
            tab->history_pos > first)
        {
            tab->history_pos--;
        }
        if (value == TERM_KEY_DOWN &&
            tab->history_pos < tab->history_count)
        {
            tab->history_pos++;
        }
        strcpy(tab->line,
               tab->history_pos == tab->history_count
                   ? ""
                   : tab->history[tab->history_pos %
                                  HISTORY_LIMIT]);
        tab->length = tab->cursor = strlen(tab->line);
        tab->selecting = 0;
    }
    else if (value == TERM_KEY_LEFT ||
             value == TERM_KEY_RIGHT)
    {
        if (shift && !tab->selecting)
        {
            tab->anchor = tab->cursor;
        }
        tab->selecting = !!shift;
        if (value == TERM_KEY_LEFT && tab->cursor)
        {
            tab->cursor = control
                              ? previous_word(tab->line,
                                              0,
                                              tab->cursor)
                              : tab->cursor - 1;
        }
        if (value == TERM_KEY_RIGHT &&
            tab->cursor < tab->length)
        {
            tab->cursor = control ? next_word(tab->line,
                                              tab->cursor,
                                              tab->length)
                                  : tab->cursor + 1;
        }
    }
    else if (value == TERM_KEY_HOME ||
             value == TERM_KEY_END)
    {
        if (shift && !tab->selecting)
        {
            tab->anchor = tab->cursor;
        }
        tab->selecting = !!shift;
        tab->cursor =
            value == TERM_KEY_HOME ? 0 : tab->length;
    }
    else if ((value == '\b' || value == TERM_KEY_DELETE) &&
             tab->selecting && tab->cursor != tab->anchor)
    {
        insert(tab, 0, 0);
    }
    else if ((value == '\b' && tab->cursor) ||
             (value == TERM_KEY_DELETE &&
              tab->cursor < tab->length))
    {
        unsigned end = tab->cursor;
        if (value == '\b')
        {
            tab->cursor = control
                              ? previous_word(tab->line,
                                              0,
                                              tab->cursor)
                              : tab->cursor - 1;
        }
        else
        {
            end = control ? word_delete_end(tab->line,
                                            end,
                                            tab->length)
                          : end + 1;
        }
        tab->anchor = end;
        tab->selecting = 1;
        insert(tab, 0, 0);
    }
    else if (value >= 32 && value < 127 && !control)
    {
        char ch = value;
        insert(tab, &ch, 1);
    }
    tab->following = 1;
    return 1;
}

static int apply_preferences (
    unsigned width, unsigned height
)
{
    preferences_t options;
    preferences_load(PREF_TERMINAL, &options);
    int changed = theme != options.theme ||
                  scrollback != options.scrollback;
    theme = options.theme;
    scrollback = options.scrollback;
    if (!canvas.handle || preferred_font != options.font)
    {
        if (configure(width, height, options.font))
        {
            preferred_font = options.font;
            changed = 1;
        }
    }
    return changed;
}

int main (
    void
)
{
    session = gfx_session(GFX_SESSION_GET);
    gfx_display_t display;
    if ((int64_t)session <= 0 ||
        gfx_display_info(&display) ||
        !apply_preferences(
            display.width < 640 ? display.width : 640,
            display.height < 400 ? display.height : 400
        ) ||
        !canvas.handle || !open_tab())
    {
        return 1;
    }
    int dirty = 1, last_caret = 0;
    const user_request_header_t pointer_request =
        PROCESS_REQUEST(user_request_header_t);
    kernos_call(USER_PROCESS_V1,
                PROCESS_ENABLE_ABSOLUTE_POINTER,
                &pointer_request,
                sizeof(pointer_request));
    while (tab_count)
    {
        uint64_t now = kernos_call(USER_PROCESS_V1,
                                   PROCESS_TIME,
                                   &pointer_request,
                                   sizeof(pointer_request));
        if (now >= last_preferences)
        {
            last_preferences = now + 500;
            dirty |= apply_preferences(canvas.width,
                                       canvas.height);
        }
        process_window_request_t geometry = {
            .header =
                PROCESS_REQUEST(process_window_request_t),
            .revision = geometry_revision,
        };
        if (!kernos_call(USER_PROCESS_V1,
                         PROCESS_WINDOW_GET,
                         &geometry,
                         sizeof(geometry)))
        {
            geometry_revision = geometry.revision;
            if (geometry.content_width >= 400 &&
                geometry.content_height >= 200)
            {
                dirty |= configure(geometry.content_width,
                                   geometry.content_height,
                                   large_font);
            }
        }
        for (unsigned i = 0; i < tab_count; i++)
        {
            tab_t *tab = &tabs[order[i]];
            char bytes[1024];
            int64_t count = tty_buffer(
                TTY_DRAIN, tab->tty, bytes, sizeof(bytes)
            );
            if (count > 0)
            {
                write_text(tab, bytes, count);
                dirty |= i == current;
            }
            if (tab->child)
            {
                user_exit_t result;
                if (count <= 0 &&
                    !proc_wait(tab->child, &result))
                {
                    tab->child = 0;
                    tab->alternate_active = 0;
                    if (tab->text[tab->row % SCROLL_LIMIT]
                                 [0])
                    {
                        print(tab, "\n");
                    }
                    if (result.faulted)
                    {
                        print(tab, "Child faulted\n");
                    }
                    else if (tab->interrupted)
                    {
                        print(tab, "Child interrupted\n");
                    }
                    else if (result.status)
                    {
                        print(
                            tab,
                            "Child exited with an error\n"
                        );
                    }
                    tab->interrupted = 0;
                    dirty |= i == current;
                }
            }
        }
        user_event_t event;
        while (tab_count && !proc_event(&event))
        {
            if (event.type == INPUT_KEY &&
                (event.flags & INPUT_PRESS))
            {
                dirty |= key(&event);
            }
            else if (event.type == INPUT_RESET)
            {
                pointer_buttons = 0;
            }
            else if (event.type == INPUT_POINTER_ABSOLUTE)
            {
                if ((event.buttons & 1) &&
                    !(pointer_buttons & 1) &&
                    event.y < BAR_HEIGHT && event.x >= 0 &&
                    (unsigned)event.x < canvas.width)
                {
                    current = (uint64_t)event.x *
                              tab_count / canvas.width;
                    dirty = 1;
                }
                if (event.wheel)
                {
                    tab_t *tab = &tabs[order[current]];
                    if (!tab->alternate_active)
                    {
                        dirty |= scroll(
                            tab, (int64_t)event.wheel * 3
                        );
                    }
                }
                pointer_buttons = event.buttons;
            }
        }
        if (!tab_count)
        {
            break;
        }
        tab_t *active = &tabs[order[current]];
        if (active->child)
        {
            tty_snapshot_t state = {
                .header = TTY_REQUEST(tty_snapshot_t),
                .handle = active->tty,
                .address = (uintptr_t)alternate,
                .capacity = sizeof(alternate),
                .revision = active->revision,
            };
            if (kernos_call(USER_TTY_V1,
                            TTY_SNAPSHOT,
                            &state,
                            sizeof(state)) >= 0)
            {
                active->revision = state.revision;
                dirty = 1;
            }
        }
        int caret_visible = (now / 500) % 2 == 0;
        if (!active->child && active->following &&
            caret_visible != last_caret)
        {
            dirty = 1;
        }
        last_caret = caret_visible;
        if (dirty && paint(caret_visible))
        {
            return 2;
        }
        dirty = 0;
        proc_idle();
    }
    return 0;
}
