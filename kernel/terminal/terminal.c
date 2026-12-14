#include "../include/terminal.h"
#include "../include/clock.h"
#include "../include/graphics.h"
#include "../include/kernos16x32.h"
#include "../include/kernos8x16.h"
#include "../include/paging.h"
#include "../include/pmm.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/word_edit.h"

#define TERM_W TERMINAL_COLUMNS_LIMIT
#define VIEW_ROWS TERMINAL_ROWS_LIMIT

#define HISTORY_PREFERRED 32768
#define HISTORY_MINIMUM 1024
#define HISTORY_RESERVE 256
#define CONTINUATION 3
#define KEY_QUEUE 256
#define DRAW_RUN_CELLS 16
#define CARET_TOGGLE_MS 500

typedef struct
{
    unsigned x;
    uint64_t line;
} position_t;

char input_buffer[INPUT_BUFFER_SIZE];
unsigned input_length, input_cursor;

static char history_reserve[HISTORY_RESERVE * TERM_W];
static char *history = history_reserve;
static unsigned history_capacity = HISTORY_RESERVE;
static unsigned history_width;
static char painted[VIEW_ROWS][TERM_W];
static char alternate[VIEW_ROWS][TERM_W];
static char prompt[FS_MAX_PATH + 4];
static unsigned columns, rows, font_width, prompt_length;
static terminal_font_t font;
static uint64_t oldest, last, view_top;
static position_t cursor, painted_cursor;
static uint64_t drawn_cells;
static unsigned key_head, key_tail;
static uint16_t alternate_keys[KEY_QUEUE];
static terminal_cursor_t alternate_cursor;
static int alternate_active, alternate_caret;
static int display_suspended;
static int following = 1, redraw = 1, editor, line_ready,
           painted_cursor_visible, clear_pending;

static uint64_t latest_line (void);
static position_t caret (void);

static char *history_line (
    uint64_t line
)
{
    return history +
           (line % history_capacity) * history_width;
}

static int allocate_history (
    unsigned capacity
)
{
    if (!history_width ||
        history_width >
            (SIZE_MAX - (PAGE_SIZE - 1)) / capacity)
    {
        return 0;
    }
    size_t bytes = (size_t)capacity * history_width;
    size_t pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t address =
        pmm_alloc(pages, BOOT_IDENTITY_LIMIT);
    if (!address)
    {
        return 0;
    }
    char *expanded = (char *)(uintptr_t)address;
    for (uint64_t line = oldest; line <= last; line++)
    {
        memcpy(expanded + (line % capacity) * history_width,
               history_line(line),
               history_width);
    }
    history = expanded;
    history_capacity = capacity;
    return 1;
}

static void next_line (
    void
)
{
    cursor.x = 0;
    cursor.line++;
    if (cursor.line <= last)
    {
        return;
    }
    last = cursor.line;
    if (last - oldest >= history_capacity)
    {
        oldest = last - history_capacity + 1;
    }
    memset(history_line(last), 0, history_width);
}

static void put_char (
    char c
)
{
    if (c == '\n')
    {
        next_line();
        return;
    }
    if (cursor.x >= columns)
    {
        next_line();
    }
    history_line(cursor.line)[cursor.x++] = c;
}

static void repaint (
    void
)
{
    clear_pending = redraw = 1;
}

int terminal_set_font (
    terminal_font_t mode
)
{
    if (mode != TERMINAL_FONT_8X16 &&
        mode != TERMINAL_FONT_16X32)
    {
        return K_INVALID;
    }
    if (font == mode)
    {
        return 0;
    }
    if (alternate_active)
    {
        return K_BUSY;
    }
    unsigned width = mode == TERMINAL_FONT_16X32
                         ? KERNOS_LARGE_FONT_WIDTH
                         : KERNOS_FONT_WIDTH;
    unsigned new_columns = graphics_width() / width;
    unsigned new_rows = graphics_height() / mode;
    if (new_columns <= CONTINUATION || !new_rows)
    {
        return K_UNSUPPORTED;
    }

    columns = new_columns > TERM_W ? TERM_W : new_columns;
    rows = new_rows > VIEW_ROWS ? VIEW_ROWS : new_rows;
    font_width = width;
    font = mode;
    repaint();
    serial_write_string("[ TERM ] Glyph ");
    serial_write_hex32(font_width);
    serial_write_char('x');
    serial_write_hex32(font);
    serial_write_string(" cells ");
    serial_write_hex32(columns);
    serial_write_char('x');
    serial_write_hex32(rows);
    serial_write_char('\n');
    return 0;
}

int terminal_init (
    void
)
{
    if (terminal_set_font(TERMINAL_FONT_8X16) < 0)
    {
        return 0;
    }
    // The compact font has the most columns of the two
    // modes.
    history_width = columns;
    memset(history_line(0), 0, history_width);
    return 1;
}

void terminal_expand_history (
    void
)
{
    if (!allocate_history(HISTORY_PREFERRED))
    {
        allocate_history(HISTORY_MINIMUM);
    }
    serial_write_string("[ TERM ] History lines ");
    serial_write_hex32(history_capacity);
    serial_write_string(" stride ");
    serial_write_hex32(history_width);
    serial_write_char('\n');
}

int64_t terminal_write (
    const void *bytes, size_t size
)
{
    if ((!bytes && size) || size > INT64_MAX)
    {
        return K_INVALID;
    }
    if (!size)
    {
        return 0;
    }
    size_t length = size;
    uint64_t first_line = cursor.line;
    const char *text = bytes;
    while (size)
    {
        if (*text == '\n')
        {
            next_line();
            text++;
            size--;
            continue;
        }
        if (cursor.x >= columns)
        {
            next_line();
        }
        char *dest = history_line(cursor.line) + cursor.x;
        size_t limit = columns - cursor.x;
        if (limit > size)
        {
            limit = size;
        }
        size_t count = 0;
        while (count < limit && text[count] != '\n')
        {
            dest[count] = text[count];
            count++;
        }
        cursor.x += count;
        text += count;
        size -= count;
    }
    if (editor && cursor.x)
    {
        next_line(); // Keep asynchronous output above the
                     // prompt.
    }
    if (following || view_top < oldest ||
        first_line < view_top + rows)
    {
        redraw = 1;
    }
    return length;
}

void kprint (
    const char *text
)
{
    sys_terminal_write(text, strlen(text));
}

void kprintln (
    void
)
{
    sys_terminal_write("\n", 1);
}

void kprint_uint (
    uint64_t value
)
{
    char number[20];
    unsigned offset = sizeof(number);
    do
    {
        number[--offset] = '0' + value % 10;
        value /= 10;
    } while (value);
    sys_terminal_write(number + offset,
                       sizeof(number) - offset);
}

void kprint_hex (
    uint64_t value, unsigned digits
)
{
    static const char hex[] = "0123456789abcdef";
    char number[16];
    if (digits > sizeof(number))
    {
        digits = sizeof(number);
    }
    for (unsigned i = 0; i < digits; i++)
    {
        number[digits - i - 1] =
            hex[(value >> (i * 4)) & 15];
    }
    sys_terminal_write(number, digits);
}

void clear_screen (
    void
)
{
    memset(history_line(0), 0, history_width);
    oldest = last = view_top = 0;
    cursor = (position_t){0};
    following = 1;
    repaint();
}

static uint64_t latest_top (
    void
)
{
    uint64_t end = latest_line();
    uint64_t top = end + 1 > rows ? end + 1 - rows : 0;
    return top < oldest ? oldest : top;
}

static uint64_t viewport (
    void
)
{
    uint64_t top = latest_top();
    if (!following)
    {
        if (view_top < oldest)
        {
            view_top = oldest;
        }
        if (view_top > top)
        {
            view_top = top;
        }
        return view_top;
    }
    position_t caret_pos = caret();
    return editor && caret_pos.line < top ? caret_pos.line
                                          : top;
}

void terminal_scroll (
    int amount
)
{
    uint64_t top = viewport();
    int was_following = following;
    uint64_t bottom = latest_top();
    if (amount > 0)
    {
        unsigned shift = amount;
        view_top =
            shift > top - oldest ? oldest : top - shift;
        following = view_top == bottom;
    }
    else if (amount < 0)
    {
        uint64_t shift = -(int64_t)amount;
        view_top =
            shift > bottom - top ? bottom : top + shift;
        following = view_top == bottom;
    }
    else
    {
        following = 1;
    }
    if (following != was_following || viewport() != top)
    {
        redraw = 1;
    }
}

int terminal_get_state (
    terminal_state_t *state
)
{
    if (!state)
    {
        return K_INVALID;
    }
    *state = (terminal_state_t){columns,
                                rows,
                                last - oldest + 1,
                                latest_top() - viewport()};
    return 0;
}

int terminal_alternate (
    int enabled
)
{
    if (enabled && alternate_active)
    {
        return K_BUSY;
    }
    if (enabled)
    {
        memset(alternate, 0, sizeof(alternate));
    }
    alternate_active = enabled;
    alternate_caret = 0;
    key_head = key_tail = 0;
    redraw = 1;
    return 0;
}

int terminal_present (
    const char *cells,
    size_t count,
    const terminal_cursor_t *at
)
{
    if (!alternate_active)
    {
        return K_INVALID;
    }
    if (!cells || count != (size_t)rows * columns ||
        (at && (at->column >= columns || at->row >= rows)))
    {
        return K_RANGE;
    }
    for (unsigned row = 0; row < rows; row++)
    {
        memcpy(alternate[row],
               cells + row * columns,
               columns);
    }
    alternate_caret = at != 0;
    if (at)
    {
        alternate_cursor = *at;
    }
    redraw = 1;
    return 0;
}

int terminal_capture_key (
    unsigned key
)
{
    if (!alternate_active)
    {
        return 0;
    }
    if (key && key_head - key_tail < KEY_QUEUE)
    {
        alternate_keys[key_head++ % KEY_QUEUE] = key;
    }
    return 1;
}

int terminal_read_key (
    void
)
{
    if (!alternate_active || key_head == key_tail)
    {
        return K_AGAIN;
    }
    return alternate_keys[key_tail++ % KEY_QUEUE];
}

static position_t input_position (
    unsigned index
)
{
    unsigned line = prompt_length / columns;
    unsigned x = prompt_length % columns;
    unsigned capacity = columns - x;
    if (index >= capacity)
    {
        index -= capacity;
        capacity = columns - CONTINUATION;
        return (position_t){CONTINUATION + index % capacity,
                            cursor.line + line + 1 +
                                index / capacity};
    }
    return (position_t){x + index, cursor.line + line};
}

static position_t caret (
    void
)
{
    return editor ? input_position(input_cursor) : cursor;
}

static uint64_t latest_line (
    void
)
{
    return editor ? input_position(input_length).line
                  : last;
}

static char editor_cell (
    uint64_t anchor, uint64_t line, unsigned x
)
{
    uint64_t row = line - anchor;
    uint64_t text = row * columns + x;
    if (text < prompt_length)
    {
        return prompt[text];
    }

    unsigned first_line = prompt_length / columns;
    uint64_t index;
    if (row == first_line)
    {
        index = text - prompt_length;
    }
    else
    {
        index = columns - prompt_length % columns +
                (row - first_line - 1) *
                    (columns - CONTINUATION);
        if (index >= input_length)
        {
            return 0;
        }
        if (x < CONTINUATION)
        {
            return " > "[x];
        }
        index += x - CONTINUATION;
    }
    return index < input_length ? input_buffer[index] : 0;
}

static void draw_run (
    unsigned x,
    unsigned y,
    unsigned count,
    unsigned underline
)
{
    unsigned bytes = font_width / 8;
    unsigned stride = count * bytes;
    unsigned last_glyph_row = font - font / 8;
    uint8_t
        strip[DRAW_RUN_CELLS * sizeof(kernos_font16x32[0])];

    // Assemble adjacent changed cells into contiguous
    // scanlines for the write-combining framebuffer.
    for (unsigned cell = 0; cell < count; cell++)
    {
        unsigned char c = painted[y][x + cell];
        const uint8_t *glyph = font == TERMINAL_FONT_16X32
                                   ? kernos_font16x32[c]
                                   : kernos_font8x16[c];
        for (unsigned row = 0; row < (unsigned)font; row++)
        {
            uint8_t *out =
                strip + row * stride + cell * bytes;
            int solid = x + cell == underline &&
                        row >= last_glyph_row;
            out[0] = solid ? 0xFF : glyph[0];
            if (bytes == 2)
            {
                out[1] = solid ? 0xFF : glyph[1];
            }
            glyph += bytes;
        }
    }

    graphics_blit_mono(x * font_width,
                       y * font,
                       strip,
                       count * font_width,
                       font,
                       0xFFFFFF,
                       0);
    drawn_cells += count;
}

void terminal_suspend_display (
    int suspended
)
{
    display_suspended = suspended;
    if (!suspended)
    {
        clear_pending = redraw = 1;
    }
}

void render_terminal (
    void
)
{
    if (display_suspended || !rows ||
        columns <= CONTINUATION)
    {
        return;
    }

    uint64_t top = alternate_active ? 0 : viewport();
    position_t shown =
        alternate_active
            ? (position_t){alternate_cursor.column,
                           alternate_cursor.row}
            : caret();
    int visible =
        (alternate_active ? alternate_caret : following) &&
        shown.x < columns && shown.line >= top &&
        shown.line - top < rows &&
        (clock_ms() / CARET_TOGGLE_MS) % 2 == 0;
    shown.line = visible ? shown.line - top : 0;
    uint64_t before = drawn_cells;

    if (!redraw)
    {
        if (visible != painted_cursor_visible)
        {
            position_t cell =
                visible ? shown : painted_cursor;
            draw_run(cell.x,
                     cell.line,
                     1,
                     visible ? cell.x : columns);
        }
    }
    else
    {
        redraw = 0;
        if (clear_pending)
        {
            graphics_fill(0);
            memset(painted, 0, sizeof(painted));
            painted_cursor_visible = clear_pending = 0;
        }

        for (unsigned y = 0; y < rows; y++)
        {
            uint64_t line = top + y;
            const char *cells = 0;
            int overlay_row = !alternate_active && editor &&
                              line >= cursor.line;
            if (alternate_active)
            {
                cells = alternate[y];
            }
            else if (!overlay_row && line >= oldest &&
                     line <= last)
            {
                cells = history_line(line);
            }

            unsigned underline = visible && y == shown.line
                                     ? shown.x
                                     : columns;
            unsigned old_underline =
                painted_cursor_visible &&
                        y == painted_cursor.line
                    ? painted_cursor.x
                    : columns;
            unsigned run = 0;
            for (unsigned x = 0; x < columns; x++)
            {
                unsigned char c =
                    overlay_row
                        ? editor_cell(cursor.line, line, x)
                    : cells ? cells[x]
                            : 0;
                if (c == ' ')
                {
                    c = 0;
                }
                int changed =
                    c != (unsigned char)painted[y][x] ||
                    (x == underline) !=
                        (x == old_underline);
                if (changed)
                {
                    painted[y][x] = c;
                    if (++run == DRAW_RUN_CELLS)
                    {
                        draw_run(
                            x + 1 - run, y, run, underline
                        );
                        run = 0;
                    }
                }
                else if (run)
                {
                    draw_run(x - run, y, run, underline);
                    run = 0;
                }
            }
            if (run)
            {
                draw_run(columns - run, y, run, underline);
            }
        }
    }

    if (drawn_cells != before)
    {
        graphics_present();
    }
    painted_cursor = shown;
    painted_cursor_visible = visible;
}

uint64_t terminal_rendered_cells (
    void
)
{
    return drawn_cells;
}

void terminal_panic (
    uint64_t vector
)
{
    static int panicking;
    if (panicking || !rows || columns <= CONTINUATION)
    {
        return;
    }
    panicking = 1;
    terminal_suspend_display(0);
    editor = 0;
    alternate_active = 0;
    clear_screen();
    kprint("Kernos stopped on exception ");
    kprint_uint(vector);
    kprintln();
    kprint("See the serial log for the CPU state.");
    render_terminal();
}

void terminal_prompt (
    const char *text
)
{
    if (cursor.x)
    {
        next_line();
    }
    strcpy(prompt, text);
    prompt_length = strlen(prompt);
    editor = redraw = 1;
}

void terminal_edit (
    const char *text
)
{
    strcpy(input_buffer, text);
    input_cursor = input_length = strlen(text);
    redraw = 1;
}

static void erase_input (
    unsigned start, unsigned end
)
{
    if (start == end)
    {
        return;
    }

    memmove(input_buffer + start,
            input_buffer + end,
            input_length - end + 1);
    input_length -= end - start;
    input_cursor = start;
}

void terminal_input_key (
    unsigned key
)
{
    switch (key)
    {
    case TERM_KEY_LEFT:
        if (input_cursor)
        {
            input_cursor--;
        }
        break;
    case TERM_KEY_RIGHT:
        if (input_cursor < input_length)
        {
            input_cursor++;
        }
        break;
    case TERM_KEY_HOME:
        input_cursor = 0;
        break;
    case TERM_KEY_END:
        input_cursor = input_length;
        break;
    case TERM_KEY_WORD_LEFT:
        input_cursor =
            previous_word(input_buffer, 0, input_cursor);
        break;
    case TERM_KEY_WORD_RIGHT:
        input_cursor = next_word(input_buffer,
                                 input_cursor,
                                 input_length);
        break;
    case TERM_KEY_WORD_BACKSPACE:
        erase_input(
            previous_word(input_buffer, 0, input_cursor),
            input_cursor
        );
        break;
    case TERM_KEY_WORD_DELETE:
        erase_input(input_cursor,
                    word_delete_end(input_buffer,
                                    input_cursor,
                                    input_length));
        break;
    case TERM_KEY_DELETE:
        if (input_cursor < input_length)
        {
            erase_input(input_cursor, input_cursor + 1);
        }
        break;
    case '\b':
        if (input_cursor)
        {
            erase_input(input_cursor - 1, input_cursor);
        }
        break;
    default:
        if (!key || key > 255 ||
            input_length == INPUT_BUFFER_SIZE - 1)
        {
            return;
        }

        memmove(input_buffer + input_cursor + 1,
                input_buffer + input_cursor,
                input_length - input_cursor + 1);
        input_buffer[input_cursor++] = key;
        input_length++;
        break;
    }
    redraw = 1;
}

void terminal_submit_input (
    void
)
{
    if (!editor)
    {
        return;
    }

    // Commit the editor overlay into output history exactly
    // once.
    uint64_t base = cursor.line;
    position_t final;
    if (input_length)
    {
        final = input_position(input_length - 1);
    }
    else
    {
        final = (position_t){(prompt_length - 1) % columns,
                             base + (prompt_length - 1) /
                                        columns};
    }
    editor = 0;
    for (uint64_t line = base; line <= final.line; line++)
    {
        if (line != base)
        {
            next_line();
        }
        unsigned end =
            line == final.line ? final.x + 1 : columns;
        for (unsigned x = 0; x < end; x++)
        {
            put_char(editor_cell(base, line, x));
        }
    }
    line_ready = redraw = 1;
}

int64_t terminal_read (
    char *out, size_t size
)
{
    if (!out || size <= input_length)
    {
        return K_RANGE;
    }
    if (!line_ready)
    {
        return K_AGAIN;
    }
    memcpy(out, input_buffer, input_length);
    out[input_length] = 0;
    line_ready = 0;
    return input_length;
}
