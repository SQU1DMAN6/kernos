#include "../../include/power.h"
#include "../../include/io.h"

void reboot (
    void
)
{
    interrupts_save();
    write_port(
        0xCF9, 0x06
    ); // Chipset reset on PC-compatible machines.

    const struct
    {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) empty_idt = {0, 0};
    __asm__ volatile("lidt %0; int3" ::"m"(empty_idt)
                     : "memory");
    for (;;)
        __asm__ volatile("hlt");
}
