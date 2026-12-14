#include "../../include/clock.h"
#include "../../include/acpi.h"
#include "../../include/disk_endian.h"
#include "../../include/io.h"
#include "../../include/serial.h"

#include <cpuid.h>
#include <stdint.h>

#define PIT_CHANNEL2 0x42
#define PIT_CONTROL 0x43
#define PC_SPEAKER 0x61
#define CALIBRATION_LIMIT 250000000ULL

#define PM_TIMER_HZ 3579545ULL
#define FADT_PM_TIMER 76
#define FADT_PM_TIMER_LENGTH 91
#define FADT_FLAGS 112
#define FADT_X_PM_TIMER 208
#define FADT_32BIT_TIMER (1U << 8)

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

static uint64_t calibrate_acpi_pm (
    void
)
{
    const acpi_table_t *table = acpi_find("FACP");
    if (!table || table->length < FADT_FLAGS + 4)
    {
        return 0;
    }
    const uint8_t *fadt = (const uint8_t *)table;
    uint64_t port = 0;
    if (table->length >= FADT_X_PM_TIMER + 12)
    {
        const uint8_t *gas = fadt + FADT_X_PM_TIMER;
        // System I/O GAS with bit offset zero and optional
        // 32-bit access size.
        if (gas[0] == 1 && !gas[2] &&
            (!gas[3] || gas[3] == 3))
        {
            port = le64(gas + 4);
        }
    }
    if (!port && fadt[FADT_PM_TIMER_LENGTH] == 4)
    {
        port = le32(fadt + FADT_PM_TIMER);
    }
    if (!port || port > UINT16_MAX - 3)
    {
        return 0;
    }

    uint32_t mask =
        le32(fadt + FADT_FLAGS) & FADT_32BIT_TIMER
            ? UINT32_MAX
            : 0xFFFFFF;
    uint64_t start = timestamp();
    uint32_t first = read_port32(port);
    uint64_t cycles;
    do
    {
        uint32_t ticks = (read_port32(port) - first) & mask;
        cycles = timestamp() - start;
        if (ticks >= PM_TIMER_HZ / 100)
        {
            return cycles * PM_TIMER_HZ / ticks / 1000;
        }
    } while (cycles < CALIBRATION_LIMIT);
    return 0;
}

static uint64_t calibrate_pit (
    void
)
{
    const unsigned count = 11932; // Approximately 10 ms.
    uint8_t old = read_port(PC_SPEAKER);
    if (old == 0xFF)
    {
        return 0;
    }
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
    while (timestamp() - start < CALIBRATION_LIMIT)
    {
        if (!(read_port(PC_SPEAKER) & 0x20))
        {
            observed_low = 1;
        }
        else if (observed_low)
        {
            elapsed = timestamp() - start;
            break;
        }
    }
    write_port(PC_SPEAKER, old);
    return elapsed / 10;
}

void clock_init (
    void
)
{
    if (cycles_per_ms)
    {
        return;
    }

    unsigned eax, ebx, ecx, edx;
    const char *source = "CPUID TSC";
    if (__get_cpuid_count(
            0x15, 0, &eax, &ebx, &ecx, &edx
        ) &&
        eax && ebx && ecx)
    {
        cycles_per_ms = (uint64_t)ecx * ebx / eax / 1000;
    }
    if (!cycles_per_ms)
    {
        source = "ACPI PM timer";
        cycles_per_ms = calibrate_acpi_pm();
    }
    if (!cycles_per_ms)
    {
        source = "PIT";
        cycles_per_ms = calibrate_pit();
    }
    if (!cycles_per_ms &&
        __get_cpuid(0x16, &eax, &ebx, &ecx, &edx))
    {
        source = "CPUID base frequency";
        cycles_per_ms = (uint64_t)eax * 1000;
    }
    if (!cycles_per_ms)
    {
        source = "estimated frequency";
        cycles_per_ms = 1000000;
    }
    epoch = timestamp();
    serial_write_string("[ CLOCK ] TSC cycles/ms ");
    serial_write_hex64(cycles_per_ms);
    serial_write_string(" from ");
    serial_write_string(source);
    serial_write_char('\n');
}

uint64_t clock_ms (
    void
)
{
    return cycles_per_ms
               ? (timestamp() - epoch) / cycles_per_ms
               : 0;
}
