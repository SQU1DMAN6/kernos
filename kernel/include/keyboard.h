#ifndef KEYBOARD_H
#define KEYBOARD_H

#include <stdint.h>

typedef struct
{
    uint64_t processed;
    uint64_t dropped;
    uint64_t total_cycles;
    uint64_t longest_cycles;
} keyboard_stats_t;

int keyboard_init (void);
void keyboard_irq (void);
void keyboard_poll (void);
int ps2_pointer_init (void);
void keyboard_key_event (uint8_t code,
                         int is_extended,
                         unsigned modifiers,
                         unsigned flags);
int keyboard_pending (void);
void keyboard_process (void);
void keyboard_set_polling (int legacy, unsigned usb_hosts);
int keyboard_poll_sources (void);
// Service scroll and Escape keys during foreground output.
int keyboard_check_cancel (void);
keyboard_stats_t keyboard_stats (void);

#endif
