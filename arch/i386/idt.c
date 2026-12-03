#include "../../include/idt.h"
#include "../../include/io.h"
#include "../../include/pic.h"

#define IDT_SIZE 256
#define INTERRUPT_GATE 0x8e
#define KERNEL_CODE_SEGMENT 0x08

extern void keyboard_handler (void);
extern void timer_handler (void);
extern void spurious_irq7 (void);
extern void spurious_irq15 (void);

struct IDT_entry
{
    unsigned short offset_low;
    unsigned short selector;
    unsigned char zero;
    unsigned char type_attr;
    unsigned short offset_high;
};

static struct IDT_entry IDT[IDT_SIZE];

static void set_gate (
    unsigned int vector, void (*handler)(void)
)
{
    unsigned long address = (unsigned long)handler;
    IDT[vector] = (struct IDT_entry){
        .offset_low = address & 0xFFFF,
        .selector = KERNEL_CODE_SEGMENT,
        .type_attr = INTERRUPT_GATE,
        .offset_high = address >> 16,
    };
}

void idt_init (
    void
)
{
    set_gate(0x20, timer_handler);
    set_gate(0x21, keyboard_handler);
    // The PIC may report these vectors even when masked.
    set_gate(0x27, spurious_irq7);
    set_gate(0x2F, spurious_irq15);

    struct
    {
        unsigned short limit;
        unsigned int base;
    } __attribute__((packed)) idtp = {
        .limit = sizeof(IDT) - 1,
        .base = (unsigned int)IDT,
    };

    load_idt((unsigned long *)&idtp);
    pic_remap_and_mask();
}
