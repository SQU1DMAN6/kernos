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
void keyboard_key_press (uint8_t code,
                         int is_extended,
                         int shifted);
int keyboard_pending (void);
void keyboard_process (void);
keyboard_stats_t keyboard_stats (void);

#endif
