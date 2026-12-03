#include "../include/terminal.h"
#include "../include/framebuffer.h"
#include "../include/kernos8x16.h"
#include "../include/string.h"
#include "../include/timer.h"
#include <stdint.h>

char term[TERM_H][TERM_W];
unsigned int term_x = 0;
unsigned int term_y = 0;

unsigned int cursor_x = 0;
unsigned int cursor_y = 0;
unsigned int scroll_offset = 0;

unsigned int prompt_x = 0;
unsigned int prompt_y = 0;

char input_buffer[INPUT_BUFFER_SIZE];
unsigned int input_length = 0;
unsigned int input_cursor = 0;

char command_history[32][INPUT_BUFFER_SIZE];
unsigned int history_count = 0;
int history_index = -1;

static const char PRIMARY_PROMPT[] = "=> ";
static const char CONTINUATION_PROMPT[] = " > ";

static uint32_t fg_colour = 0xFFFFFF;
static uint32_t bg_colour = 0x000000;

static volatile int terminal_dirty = 1;

static unsigned int prev_cursor_x;
static unsigned int prev_cursor_y;

static unsigned int terminal_rows (
    void
)
{
    unsigned int rows =
        framebuffer.height / KERNOS_FONT_HEIGHT;
    return rows < TERM_H ? rows : TERM_H;
}

static unsigned int terminal_columns (
    void
)
{
    unsigned int columns =
        framebuffer.width / KERNOS_FONT_WIDTH;
    return columns < TERM_W ? columns : TERM_W;
}

void terminal_set_colour (
    uint32_t fg, uint32_t bg
)
{
    fg_colour = fg;
    bg_colour = bg;
}

static void draw_char_fb (
    int cx, int cy, char c
)
{
    int px = cx * KERNOS_FONT_WIDTH;
    int py = cy * KERNOS_FONT_HEIGHT;

    const uint8_t *glyph = kernos_font8x16[(uint8_t)c];

    for (int y = 0; y < KERNOS_FONT_HEIGHT; y++)
    {
        uint8_t row = glyph[y];

        for (int x = 0; x < KERNOS_FONT_WIDTH; x++)
        {
            uint32_t colour =
                (row & (0x80 >> x)) ? fg_colour : bg_colour;
            put_pixel(px + x, py + y, colour);
        }
    }
}

static void draw_cursor_fb (
    int cx, int cy
)
{
    int px = cx * KERNOS_FONT_WIDTH;
    int py = cy * KERNOS_FONT_HEIGHT;

    for (int y = KERNOS_FONT_HEIGHT - 2;
         y < KERNOS_FONT_HEIGHT;
         y++)
    {
        for (int x = 0; x < KERNOS_FONT_WIDTH; x++)
        {
            put_pixel(px + x, py + y, fg_colour);
        }
    }
}

void scroll_terminal (
    void
)
{
    unsigned int rows = terminal_rows();
    unsigned int columns = terminal_columns();

    // Move every row up by one
    for (unsigned int y = 1; y < rows; y++)
    {
        for (unsigned int x = 0; x < columns; x++)
        {
            term[y - 1][x] = term[y][x];
        }
    }

    // Clear the bottom row
    for (unsigned int x = 0; x < columns; x++)
    {
        term[rows - 1][x] = 0;
    }

    // Move prompt up with the scroll to keep it visible
    if (prompt_y > 0)
    {
        prompt_y--;
    }

    terminal_dirty = 1;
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

    if (cursor_x >= terminal_columns())
    {
        kprintln();
    }

    term[cursor_y][cursor_x++] = c;
    terminal_dirty = 1;
}

void redraw_input_line (void);

void term_backspace (
    void
)
{
    if (input_cursor == 0)
    {
        return;
    }

    // Shift characters left
    for (unsigned int i = input_cursor - 1;
         i < input_length - 1;
         i++)
    {
        input_buffer[i] = input_buffer[i + 1];
    }

    input_length--;
    input_cursor--;

    input_buffer[input_length] = 0;

    terminal_dirty = 1;
    redraw_input_line();
}

void term_del (
    void
)
{
    if (input_cursor >= input_length)
    {
        return;
    }

    for (unsigned int i = input_cursor;
         i < input_length - 1;
         i++)
    {
        input_buffer[i] = input_buffer[i + 1];
    }

    input_length--;

    input_buffer[input_length] = 0;

    terminal_dirty = 1;
    redraw_input_line();
}

void render_terminal ()
{
    if (!terminal_dirty)
        return;

    terminal_dirty = 0;
    unsigned int rows = terminal_rows();
    unsigned int columns = terminal_columns();
    for (unsigned int fb_y = 0; fb_y < rows; fb_y++)
    {
        unsigned int term_y = fb_y + scroll_offset;

        if (term_y >= TERM_H)
        {
            continue;
        }

        for (unsigned int x = 0; x < columns; x++)
        {
            draw_char_fb(x, fb_y, term[term_y][x]);
        }
    }
}

void render_cursor (
    void
)
{
    unsigned int rows = terminal_rows();
    unsigned int columns = terminal_columns();
    unsigned int x = cursor_x;
    unsigned int y = cursor_y;

    // Erase the previous cursor by redrawing its cell.
    if (prev_cursor_x < columns &&
        prev_cursor_y >= scroll_offset &&
        prev_cursor_y - scroll_offset < rows)
    {
        draw_char_fb(prev_cursor_x,
                     prev_cursor_y - scroll_offset,
                     term[prev_cursor_y][prev_cursor_x]);
    }

    if (x < columns && y >= scroll_offset &&
        y - scroll_offset < rows && timer_ticks % 50 < 25)
    {
        draw_cursor_fb(x, y - scroll_offset);
    }

    prev_cursor_x = x;
    prev_cursor_y = y;
}

void kprintln (
    void
)
{
    cursor_x = 0;
    cursor_y++;

    unsigned int rows = terminal_rows();
    if (cursor_y >= rows)
    {
        scroll_terminal();
        cursor_y = rows - 1;
    }
}

void kprint (
    const char *str
)
{
    terminal_set_colour(0xFFFFFF, 0x000000);

    unsigned int i = 0;
    while (str[i] != '\0')
    {
        term_put_char(str[i++]);
    }

    terminal_dirty = 1;
}

void kprint_uint (
    uint32_t value
)
{
    char buf[11]; // max: 4294967295 + null
    int i = 10;
    buf[i] = '\0';

    if (value == 0)
    {
        kprint("0");
        return;
    }

    while (value > 0 && i > 0)
    {
        buf[--i] = '0' + (value % 10);
        value /= 10;
    }

    kprint(&buf[i]);
}

void shell_prompt (
    void
)
{
    if (cursor_x + sizeof(PRIMARY_PROMPT) >
        terminal_columns())
    {
        kprintln();
    }

    prompt_x = cursor_x;
    prompt_y = cursor_y;

    kprint(PRIMARY_PROMPT);
}

void clear_screen (
    void
)
{
    // Clear terminal buffer
    for (unsigned int y = 0; y < TERM_H; y++)
    {
        for (unsigned int x = 0; x < TERM_W; x++)
        {
            term[y][x] = 0;
        }
    }

    // Clear framebuffer
    framebuffer_fill(bg_colour);

    // Reset cursor position
    cursor_x = 0;
    cursor_y = 0;

    terminal_dirty = 1;
}

void redraw_input_line (
    void
)
{
    unsigned int x = prompt_x;
    unsigned int y = prompt_y;
    unsigned int rows = terminal_rows();
    unsigned int columns = terminal_columns();

    // The input occupies the display from the prompt down.
    for (unsigned int row = prompt_y; row < rows; row++)
    {
        unsigned int start = row == prompt_y ? prompt_x : 0;
        for (unsigned int column = start; column < columns;
             column++)
        {
            term[row][column] = 0;
        }
    }

    for (unsigned int i = 0; PRIMARY_PROMPT[i]; i++)
    {
        term[y][x++] = PRIMARY_PROMPT[i];
    }

    for (unsigned int i = 0; i < input_length; i++)
    {
        if (x >= columns)
        {
            x = 0;
            y++;

            if (y >= rows)
            {
                scroll_terminal();
                y = rows - 1;
            }

            for (unsigned int j = 0; CONTINUATION_PROMPT[j];
                 j++)
            {
                term[y][x++] = CONTINUATION_PROMPT[j];
            }
        }

        term[y][x++] = input_buffer[i];
    }

    x = prompt_x + strlen(PRIMARY_PROMPT);
    y = prompt_y;

    for (unsigned int i = 0; i < input_cursor; i++)
    {
        x++;

        if (x >= columns)
        {
            y++;
            x = strlen(PRIMARY_PROMPT);
        }
    }

    cursor_x = x;
    cursor_y = y < rows ? y : rows - 1;
    terminal_dirty = 1;
}
