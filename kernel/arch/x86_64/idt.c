#include "../../include/idt.h"
#include "../../include/pic.h"
#include "../../include/process.h"
#include "../../include/serial.h"
#include "../../include/terminal.h"
#include "../../include/timer.h"
#include <stddef.h>

#define CODE_SELECTOR 0x08
#define TSS_SELECTOR 0x18
#define INTERRUPT_GATE 0x8E

struct idt_gate
{
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t flags;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t reserved;
} __attribute__((packed));

struct tss64
{
    uint32_t reserved0;
    uint64_t rsp[3];
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t io_bitmap;
} __attribute__((packed));

struct descriptor_register
{
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

_Static_assert(sizeof(struct idt_gate) == 16,
               "64-bit interrupt gate layout");
_Static_assert(sizeof(struct tss64) == 104,
               "64-bit task state layout");
_Static_assert(offsetof(interrupt_frame_t, vector) == 120,
               "Interrupt stub frame layout");

extern void (*const interrupt_stubs[256])(void);
extern uint64_t gdt[7];
extern char stack_top[];

static struct idt_gate idt[256]
    __attribute__((aligned(16)));
static struct tss64 tss;
static void (*irq_handlers[16])(void);
static uint8_t emergency_stacks[3][8192]
    __attribute__((aligned(16)));

void idt_init (
    void
)
{
    tss.rsp[0] = (uintptr_t)stack_top;
    for (unsigned i = 0; i < 3; i++)
    {
        tss.ist[i] =
            (uintptr_t)(emergency_stacks[i] +
                        sizeof(emergency_stacks[i]));
    }
    tss.io_bitmap = sizeof(tss);

    uintptr_t base = (uintptr_t)&tss;
    gdt[3] =
        (sizeof(tss) - 1) | ((base & 0xFFFFFFULL) << 16) |
        (0x89ULL << 40) | ((base & 0xFF000000ULL) << 32);
    gdt[4] = base >> 32;

    for (unsigned vector = 0; vector < 256; vector++)
    {
        uintptr_t offset =
            (uintptr_t)interrupt_stubs[vector];
        idt[vector] = (struct idt_gate){
            .offset_low = offset,
            .selector = CODE_SELECTOR,
            .flags = INTERRUPT_GATE,
            .offset_middle = offset >> 16,
            .offset_high = offset >> 32,
        };
    }
    idt[USER_SYSCALL_VECTOR].flags = INTERRUPT_GATE | 0x60;
    idt[8].ist = 1;  // Double fault
    idt[2].ist = 2;  // Non-maskable interrupt
    idt[18].ist = 3; // Machine check

    const struct descriptor_register gdtr = {
        sizeof(gdt) - 1, (uintptr_t)gdt};
    const struct descriptor_register idtr = {
        sizeof(idt) - 1, (uintptr_t)idt};
    __asm__ volatile("lgdt %0; ltr %1; lidt %2" ::"m"(gdtr),
                     "r"((uint16_t)TSS_SELECTOR),
                     "m"(idtr)
                     : "memory");
}

void irq_set_handler (
    unsigned irq, void (*handler)(void)
)
{
    if (irq < 16)
    {
        irq_handlers[irq] = handler;
    }
}

void idt_set_kernel_stack (
    uintptr_t top
)
{
    tss.rsp[0] = top ? top : (uintptr_t)stack_top;
}

void interrupt_dispatch (
    interrupt_frame_t *frame
)
{
    if (frame->vector == LOCAL_TIMER_VECTOR)
    {
        timer_local_interrupt();
        process_preempt(frame);
        return;
    }
    if (frame->vector >= PIC_VECTOR &&
        frame->vector < PIC_VECTOR + 16)
    {
        unsigned irq = frame->vector - PIC_VECTOR;
        if (pic_irq_spurious(irq))
        {
            return;
        }
        if (irq_handlers[irq])
        {
            irq_handlers[irq]();
        }
        pic_acknowledge(irq);
        if (!irq)
        {
            process_preempt(frame);
        }
        return;
    }

    if (frame->vector == 0xFF)
    {
        return; // Reserved for an APIC spurious interrupt.
    }

    uint64_t fault_address = 0;
    if (frame->vector == 14)
    {
        __asm__ volatile("mov %%cr2, %0"
                         : "=r"(fault_address));
    }

    if ((frame->cs & 3) == 3 &&
        process_interrupt(frame, fault_address))
    {
        return;
    }
    if (frame->vector == 3)
    {
        serial_write_string(
            "[ TRAP ] Breakpoint handled\n"
        );
        return;
    }

    serial_write_string("[ FAULT ] Vector ");
    serial_write_hex32(frame->vector);
    serial_write_string(" error ");
    serial_write_hex64(frame->error);
    serial_write_string(" RIP ");
    serial_write_hex64(frame->rip);
    serial_write_string(" RSP ");
    serial_write_hex64(frame->rsp);
    if (frame->vector == 14)
    {
        serial_write_string(" CR2 ");
        serial_write_hex64(fault_address);
    }
    serial_write_char('\n');

    terminal_panic(frame->vector);
    for (;;)
    {
        __asm__ volatile("cli; hlt");
    }
}
