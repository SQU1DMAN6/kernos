#include "../../include/clock.h"
#include "../../include/io.h"

#include <cpuid.h>
#include <stdint.h>

#define PIT_CHANNEL2 0x42
#define PIT_CONTROL 0x43
#define PC_SPEAKER 0x61

static uint64_t epoch;
static uint64_t cycles_per_ms;

static uint64_t timestamp (
    void
)
{
    uint32_t low, high;
    __asm__ volatile("lfence; rdtsc"
                     : "=a"(low), "=d"(high)::"memory");
    return ((uint64_t)high << 32) | low;
}

static uint64_t calibrate_pit (
    void
)
{
    const unsigned count = 11932; // Approximately 10 ms.
    uint8_t old = read_port(PC_SPEAKER);
    if (old == 0xFF)
        return 0;
    write_port(PC_SPEAKER, old & ~3U);
    write_port(
        PIT_CONTROL, 0xB0
    ); // Channel 2, one-shot, low/high bytes.
    write_port(PIT_CHANNEL2, count & 0xFF);
    write_port(PIT_CHANNEL2, count >> 8);
    uint64_t start = timestamp();
    write_port(PC_SPEAKER, (old & ~2U) | 1U);
    int observed_low = 0;
    uint64_t elapsed = 0;
    for (unsigned retry = 0; retry < 150000; retry++)
    {
        if (!(read_port(PC_SPEAKER) & 0x20))
            observed_low = 1;
        else if (observed_low)
        {
            elapsed = timestamp() - start;
            break;
        }
        if (timestamp() - start >= 250000000ULL)
            break;
    }
    write_port(PC_SPEAKER, old);
    return elapsed / 10;
}

void clock_init (
    void
)
{
    if (cycles_per_ms)
        return;

    unsigned eax, ebx, ecx, edx;
    if (__get_cpuid_count(
            0x15, 0, &eax, &ebx, &ecx, &edx
        ) &&
        eax && ebx && ecx)
        cycles_per_ms = (uint64_t)ecx * ebx / eax / 1000;
    if (!cycles_per_ms)
        cycles_per_ms = calibrate_pit();
    if (!cycles_per_ms &&
        __get_cpuid(0x16, &eax, &ebx, &ecx, &edx))
        cycles_per_ms = (uint64_t)eax * 1000;
    if (!cycles_per_ms)
        cycles_per_ms =
            1000000; // Conservative virtual-machine
                     // fallback.
    epoch = timestamp();
}

uint64_t clock_ms (
    void
)
{
    return (timestamp() - epoch) / cycles_per_ms;
}
