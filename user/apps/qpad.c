#include "../../kernel/include/kernos16x32.h"
#include "../../kernel/include/kernos8x16.h"
#include "../../kernel/include/keyboard_map.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../lib/graphics.h"
#include "../lib/pieces.h"
#include "../lib/process.h"

#define DOC_LIMIT 4
#define UNDO_LIMIT 128

enum
{
    TEXT,
    HEX,
    BINARY
};

typedef struct
{
    uint64_t position;
    uint8_t before, after, removed, added;
} change_t;

typedef struct
{
    document_t bytes;
    change_t undo[UNDO_LIMIT];
    uint64_t cursor, top, anchor, numbered_to, line_number,
        inspected;
    unsigned mode, sub, count, history;
    int dirty, overwrite, selecting, fixed_mode;
} document_view_t;

static document_view_t documents[DOC_LIMIT];
static unsigned count = 1, active, large_font, prompt, quit;
static char entry[FS_MAX_PATH], recover[FS_MAX_PATH];
static unsigned entry_length;
static unsigned match_length;
static uint64_t match_position;
static const char *message;
static gfx_surface_t surface;
static uint8_t page[EDIT_PAGE];
static const char hex[] = "0123456789ABCDEF";

static unsigned cell_width (
    void
)
{
    return large_font ? 16 : 8;
}

static void label (
    unsigned x, unsigned y, const char *line, uint32_t ink
)
{
    unsigned width = cell_width(), pitch = width / 8;
    for (; *line && x + width <= surface.width;
         x += width, line++)
    {
        unsigned ch = (uint8_t)*line;
        const uint8_t *glyph = large_font
                                   ? kernos_font16x32[ch]
                                   : kernos_font8x16[ch];
        for (unsigned r = 0; r < width * 2; r++)
        {
            for (unsigned c = 0; c < width; c++)
            {
                if (glyph[r * pitch + c / 8] &
                    (128 >> (c % 8)))
                {
                    gfx_pixel(&surface, x + c, y + r, ink);
                }
            }
        }
    }
}

static unsigned text_span (
    const uint8_t *bytes,
    unsigned available,
    unsigned columns
)
{
    unsigned break_at = 0, i = 0;
    while (i < available && i < columns)
    {
        uint8_t ch = bytes[i++];
        if (ch == '\n')
        {
            return i;
        }
        if (ch == ' ' || ch == '\t')
        {
            break_at = i;
        }
    }
    if (i < available && bytes[i] == '\n')
    {
        return i + 1;
    }
    return i == columns && i < available && break_at
               ? break_at
               : i;
}

static uint64_t line_edge (
    const document_t *doc, uint64_t cursor, int forward
)
{
    uint8_t bytes[EDIT_PAGE];
    while (forward ? cursor < doc->size : cursor > 0)
    {
        size_t span = sizeof(bytes);
        if (!forward && cursor < span)
        {
            span = cursor;
        }
        uint64_t start = forward ? cursor : cursor - span;
        int64_t read =
            document_read(doc, start, bytes, span);
        if (read <= 0)
        {
            break;
        }
        if (forward)
        {
            for (int64_t i = 0; i < read; i++)
            {
                if (bytes[i] == '\n')
                {
                    return start + i;
                }
            }
            cursor += read;
        }
        else
        {
            while (read)
            {
                if (bytes[--read] == '\n')
                {
                    return start + read + 1;
                }
            }
            cursor = start;
        }
        proc_yield();
    }
    return cursor;
}

static uint64_t move_text_rows (
    const document_t *doc,
    uint64_t position,
    unsigned rows,
    int down
)
{
    uint64_t start = line_edge(doc, position, 0);
    uint64_t column = position - start;
    while (rows--)
    {
        if (down)
        {
            uint64_t end = line_edge(doc, start, 1);
            if (end == doc->size)
            {
                return end;
            }
            start = end + 1;
        }
        else
        {
            if (!start)
            {
                return 0;
            }
            start = line_edge(doc, start - 1, 0);
        }
    }
    uint64_t length = line_edge(doc, start, 1) - start;
    return start + (column < length ? column : length);
}

static uint64_t number_at (
    document_view_t *doc, uint64_t offset
)
{
    if (doc->numbered_to > offset)
    {
        doc->numbered_to = doc->line_number = 0;
    }
    while (doc->numbered_to < offset)
    {
        uint8_t bytes[EDIT_PAGE];
        uint64_t left = offset - doc->numbered_to;
        int64_t size = document_read(&doc->bytes,
                                     doc->numbered_to,
                                     bytes,
                                     left < sizeof(bytes)
                                         ? left
                                         : sizeof(bytes));
        if (size <= 0)
        {
            break;
        }
        for (int64_t i = 0; i < size; i++)
        {
            doc->line_number += bytes[i] == '\n';
        }
        doc->numbered_to += size;
        proc_yield();
    }
    return doc->line_number + 1;
}

static void invalidate_layout (
    document_view_t *doc, uint64_t position
)
{
    if (position < doc->numbered_to)
    {
        doc->numbered_to = doc->line_number = 0;
    }
}

static void gutter_label (
    char gutter[9], uint64_t value, unsigned base
)
{
    memset(gutter, base == 10 ? ' ' : '0', 8);
    gutter[8] = 0;
    unsigned column = 8;
    do
    {
        gutter[--column] = hex[value % base];
        value /= base;
    } while (column && (value || base == 16));
}

static uint64_t text_top (
    const document_view_t *doc,
    unsigned columns,
    unsigned rows
)
{
    // Keep a screenful above the caret even when one
    // logical line spans several pages.
    unsigned window = EDIT_PAGE / 2;
    uint64_t start =
        doc->cursor > window ? doc->cursor - window : 0;
    int64_t size = document_read(
        &doc->bytes, start, page, sizeof(page)
    );
    if (size <= 0)
    {
        return doc->cursor;
    }
    unsigned offsets[64], row = 0, offset = 0;
    for (;;)
    {
        offsets[row % rows] = offset;
        unsigned span = text_span(page + offset,
                                  size - offset,
                                  columns);
        if (!span || offset + span > doc->cursor - start)
        {
            break;
        }
        offset += span;
        row++;
    }
    return start +
           offsets[row >= rows ? (row + 1) % rows : 0];
}

static int display (
    document_view_t *doc
)
{
    const uint32_t ink = 0xFFE9F1EF, selected = 0xFF006E77;
    unsigned fw = cell_width(), fh = fw * 2;
    unsigned rows = surface.height / fh - 3;
    unsigned columns = surface.width / fw;
    unsigned per_row = columns - 9;
    if (doc->mode == HEX)
    {
        per_row = (columns - 11) / 4;
        if (per_row > 16)
        {
            per_row = 16;
        }
    }
    else if (doc->mode == BINARY)
    {
        per_row /= 9;
        if (per_row > 8)
        {
            per_row = 8;
        }
    }
    if (doc->cursor < doc->top ||
        doc->cursor - doc->top >= rows * per_row)
    {
        doc->top = doc->mode == TEXT
                       ? text_top(doc, per_row, rows)
                       : doc->cursor / per_row * per_row;
    }
    int64_t size = document_read(
        &doc->bytes, doc->top, page, sizeof(page)
    );
    if (size < 0)
    {
        message = sys_error(size);
        size = 0;
    }
    if (doc->mode == TEXT && size > 0)
    {
        unsigned visible = 0;
        for (unsigned r = 0;
             r < rows && visible < (unsigned)size;
             r++)
        {
            visible += text_span(page + visible,
                                 size - visible,
                                 per_row);
        }
        if (doc->cursor - doc->top >= visible &&
            (visible < doc->bytes.size - doc->top ||
             doc->cursor - doc->top >= rows * per_row))
        {
            uint64_t top = text_top(doc, per_row, rows);
            if (top != doc->top)
            {
                doc->top = top;
                size = document_read(
                    &doc->bytes, top, page, sizeof(page)
                );
                if (size < 0)
                {
                    message = sys_error(size);
                    size = 0;
                }
            }
        }
    }
    uint64_t line =
        doc->mode == TEXT ? number_at(doc, doc->top) : 0;
    int continuation = 0;
    gfx_fill(&surface,
             (gfx_rect_t){
                 0, 0, surface.width, surface.height},
             0xFF141B25);
    gfx_fill(&surface,
             (gfx_rect_t){0, 0, surface.width, fh},
             0xFF25394B);
    char title[] = "QPad  [1/1]";
    title[7] += active;
    title[9] += count - 1;
    label(0, 0, title, ink);
    label(13 * fw,
          0,
          doc->bytes.source[0] ? doc->bytes.source
                               : "Untitled",
          ink);
    unsigned n = 0;
    for (unsigned r = 0; r < rows && n <= (unsigned)size;
         r++)
    {
        char gutter[9] = {0};
        if (!continuation)
        {
            gutter_label(gutter,
                         doc->mode == TEXT ? line
                                           : doc->top + n,
                         doc->mode == TEXT ? 10 : 16);
        }
        unsigned y = (r + 1) * fh;
        label(0, y, gutter, 0xFF92B8C3);
        unsigned count = per_row;
        if (doc->mode == TEXT)
        {
            count = text_span(page + n, size - n, per_row);
            if (n + count == (unsigned)size &&
                count < per_row)
            {
                count++;
            }
            continuation = 1;
        }
        for (unsigned c = 0;
             c < count && n <= (unsigned)size;
             c++, n++)
        {
            unsigned byte =
                n < (unsigned)size ? page[n] : 0;
            char glyph[10] = {0};
            unsigned columns_per_byte =
                doc->mode == HEX      ? 3
                : doc->mode == BINARY ? 9
                                      : 1;
            unsigned x = (9 + c * columns_per_byte) * fw;
            uint64_t position = doc->top + n;
            int marked = doc->selecting &&
                         ((position >= doc->anchor &&
                           position < doc->cursor) ||
                          (position >= doc->cursor &&
                           position < doc->anchor));
            if (marked || doc->cursor == position)
            {
                gfx_fill(&surface,
                         (gfx_rect_t){
                             x + (doc->mode == TEXT
                                      ? 0
                                      : doc->sub * fw),
                             y,
                             fw,
                             fh},
                         selected);
            }
            if (n == (unsigned)size)
            {
                continue;
            }
            uint32_t colour = ink;
            if (doc->mode == HEX)
            {
                glyph[0] = hex[byte >> 4];
                glyph[1] = hex[byte & 15];
                char ascii[] = {
                    byte >= 32 && byte < 127 ? byte : '.',
                    0};
                label((11 + 3 * per_row + c) * fw,
                      y,
                      ascii,
                      ink);
            }
            else if (doc->mode == BINARY)
            {
                for (unsigned bit = 0; bit < 8; bit++)
                {
                    glyph[bit] =
                        '0' + ((byte >> (7 - bit)) & 1);
                }
            }
            else if (byte == '\n')
            {
                n++;
                line++;
                continuation = 0;
                break;
            }
            else
            {
                glyph[0] =
                    byte >= 32 && byte < 127 ? byte : '.';
                if (byte >= '0' && byte <= '9')
                {
                    colour = 0xFFE6BA82;
                }
            }
            label(x, y, glyph, colour);
        }
    }
    unsigned status = surface.height - 2 * fh;
    gfx_fill(&surface,
             (gfx_rect_t){0, status, surface.width, 2 * fh},
             0xFF25394B);
    label(0,
          status,
          doc->mode == TEXT  ? "Text"
          : doc->mode == HEX ? "Hex"
                             : "Binary",
          ink);
    label(8 * fw,
          status,
          recover[0]   ? recover
          : message    ? message
          : doc->dirty ? "Modified"
                       : "Ctrl+O Open  Ctrl+S Save  F2 "
                         "Text  F3 Hex  F4 Binary",
          ink);
    if (prompt)
    {
        label(0,
              status + fh,
              prompt == 1   ? "Open:"
              : prompt == 2 ? "Save As:"
              : prompt == 5 ? "Replace:"
              : prompt == 6 ? "Discard? Type yes:"
                            : "Find:",
              ink);
        label((prompt == 6 ? 19 : 10) * fw,
              status + fh,
              entry,
              ink);
    }
    gfx_damage(&surface,
               (gfx_rect_t){
                   0, 0, surface.width, surface.height});
    return gfx_present(&surface);
}

static int replace_byte (
    document_view_t *doc,
    unsigned remove,
    unsigned insert,
    uint8_t byte
)
{
    change_t item = {.position = doc->cursor,
                     .removed = remove,
                     .added = insert,
                     .after = byte};
    if (remove && document_read(&doc->bytes,
                                doc->cursor,
                                &item.before,
                                1) != 1)
    {
        message = "Could not read the original byte";
        return 0;
    }
    int status = document_edit(
        &doc->bytes, doc->cursor, remove, &byte, insert
    );
    if (status < 0)
    {
        message = sys_error(status);
        return 0;
    }
    doc->count = doc->history;
    if (doc->count == UNDO_LIMIT)
    {
        memmove(doc->undo,
                doc->undo + 1,
                (UNDO_LIMIT - 1) * sizeof(change_t));
        doc->count--;
    }
    doc->undo[doc->count++] = item;
    doc->history = doc->count;
    invalidate_layout(doc, doc->cursor);
    doc->dirty = 1;
    return 1;
}

static void undo (
    document_view_t *doc, int redo
)
{
    if (redo ? doc->history == doc->count : !doc->history)
    {
        return;
    }
    change_t *change = &doc->undo[doc->history - !redo];
    int status = document_edit(
        &doc->bytes,
        change->position,
        redo ? change->removed : change->added,
        redo ? &change->after : &change->before,
        redo ? change->added : change->removed
    );
    if (status < 0)
    {
        message = sys_error(status);
        return;
    }
    invalidate_layout(doc, change->position);
    doc->history += redo ? 1 : -1;
    doc->cursor = change->position +
                  (redo ? change->added : change->removed);
    doc->selecting = 0;
    doc->sub = 0;
    doc->dirty = 1;
}

static int inspect_binary (
    document_view_t *doc
)
{
    if (doc->fixed_mode || doc->dirty ||
        doc->mode != TEXT ||
        doc->inspected >= doc->bytes.size)
    {
        return 0;
    }
    int64_t size = document_read(
        &doc->bytes, doc->inspected, page, sizeof(page)
    );
    if (size <= 0)
    {
        doc->fixed_mode = 1;
        return 0;
    }
    doc->inspected += size;
    for (int64_t i = 0; i < size; i++)
    {
        if ((page[i] < 32 && page[i] != '\n' &&
             page[i] != '\r' && page[i] != '\t') ||
            page[i] == 127)
        {
            doc->mode = HEX;
            return 1;
        }
    }
    return 0;
}

static void open (
    document_view_t *doc, const char *path
)
{
    int status = document_open(&doc->bytes, path);
    if (status < 0)
    {
        message = sys_error(status);
        return;
    }
    doc->mode = TEXT;
    doc->fixed_mode = doc->dirty = doc->selecting = 0;
    doc->inspected = doc->numbered_to = doc->line_number =
        0;
    inspect_binary(doc);
    doc->cursor = doc->top = doc->sub = doc->count =
        doc->history = 0;
    doc->dirty = 0;
}

static void save (
    document_view_t *doc, const char *path
)
{
    file_issue_t issue = {0};
    int status = document_save(&doc->bytes, path, &issue);
    strcpy(recover, issue.path);
    message = status < 0 ? sys_error(status) : "Saved";
    if (status >= 0)
    {
        doc->dirty = 0;
        doc->count = doc->history = 0;
    }
}

static int find (
    document_view_t *doc
)
{
    if (!entry_length)
    {
        return 0;
    }
    for (uint64_t offset = doc->cursor;
         offset < doc->bytes.size;)
    {
        int64_t bytes = document_read(
            &doc->bytes, offset, page, sizeof(page)
        );
        if (bytes < entry_length)
        {
            break;
        }
        size_t next = bytes - entry_length + 1;
        for (size_t i = 0; i < next; i++)
        {
            unsigned j = 0;
            while (j < entry_length &&
                   page[i + j] == (uint8_t)entry[j])
            {
                j++;
            }
            if (j == entry_length)
            {
                doc->cursor = offset + i;
                doc->anchor = doc->cursor + entry_length;
                doc->selecting = 1;
                return 1;
            }
        }
        offset += next;
        proc_yield();
    }
    message = "Text not found";
    return 0;
}

static void close_document (
    void
)
{
    document_clear_edits(&documents[active].bytes);
    for (unsigned i = active + 1; i < count; i++)
    {
        documents[i - 1] = documents[i];
    }
    memset(&documents[--count], 0, sizeof(*documents));
    if (active && active == count)
    {
        active--;
    }
    quit = !count;
}

static void ask (
    unsigned action
)
{
    prompt = action;
    entry_length = 0;
    entry[0] = 0;
}

static void input (
    const user_event_t *event
)
{
    document_view_t *doc = &documents[active];
    unsigned code = event->code,
             ctrl = event->modifiers & INPUT_CTRL,
             shift = event->modifiers & INPUT_SHIFT;
    unsigned ch = code < 128
                      ? (shift ? keyboard_shift_map[code]
                               : keyboard_map[code])
                      : 0;
    message = 0;
    recover[0] = 0;
    if (prompt)
    {
        if (code == 1)
        {
            prompt = 0;
        }
        else if (ch == '\n')
        {
            unsigned action = prompt;
            prompt = 0;
            if (action == 1)
            {
                open(doc, entry);
            }
            else if (action == 2)
            {
                save(doc, entry);
            }
            else if (action == 3 || action == 4)
            {
                if (find(doc) && action == 4)
                {
                    match_position = doc->cursor;
                    match_length = entry_length;
                    ask(5);
                }
            }
            else if (action == 5)
            {
                int status =
                    document_edit(&doc->bytes,
                                  match_position,
                                  match_length,
                                  (const uint8_t *)entry,
                                  entry_length);
                if (status < 0)
                {
                    message = sys_error(status);
                }
                else
                {
                    invalidate_layout(doc, match_position);
                    doc->cursor =
                        match_position + entry_length;
                    doc->selecting = 0;
                    doc->dirty = 1;
                    doc->count = doc->history = 0;
                }
            }
            else if (action == 6 && strcmp(entry, "yes"))
            {
                close_document();
            }
        }
        else if (ch == '\b' && entry_length)
        {
            entry[--entry_length] = 0;
        }
        else if (ch >= 32 && ch < 127 &&
                 entry_length + 1 < sizeof(entry))
        {
            entry[entry_length++] = ch;
            entry[entry_length] = 0;
        }
        return;
    }
    if (code == 1)
    {
        for (unsigned i = 0; i < count; i++)
        {
            if (documents[i].dirty)
            {
                message = "Save modified documents before "
                          "exiting";
                return;
            }
        }
        quit = 1;
    }
    else if (ctrl && code == 0x18)
    {
        if (doc->dirty)
        {
            message =
                "Save this document before opening another";
        }
        else
        {
            ask(1);
        }
    }
    else if (ctrl && code == 0x1F)
    {
        if (shift || !doc->bytes.source[0])
        {
            ask(2);
        }
        else
        {
            save(doc, doc->bytes.source);
        }
    }
    else if (ctrl && (code == 0x21 || code == 0x23))
    {
        ask(code == 0x21 ? 3 : 4);
    }
    else if (ctrl && code == 0x31 && count < DOC_LIMIT)
    {
        active = count++;
    }
    else if (ctrl && code == 0x11)
    {
        if (doc->dirty)
        {
            ask(6);
        }
        else
        {
            close_document();
        }
    }
    else if (ctrl && code == 0x0F)
    {
        active = (active + (shift ? count - 1 : 1)) % count;
    }
    else if (ctrl && (code == 0x2C || code == 0x15))
    {
        undo(doc, code == 0x15);
    }
    else if (ctrl && (code == 0x0D || code == 0x0C))
    {
        large_font = code == 0x0D;
    }
    else if (ctrl && shift && code == 0x2E &&
             (doc->cursor < doc->bytes.size ||
              doc->selecting))
    {
        uint64_t start =
            doc->selecting && doc->anchor < doc->cursor
                ? doc->anchor
                : doc->cursor;
        uint64_t end =
            doc->selecting && doc->anchor > doc->cursor
                ? doc->anchor
                : doc->cursor;
        size_t bytes = doc->selecting ? end - start : 1;
        if (bytes && bytes <= sizeof(page) &&
            document_read(
                &doc->bytes, start, page, bytes
            ) == (int64_t)bytes)
        {
            if (proc_clipboard(PROCESS_CLIPBOARD_WRITE,
                               page,
                               bytes) < 0)
            {
                message = "Selection could not be copied "
                          "as plain text";
            }
        }
    }
    else if (ctrl && shift && code == 0x2F &&
             doc->mode == TEXT)
    {
        char clipboard[PROCESS_CLIPBOARD_LIMIT];
        int64_t bytes =
            proc_clipboard(PROCESS_CLIPBOARD_READ,
                           clipboard,
                           sizeof(clipboard));
        if (bytes > 0)
        {
            for (int64_t i = 0; i < bytes; i++)
            {
                if (!replace_byte(doc, 0, 1, clipboard[i]))
                {
                    break;
                }
                doc->cursor++;
            }
        }
    }
    else if (code >= 0x3C && code <= 0x3E)
    {
        doc->mode = code - 0x3C;
        doc->fixed_mode = 1;
        doc->top = doc->sub = 0;
    }
    else if (code == 0x152)
    {
        doc->overwrite = !doc->overwrite;
    }
    else if (code == 0x14B || (ch == '\b' && doc->cursor))
    {
        if (shift && !doc->selecting && ch != '\b')
        {
            doc->anchor = doc->cursor;
        }
        doc->selecting = shift && ch != '\b';
        if (doc->cursor)
        {
            doc->cursor--;
        }
        doc->sub = 0;
        if (ch == '\b' && doc->cursor < doc->bytes.size)
        {
            replace_byte(doc, 1, 0, 0);
        }
    }
    else if (code == 0x14D)
    {
        if (shift && !doc->selecting)
        {
            doc->anchor = doc->cursor;
        }
        doc->selecting = !!shift;
        if (doc->cursor < doc->bytes.size)
        {
            doc->cursor++;
        }
        doc->sub = 0;
    }
    else if (code == 0x148 || code == 0x150 ||
             code == 0x149 || code == 0x151)
    {
        if (shift && !doc->selecting)
        {
            doc->anchor = doc->cursor;
        }
        doc->selecting = !!shift;
        unsigned rows =
            code == 0x149 || code == 0x151
                ? surface.height / (cell_width() * 2) - 3
                : 1;
        if (doc->mode == TEXT)
        {
            doc->cursor = move_text_rows(&doc->bytes,
                                         doc->cursor,
                                         rows,
                                         code == 0x150 ||
                                             code == 0x151);
            return;
        }
        unsigned columns = surface.width / cell_width();
        unsigned step = doc->mode == HEX
                            ? (columns - 11) / 4
                            : (columns - 9) / 9;
        unsigned max = doc->mode == HEX ? 16 : 8;
        step = (step < max ? step : max) * rows;
        if (code == 0x148 || code == 0x149)
        {
            doc->cursor = doc->cursor >= step
                              ? doc->cursor - step
                              : 0;
        }
        else
        {
            doc->cursor +=
                doc->bytes.size - doc->cursor < step
                    ? doc->bytes.size - doc->cursor
                    : step;
        }
        doc->sub = 0;
    }
    else if (code == 0x147 || code == 0x14F)
    {
        if (shift && !doc->selecting)
        {
            doc->anchor = doc->cursor;
        }
        doc->selecting = !!shift;
        if (doc->mode == TEXT && !ctrl)
        {
            doc->cursor = line_edge(&doc->bytes,
                                    doc->cursor,
                                    code == 0x14F);
        }
        else
        {
            doc->cursor =
                code == 0x147 ? 0 : doc->bytes.size;
        }
        doc->sub = 0;
    }
    else if (code == 0x153 && doc->cursor < doc->bytes.size)
    {
        replace_byte(doc, 1, 0, 0);
    }
    else if (!ctrl && ch &&
             (ch >= 32 || ch == '\n' || ch == '\t'))
    {
        if (doc->mode == TEXT)
        {
            if (replace_byte(doc,
                             doc->overwrite &&
                                 doc->cursor <
                                     doc->bytes.size,
                             1,
                             ch))
            {
                doc->cursor++;
            }
            return;
        }
        unsigned digit = 0;
        if (ch >= 'a' && ch <= 'f')
        {
            ch -= 'a' - 'A';
        }
        while (digit < 16 &&
               (unsigned char)hex[digit] != ch)
        {
            digit++;
        }
        if (digit >= (doc->mode == HEX ? 16U : 2U))
        {
            return;
        }
        uint8_t byte = 0;
        unsigned remove = doc->cursor < doc->bytes.size &&
                          (doc->overwrite || doc->sub ||
                           doc->mode == BINARY);
        if (remove && document_read(
                          &doc->bytes, doc->cursor, &byte, 1
                      ) != 1)
        {
            return;
        }
        unsigned shift_count = doc->mode == HEX
                                   ? 4 * (1 - doc->sub)
                                   : 7 - doc->sub;
        unsigned mask = (doc->mode == HEX ? 15U : 1U)
                        << shift_count;
        byte = (byte & ~mask) | (digit << shift_count);
        if (replace_byte(doc, remove, 1, byte) &&
            ++doc->sub == (doc->mode == HEX ? 2U : 8U))
        {
            doc->sub = 0;
            doc->cursor++;
        }
    }
}

int main (
    int argc, char **argv
)
{
    int64_t session = gfx_session(GFX_SESSION_GET);
    gfx_display_t display_info;
    if (session <= 0 || gfx_display_info(&display_info) ||
        gfx_create(&surface,
                   display_info.width < 760
                       ? display_info.width
                       : 760,
                   display_info.height < 480
                       ? display_info.height
                       : 480))
    {
        return 1;
    }
    if (argc > 1)
    {
        open(&documents[active], argv[1]);
    }
    if (display(&documents[active]) ||
        gfx_publish(GFX_SURFACE_PUBLISH,
                    surface.handle,
                    session) <= 0)
    {
        return 2;
    }
    while (!quit)
    {
        user_event_t event;
        if (!proc_event(&event) &&
            event.type == INPUT_KEY &&
            (event.flags & INPUT_PRESS))
        {
            input(&event);
            if (!quit && display(&documents[active]))
            {
                return 2;
            }
        }
        else
        {
            if (inspect_binary(&documents[active]) &&
                display(&documents[active]))
            {
                return 2;
            }
            proc_idle();
        }
    }
    return 0;
}
