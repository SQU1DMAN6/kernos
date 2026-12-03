#ifndef TERMINAL_H
#define TERMINAL_H

#include <stdint.h>

#define INPUT_BUFFER_SIZE 256
#define COMMAND_HISTORY_SIZE 32

extern char input_buffer[INPUT_BUFFER_SIZE];
extern unsigned input_length;
extern unsigned input_cursor;

int terminal_init (void);
void render_terminal (void);
uint64_t terminal_rendered_cells (void);
void terminal_panic (uint64_t vector);
void term_put_char (char c);
void term_backspace (void);
void term_del (void);
void kprintln (void);
void kprint_uint (uint64_t value);
void kprint_hex (uint64_t value, unsigned digits);
void kprint (const char *str);
void shell_prompt (void);
void clear_screen (void);
void redraw_input_line (void);
void terminal_submit_input (void);

#endif
