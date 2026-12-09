#ifndef IDT_H
#define IDT_H

#include <stdint.h>

typedef struct
{
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rbp, rdx, rcx, rbx, rax;
    uint64_t vector, error, rip, cs, rflags, rsp, ss;
} interrupt_frame_t;

void idt_init (void);
void irq_set_handler (unsigned irq, void (*handler)(void));
void idt_set_kernel_stack (uintptr_t top);
void interrupt_dispatch (interrupt_frame_t *frame);

#endif
