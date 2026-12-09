#include "../kernos.h"

const char readonly_bytes[] = "Read-only bytes";

int main (
    void
)
{
    if (kernos_call(KERNOS_READ, 0, readonly_bytes, 1) !=
            -15 ||
        kernos_call(
            KERNOS_WRITE, 1, (const void *)0x100000, 1
        ) != -15 ||
        kernos_call(KERNOS_WRITE,
                    1,
                    (const void *)0xFFFFFFFFFFULL,
                    2) != -15)
    {
        return 1;
    }
    uintptr_t address = (uintptr_t)readonly_bytes;
    __asm__ volatile("movb $1, (%0)" ::"r"(address)
                     : "memory");
    return 2;
}
