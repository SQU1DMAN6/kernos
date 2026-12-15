#include "../../include/power.h"
#include "../../include/acpi.h"
#include "../../include/io.h"
#include "../../include/serial.h"
#include "../../include/system.h"
#include "../../include/terminal.h"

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

void poweroff (
    void
)
{
    int status = sys_sync();
    uint64_t flags = interrupts_save();
    const char *message =
        status < 0 ? sys_error(status) : acpi_request_s5();
    interrupts_restore(flags);
    kprint(message);
    kprintln();
    serial_write_string("[ POWER ] ");
    serial_write_string(message);
    serial_write_char('\n');
}
