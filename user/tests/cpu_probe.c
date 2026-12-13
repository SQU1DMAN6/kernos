#include "../kernos.h"

int main (
    void
)
{
    static const char ready[] = "Worker entered\n";
    static const char done[] =
        "Worker retained its SSE state\n";
    uint64_t pid = kernos_call(KERNOS_GETPID, 0, 0, 0);
    __asm__ volatile("movq %0, %%xmm8" ::"r"(pid));
    kernos_call(KERNOS_WRITE, 1, ready, sizeof(ready) - 1);
    for (volatile unsigned i = 0; i < 40000000; i++)
    {
        __asm__ volatile("pause");
    }
    uint64_t restored;
    __asm__ volatile("movq %%xmm8, %0" : "=r"(restored));
    if (restored != pid)
    {
        return 1;
    }
    kernos_call(KERNOS_WRITE, 1, done, sizeof(done) - 1);
    return 19;
}
