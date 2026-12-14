#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

extern volatile uint64_t timer_ticks;

#define LOCAL_TIMER_VECTOR 0x40

void timer_start (void);
int timer_preemptive (void);
void timer_local_interrupt (void);
void timer_handler_main (void);

#endif
