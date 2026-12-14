#include "../../include/pic.h"
#include "../../include/io.h"

#define PIC_MASTER 0x20
#define PIC_SLAVE 0xA0
#define PIC_EOI 0x20

static void init_write (
    uint16_t port, uint8_t value
)
{
    write_port(port, value);
    write_port(0x80, 0);
}

void pic_remap_and_mask (
    void
)
{
    init_write(PIC_MASTER, 0x11);
    init_write(PIC_SLAVE, 0x11);
    init_write(PIC_MASTER + 1, PIC_VECTOR);
    init_write(PIC_SLAVE + 1, PIC_VECTOR + 8);
    init_write(PIC_MASTER + 1, 4);
    init_write(PIC_SLAVE + 1, 2);
    init_write(PIC_MASTER + 1, 1);
    init_write(PIC_SLAVE + 1, 1);
    write_port(PIC_MASTER + 1, 0xFF);
    write_port(PIC_SLAVE + 1, 0xFF);
}

void pic_unmask (
    unsigned irq
)
{
    if (irq >= 16)
        return;
    if (irq >= 8)
    {
        uint16_t master = PIC_MASTER + 1;
        write_port(master, read_port(master) & ~(1U << 2));
    }
    uint16_t port = (irq >= 8 ? PIC_SLAVE : PIC_MASTER) + 1;
    write_port(port, read_port(port) & ~(1U << (irq % 8)));
}

int pic_irq_spurious (
    unsigned irq
)
{
    if (irq != 7 && irq != 15)
        return 0;
    uint16_t port = irq == 7 ? PIC_MASTER : PIC_SLAVE;
    write_port(port, 0x0B); // Read the in-service register.
    if (read_port(port) & 0x80)
        return 0;
    if (irq == 15)
        write_port(PIC_MASTER, PIC_EOI);
    return 1;
}

void pic_acknowledge (
    unsigned irq
)
{
    if (irq >= 8)
        write_port(PIC_SLAVE, PIC_EOI);
    write_port(PIC_MASTER, PIC_EOI);
}
