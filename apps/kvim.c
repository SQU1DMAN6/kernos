#include "../include/kvim.h"
#include "../include/file_ops.h"
#include "../include/memory.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/system.h"
#include "../include/word_edit.h"

#define EDITOR_LIMIT (128 * 1024)
#define ESCAPE 27

typedef enum
{
    NORMAL,
    INSERT,
    COMMAND
} mode_t;

typedef struct
{
    char path[FS_MAX_PATH], command[FS_MAX_PATH],
        message[96];
    char *text, *screen;
    size_t size, capacity, cursor, goal, command_length;
    unsigned columns, rows, top, left;
    mode_t mode;
    char prefix;
    int modified, existing, readonly, crlf;
} editor_t;

static editor_t *active;

static const char *basename (
    const char *path
)
{
    const char *name = path;
    while (*path)
    {
        if (*path++ == '/')
        {
            name = path;
        }
    }
    return name;
}

static void message (
    editor_t *e, const char *text, const char *detail
)
{
    size_t length = strlen(text);
    if (length >= sizeof(e->message))
    {
        length = sizeof(e->message) - 1;
    }
    memcpy(e->message, text, length);
    if (detail && length + 1 < sizeof(e->message))
    {
        e->message[length++] = ' ';
        while (*detail && length + 1 < sizeof(e->message))
        {
            e->message[length++] = *detail++;
        }
    }
    e->message[length] = 0;
}

static int reserve (
    editor_t *e, size_t size
)
{
    if (size > EDITOR_LIMIT)
    {
        return K_NOSPACE;
    }
    if (size <= e->capacity)
    {
        return 0;
    }
    size_t capacity = e->capacity ? e->capacity : 512;
    while (capacity < size)
    {
        capacity *= 2;
    }
    char *text = kmalloc(capacity);
    if (!text)
    {
        return K_NOMEM;
    }
    if (e->size)
    {
        memcpy(text, e->text, e->size);
    }
    kfree(e->text);
    e->text = text;
    e->capacity = capacity;
    return 0;
}

static size_t start_of_line (
    const editor_t *e, size_t offset
)
{
    while (offset && e->text[offset - 1] != '\n')
    {
        offset--;
    }
    return offset;
}

static size_t end_of_line (
    const editor_t *e, size_t offset
)
{
    while (offset < e->size && e->text[offset] != '\n')
    {
        offset++;
    }
    return offset;
}

static void vertical (
    editor_t *e, int down
)
{
    size_t start = start_of_line(e, e->cursor);
    if (e->goal == SIZE_MAX)
    {
        e->goal = e->cursor - start;
    }
    if (down)
    {
        start = end_of_line(e, e->cursor);
        if (start == e->size)
        {
            return;
        }
        start++;
    }
    else
    {
        if (!start)
        {
            return;
        }
        start = start_of_line(e, start - 1);
    }
    size_t width = end_of_line(e, start) - start;
    e->cursor = start + (e->goal < width ? e->goal : width);
}

static int navigate (
    editor_t *e, unsigned key
)
{
    switch (key)
    {
    case TERM_KEY_UP:
        vertical(e, 0);
        return 1;
    case TERM_KEY_DOWN:
        vertical(e, 1);
        return 1;
    case TERM_KEY_PAGE_UP:
    case TERM_KEY_PAGE_DOWN:
        for (unsigned i = 0; i < e->rows - 2; i++)
        {
            vertical(e, key == TERM_KEY_PAGE_DOWN);
        }
        return 1;
    case TERM_KEY_LEFT:
        if (e->cursor && e->text[e->cursor - 1] != '\n')
        {
            e->cursor--;
        }
        break;
    case TERM_KEY_RIGHT:
        if (e->cursor < e->size &&
            e->text[e->cursor] != '\n')
        {
            e->cursor++;
        }
        break;
    case TERM_KEY_HOME:
        e->cursor = start_of_line(e, e->cursor);
        break;
    case TERM_KEY_END:
        e->cursor = end_of_line(e, e->cursor);
        break;
    default:
        return 0;
    }
    e->goal = SIZE_MAX;
    return 1;
}

static int insert (
    editor_t *e, char c
)
{
    int status = reserve(e, e->size + 1);
    if (status < 0)
    {
        return status;
    }
    memmove(e->text + e->cursor + 1,
            e->text + e->cursor,
            e->size - e->cursor);
    e->text[e->cursor++] = c;
    e->size++;
    e->modified = 1;
    e->goal = SIZE_MAX;
    return 0;
}

static void erase (
    editor_t *e, size_t start, size_t end
)
{
    if (start == end)
    {
        return;
    }
    memmove(e->text + start, e->text + end, e->size - end);
    e->size -= end - start;
    e->cursor = start;
    e->modified = 1;
    e->goal = SIZE_MAX;
}

static int edit_word (
    editor_t *e, unsigned key
)
{
    switch (key)
    {
    case TERM_KEY_WORD_LEFT:
        e->cursor = previous_word(
            e->text, start_of_line(e, e->cursor), e->cursor
        );
        break;
    case TERM_KEY_WORD_RIGHT:
        e->cursor = next_word(e->text,
                              e->cursor,
                              end_of_line(e, e->cursor));
        break;
    case TERM_KEY_WORD_BACKSPACE:
        erase(e,
              previous_word(e->text,
                            start_of_line(e, e->cursor),
                            e->cursor),
              e->cursor);
        break;
    case TERM_KEY_WORD_DELETE:
        erase(e,
              e->cursor,
              word_delete_end(e->text,
                              e->cursor,
                              end_of_line(e, e->cursor)));
        break;
    default:
        return 0;
    }

    e->goal = SIZE_MAX;
    return 1;
}

static void remove_line (
    editor_t *e
)
{
    size_t start = start_of_line(e, e->cursor),
           end = end_of_line(e, e->cursor);
    if (end < e->size)
    {
        end++;
    }
    else if (start)
    {
        start--;
    }
    erase(e, start, end);
}

static int load (
    editor_t *e
)
{
    fs_info_t info;
    int status = sys_stat(e->path, &info);
    if (status == K_NOENT)
    {
        return 0;
    }
    if (status < 0)
    {
        return status;
    }
    if (info.type != FS_FILE)
    {
        return K_ISDIR;
    }
    if (info.size > EDITOR_LIMIT)
    {
        return K_NOSPACE;
    }

    status = reserve(e, info.size);
    if (status < 0)
    {
        return status;
    }
    int fd = sys_open(e->path, VFS_READ);
    if (fd < 0)
    {
        return fd;
    }
    int64_t count = sys_read(fd, e->text, info.size);
    status = sys_close(fd);
    if (count < 0 || (uint64_t)count != info.size)
    {
        return count < 0 ? count : K_IO;
    }
    if (status < 0)
    {
        return status;
    }

    unsigned dos = 0, lf = 0;
    for (size_t i = 0; i < (size_t)count; i++)
    {
        unsigned char c = e->text[i];
        if (c == '\r' && i + 1 < (size_t)count &&
            e->text[i + 1] == '\n')
        {
            dos++;
            continue;
        }
        if (c == '\n')
        {
            lf += !i || e->text[i - 1] != '\r';
        }
        else if ((c < 32 && c != '\t') || c == 127)
        {
            return K_UNSUPPORTED;
        }
    }
    if (dos && lf)
    {
        return K_UNSUPPORTED;
    }
    for (size_t i = 0; i < (size_t)count; i++)
    {
        if (e->text[i] != '\r')
        {
            e->text[e->size++] = e->text[i];
        }
    }
    e->crlf = dos != 0;
    e->existing = 1;
    e->readonly = info.readonly;
    return 0;
}

static int save (
    editor_t *e, const char *name, file_issue_t *issue
)
{
    char target[FS_MAX_PATH];
    int status = sys_path(name, target, 1);
    if (status < 0)
    {
        return status;
    }

    char *encoded = 0;
    size_t size = e->size;
    if (e->crlf && e->size)
    {
        for (size_t i = 0; i < e->size; i++)
        {
            size += e->text[i] == '\n';
        }
        if (size > EDITOR_LIMIT)
        {
            return K_NOSPACE;
        }
        encoded = kmalloc(size);
        if (!encoded)
        {
            return K_NOMEM;
        }
        char *out = encoded;
        for (size_t i = 0; i < e->size; i++)
        {
            if (e->text[i] == '\n')
            {
                *out++ = '\r';
            }
            *out++ = e->text[i];
        }
    }
    status =
        file_save(target,
                  encoded ? encoded : e->text,
                  size,
                  e->existing && strcmp(target, e->path),
                  issue);
    kfree(encoded);
    if (!status)
    {
        strcpy(e->path, target);
        e->existing = 1;
        e->modified = e->readonly = 0;
    }
    return status;
}

static size_t write_cells (
    char *to, size_t width, const char *text
)
{
    size_t n = 0;
    while (n < width && text[n])
    {
        to[n] = text[n];
        n++;
    }
    return n;
}

static void draw_document (
    editor_t *e
)
{
    unsigned height = e->rows - 2;
    size_t start = start_of_line(e, e->cursor);
    unsigned cursor_line = 0, column = e->cursor - start;
    for (size_t i = 0; i < start; i++)
    {
        cursor_line += e->text[i] == '\n';
    }
    if (cursor_line < e->top)
    {
        e->top = cursor_line;
    }
    else if (cursor_line - e->top >= height)
    {
        e->top = cursor_line - height + 1;
    }
    if (column < e->left)
    {
        e->left = column;
    }
    else if (column - e->left >= e->columns)
    {
        e->left = column - e->columns + 1;
    }

    memset(e->screen, 0, e->rows * e->columns);
    size_t offset = 0;
    for (unsigned line = 0; line < e->top; line++)
    {
        offset = end_of_line(e, offset) + 1;
    }
    for (unsigned line = 0; line < height; line++)
    {
        char *row = e->screen + line * e->columns;
        if (offset > e->size)
        {
            row[0] = '~';
            continue;
        }
        size_t end = end_of_line(e, offset);
        for (unsigned x = 0;
             x < e->columns && offset + e->left + x < end;
             x++)
        {
            char c = e->text[offset + e->left + x];
            row[x] = c == '\t' ? ' ' : c;
        }
        offset = end + 1;
    }

    char *status = e->screen + height * e->columns;
    const char *mode = e->mode == INSERT    ? "INSERT "
                       : e->mode == COMMAND ? "COMMAND "
                                            : "NORMAL ";
    unsigned used = write_cells(status, e->columns, mode);
    if (e->modified)
    {
        used += write_cells(status + used,
                            e->columns - used,
                            "[+] ");
    }
    if (!e->existing)
    {
        used += write_cells(status + used,
                            e->columns - used,
                            "[New] ");
    }
    if (e->readonly)
    {
        used += write_cells(status + used,
                            e->columns - used,
                            "[RO] ");
    }
    write_cells(status + used,
                e->columns - used,
                basename(e->path));

    char *last = status + e->columns;
    terminal_cursor_t caret = {column - e->left,
                               cursor_line - e->top};
    if (e->mode == COMMAND)
    {
        size_t visible = e->columns - 2;
        size_t skip = e->command_length > visible
                          ? e->command_length - visible
                          : 0;
        last[0] = ':';
        write_cells(last + 1, visible, e->command + skip);
        caret = (terminal_cursor_t){
            e->command_length - skip + 1, e->rows - 1};
    }
    else
    {
        write_cells(last,
                    e->columns,
                    e->message[0]
                        ? e->message
                        : "i insert  :w save  :q quit");
    }
    sys_terminal_present(e->screen,
                         e->rows * e->columns,
                         &caret);
}

static int command (
    editor_t *e
)
{
    char *text = e->command;
    while (*text == ' ')
    {
        text++;
    }
    size_t length = strlen(text);
    while (length && text[length - 1] == ' ')
    {
        text[--length] = 0;
    }
    if (strcmp(text, "q!"))
    {
        return 1;
    }
    if (strcmp(text, "q"))
    {
        if (!e->modified)
        {
            return 1;
        }
        message(e, "Unsaved changes. Use :w or :q!", 0);
        return 0;
    }

    int quit = strcmp(text, "wq");
    const char *name = e->path;
    if (strncmp(text, "w ", 2))
    {
        char *argument = text + 2;
        while (*argument == ' ')
        {
            argument++;
        }
        size_t size = strlen(argument);
        if (size >= 2 && argument[0] == '"' &&
            argument[size - 1] == '"')
        {
            argument[size - 1] = 0;
            argument++;
        }
        name = argument;
    }
    else if (!quit && !strcmp(text, "w"))
    {
        message(e, "Unknown command", 0);
        return 0;
    }
    file_issue_t issue = {0};
    int status = save(e, name, &issue);
    if (status < 0)
    {
        message(e,
                sys_error(status),
                issue.path[0] ? basename(issue.path) : 0);
    }
    else
    {
        message(e,
                issue.path[0] ? "Saved. Check backup"
                              : "Written",
                issue.path[0] ? basename(issue.path) : 0);
    }
    // Display a backup warning before allowing a
    // save-and-exit.
    return !status && quit && !issue.path[0];
}

static int command_key (
    editor_t *e, unsigned key
)
{
    switch (key)
    {
    case ESCAPE:
        e->mode = NORMAL;
        return 0;
    case '\n':
        e->mode = NORMAL;
        return command(e);
    case '\b':
        if (e->command_length)
        {
            e->command[--e->command_length] = 0;
        }
        else
        {
            e->mode = NORMAL;
        }
        return 0;
    default:
        if (key >= 32 && key < 127 &&
            e->command_length + 1 < sizeof(e->command))
        {
            e->command[e->command_length++] = key;
            e->command[e->command_length] = 0;
        }
        return 0;
    }
}

static void insert_key (
    editor_t *e, unsigned key
)
{
    if (edit_word(e, key))
    {
        return;
    }

    if (key == ESCAPE)
    {
        e->mode = NORMAL;
    }
    else if (key == '\b' && e->cursor)
    {
        erase(e, e->cursor - 1, e->cursor);
    }
    else if (key == TERM_KEY_DELETE && e->cursor < e->size)
    {
        erase(e, e->cursor, e->cursor + 1);
    }
    else if (!navigate(e, key) &&
             ((key >= 32 && key < 127) || key == '\n' ||
              key == '\t'))
    {
        int status = insert(e, key);
        if (status < 0)
        {
            message(e, sys_error(status), 0);
        }
    }
}

static void normal_key (
    editor_t *e, unsigned key
)
{
    unsigned prefix = e->prefix;
    e->prefix = 0;
    if (edit_word(e, key))
    {
        return;
    }

    switch (key)
    {
    case 'd':
        if (prefix == 'd')
        {
            remove_line(e);
        }
        else
        {
            e->prefix = 'd';
        }
        return;
    case 'g':
        if (prefix == 'g')
        {
            e->cursor = 0;
            e->goal = SIZE_MAX;
        }
        else
        {
            e->prefix = 'g';
        }
        return;
    case 'G':
        e->cursor = e->size;
        e->goal = SIZE_MAX;
        return;
    case 'a':
        navigate(e, TERM_KEY_RIGHT);
        e->mode = INSERT;
        return;
    case 'i':
        e->mode = INSERT;
        return;
    case ':':
        e->mode = COMMAND;
        e->command_length = 0;
        e->command[0] = 0;
        return;
    case 'x':
    case TERM_KEY_DELETE:
        if (e->cursor < e->size &&
            e->text[e->cursor] != '\n')
        {
            erase(e, e->cursor, e->cursor + 1);
        }
        return;
    case 'h':
        key = TERM_KEY_LEFT;
        break;
    case 'j':
        key = TERM_KEY_DOWN;
        break;
    case 'k':
        key = TERM_KEY_UP;
        break;
    case 'l':
        key = TERM_KEY_RIGHT;
        break;
    case '0':
        key = TERM_KEY_HOME;
        break;
    case '$':
        key = TERM_KEY_END;
        break;
    }
    navigate(e, key);
}

static void release (
    editor_t *e
)
{
    kfree(e->text);
    kfree(e->screen);
    kfree(e);
}

int kvim_start (
    const char *path
)
{
    if (active)
    {
        return K_BUSY;
    }
    terminal_state_t state;
    int status = sys_terminal_get_state(&state);
    if (status < 0)
    {
        return status;
    }
    if (state.columns < 12 || state.rows < 4)
    {
        return K_UNSUPPORTED;
    }

    editor_t *e = kmalloc(sizeof(*e));
    if (!e)
    {
        return K_NOMEM;
    }
    *e = (editor_t){.columns = state.columns,
                    .rows = state.rows,
                    .goal = SIZE_MAX};
    status = sys_path(path, e->path, 1);
    if (!status)
    {
        status = load(e);
    }
    if (!status)
    {
        e->screen = kmalloc(state.columns * state.rows);
        if (!e->screen)
        {
            status = K_NOMEM;
        }
    }
    if (!status)
    {
        status = sys_terminal_alternate(1);
    }
    if (status < 0)
    {
        release(e);
        return status;
    }
    active = e;
    draw_document(e);
    return 0;
}

void kvim_poll (
    void
)
{
    editor_t *e = active;
    if (!e)
    {
        return;
    }
    int key = sys_terminal_key();
    if (key < 0)
    {
        return;
    }
    do
    {
        e->message[0] = 0;
        if (e->mode == COMMAND)
        {
            if (command_key(e, key))
            {
                sys_terminal_alternate(0);
                active = 0;
                release(e);
                return;
            }
        }
        else if (e->mode == INSERT)
        {
            insert_key(e, key);
        }
        else
        {
            normal_key(e, key);
        }
        key = sys_terminal_key();
    } while (key >= 0);
    draw_document(e);
}
