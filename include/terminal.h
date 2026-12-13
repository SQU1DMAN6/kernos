#ifndef TERMINAL_H
#define TERMINAL_H

#include "system.h"
#include <stdint.h>

#define INPUT_BUFFER_SIZE 256
#define COMMAND_HISTORY_SIZE 32

extern char input_buffer[INPUT_BUFFER_SIZE];
extern unsigned input_length;
extern unsigned input_cursor;

int terminal_init (void);
void terminal_expand_history (void);
void render_terminal (void);
void terminal_suspend_display (int suspended);
uint64_t terminal_rendered_cells (void);
void terminal_panic (uint64_t vector);
void terminal_input_key (unsigned key);
void kprintln (void);
void kprint_uint (uint64_t value);
void kprint_hex (uint64_t value, unsigned digits);
void kprint (const char *str);
void terminal_prompt (const char *text);
void clear_screen (void);
void terminal_submit_input (void);
void terminal_edit (const char *text);
int64_t terminal_read (char *out, size_t size);
int64_t terminal_write (const void *bytes, size_t size);
void terminal_scroll (int lines);
int terminal_get_state (terminal_state_t *state);
int terminal_set_font (terminal_font_t font);
int terminal_alternate (int enabled);
int terminal_present (const char *cells,
                      size_t count,
                      const terminal_cursor_t *cursor);
int terminal_read_key (void);
int terminal_capture_key (unsigned key);

#endif
