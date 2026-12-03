#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

extern volatile uint64_t timer_ticks;

void timer_init (void);
void timer_handler_main (void);

#endif
