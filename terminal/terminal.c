#include "../include/terminal.h"
#include "../include/graphics.h"
#include "../include/kernos8x16.h"
#include "../include/string.h"
#include "../include/timer.h"

#define TERM_W 128
#define TERM_H 80
#define PROMPT_WIDTH 3

typedef struct
{
    unsigned x, y;
} position_t;

char input_buffer[INPUT_BUFFER_SIZE];
unsigned input_length;
unsigned input_cursor;

static char cells[TERM_H][TERM_W];
static char painted[TERM_H][TERM_W];
static uint8_t dirty[TERM_H];
static unsigned columns, rows;
static position_t cursor, painted_cursor;
static int painted_cursor_visible;
static unsigned prompt_row, editor_rows;
static uint64_t drawn_cells;

static void set_cell (
    unsigned x, unsigned y, char c
)
{
    if (cells[y][x] != c)
    {
        cells[y][x] = c;
        dirty[y] = 1;
    }
}

int terminal_init (
    void
)
{
    columns = graphics_width() / KERNOS_FONT_WIDTH;
    rows = graphics_height() / KERNOS_FONT_HEIGHT;
    if (columns <= PROMPT_WIDTH || !rows)
        return 0;
    if (columns > TERM_W)
        columns = TERM_W;
    if (rows > TERM_H)
        rows = TERM_H;
    clear_screen();
    return 1;
}

static void scroll_terminal (
    void
)
{
    memmove(cells[0],
            cells[1],
            (rows - 1) * sizeof(cells[0]));
    memset(cells[rows - 1], 0, sizeof(cells[0]));
    memset(dirty, 1, rows);
    if (prompt_row)
        prompt_row--;
}

void kprintln (
    void
)
{
    cursor.x = 0;
    if (cursor.y + 1 < rows)
        cursor.y++;
    else
        scroll_terminal();
}

void term_put_char (
    char c
)
{
    if (c == '\n')
    {
        kprintln();
        return;
    }
    if (cursor.x == columns)
        kprintln();
    set_cell(cursor.x++, cursor.y, c);
}

void kprint (
    const char *str
)
{
    while (*str)
        term_put_char(*str++);
}

void kprint_uint (
    uint64_t value
)
{
    char buffer[20];
    unsigned length = 0;
    do
    {
        buffer[length++] = '0' + value % 10;
        value /= 10;
    } while (value);
    while (length)
        term_put_char(buffer[--length]);
}

void kprint_hex (
    uint64_t value, unsigned digits
)
{
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = digits; i > 0; i--)
        term_put_char(hex[(value >> ((i - 1) * 4)) & 0xF]);
}

void clear_screen (
    void
)
{
    graphics_fill(0);
    memset(cells, 0, sizeof(cells));
    memset(painted, 0, sizeof(painted));
    memset(dirty, 0, sizeof(dirty));
    cursor = (position_t){0, 0};
    painted_cursor_visible = 0;
}

void render_terminal (
    void
)
{
    if (!rows || columns <= PROMPT_WIDTH)
        return;

    int visible =
        cursor.x < columns && timer_ticks % 50 < 25;
    if (visible != painted_cursor_visible ||
        (visible && (cursor.x != painted_cursor.x ||
                     cursor.y != painted_cursor.y)))
    {
        if (painted_cursor_visible)
            dirty[painted_cursor.y] = 1;
        if (visible)
            dirty[cursor.y] = 1;
    }

    for (unsigned y = 0; y < rows; y++)
    {
        if (!dirty[y])
            continue;
        dirty[y] = 0;
        for (unsigned x = 0; x < columns; x++)
        {
            int old_overlay = painted_cursor_visible &&
                              x == painted_cursor.x &&
                              y == painted_cursor.y;
            int overlay =
                visible && x == cursor.x && y == cursor.y;
            unsigned char c = cells[y][x];
            if (c == (unsigned char)painted[y][x] &&
                overlay == old_overlay)
                continue;

            const uint8_t *glyph = kernos_font8x16[c];
            uint8_t underlined[KERNOS_FONT_HEIGHT];
            if (overlay)
            {
                memcpy(underlined,
                       glyph,
                       sizeof(underlined));
                underlined[KERNOS_FONT_HEIGHT - 2] = 0xFF;
                underlined[KERNOS_FONT_HEIGHT - 1] = 0xFF;
                glyph = underlined;
            }
            graphics_blit_mono(x * KERNOS_FONT_WIDTH,
                               y * KERNOS_FONT_HEIGHT,
                               glyph,
                               KERNOS_FONT_HEIGHT,
                               0xFFFFFF,
                               0);
            painted[y][x] = c;
            drawn_cells++;
        }
    }

    painted_cursor = cursor;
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
    if (panicking || !rows || columns <= PROMPT_WIDTH)
        return;
    panicking = 1;
    clear_screen();
    kprint("Kernos stopped on exception ");
    kprint_uint(vector);
    kprintln();
    kprint("See the serial log for the CPU state.");
    render_terminal();
}

void shell_prompt (
    void
)
{
    if (cursor.x)
        kprintln();
    prompt_row = cursor.y;
    editor_rows = 0;
    redraw_input_line();
}

void term_backspace (
    void
)
{
    if (!input_cursor)
        return;
    input_cursor--;
    term_del();
}

void term_del (
    void
)
{
    if (input_cursor < input_length)
    {
        memmove(input_buffer + input_cursor,
                input_buffer + input_cursor + 1,
                input_length - input_cursor);
        input_length--;
    }
}

void redraw_input_line (
    void
)
{
    unsigned width = columns - PROMPT_WIDTH;
    unsigned caret_row = input_cursor / width;
    unsigned last_row = input_length / width;
    while (prompt_row && prompt_row + last_row >= rows)
        scroll_terminal();

    // Very small modes can show a moving window into the
    // input.
    unsigned first =
        caret_row >= rows ? caret_row - rows + 1 : 0;
    unsigned new_rows = last_row - first + 1;
    if (new_rows > rows - prompt_row)
        new_rows = rows - prompt_row;

    unsigned redraw_rows =
        new_rows > editor_rows ? new_rows : editor_rows;
    if (redraw_rows > rows - prompt_row)
        redraw_rows = rows - prompt_row;

    for (unsigned row = 0; row < redraw_rows; row++)
    {
        unsigned line = first + row;
        const char *prompt = line == 0 ? "=> " : " > ";
        for (unsigned x = 0; x < columns; x++)
        {
            char c = 0;
            if (row < new_rows &&
                (!line || line * width < input_length))
            {
                if (x < PROMPT_WIDTH)
                    c = prompt[x];
                else
                {
                    unsigned index =
                        line * width + x - PROMPT_WIDTH;
                    if (index < input_length)
                        c = input_buffer[index];
                }
            }
            set_cell(x, prompt_row + row, c);
        }
    }

    editor_rows = new_rows;
    cursor =
        (position_t){PROMPT_WIDTH + input_cursor % width,
                     prompt_row + caret_row - first};
}

void terminal_submit_input (
    void
)
{
    input_cursor = input_length;
    redraw_input_line();

    // At an exact column boundary the insertion caret is on
    // the following row, but the submitted command ends on
    // the old row.
    if (input_length && cursor.x == PROMPT_WIDTH &&
        cursor.y > prompt_row)
    {
        cursor.x = columns;
        cursor.y--;
    }
}
