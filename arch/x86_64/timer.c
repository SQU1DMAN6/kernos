#include "../../include/timer.h"
#include "../../include/clock.h"
#include "../../include/io.h"
#include "../../include/paging.h"
#include "../../include/pic.h"
#include "../../include/serial.h"
#include <cpuid.h>

volatile uint64_t timer_ticks = 0;

void timer_handler_main (
    void
)
{
    timer_ticks++;
}

static void timer_init (
    void
)
{
    unsigned int divisor = 1193180 / 100;

    write_port(0x43, 0x36);

    write_port(0x40, divisor & 0xFF);
    write_port(0x40, (divisor >> 8) & 0xFF);
}

#define APIC_BASE_MSR 0x1B
#define APIC_GLOBAL_ENABLE (1ULL << 11)
#define APIC_X2_MODE (1ULL << 10)
#define APIC_SPURIOUS 0xF0
#define APIC_EOI 0xB0
#define APIC_LVT_TIMER 0x320
#define APIC_LVT_LINT0 0x350
#define APIC_TIMER_INITIAL 0x380
#define APIC_TIMER_CURRENT 0x390
#define APIC_TIMER_DIVIDE 0x3E0
#define APIC_MASK (1U << 16)

static volatile uint32_t *apic_mmio;
static int x2apic, local_timer, usable;

static uint64_t read_msr (
    unsigned index
)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr"
                     : "=a"(low), "=d"(high)
                     : "c"(index));
    return ((uint64_t)high << 32) | low;
}

static void write_msr (
    unsigned index, uint64_t value
)
{
    __asm__ volatile("wrmsr" ::"c"(index),
                     "a"((uint32_t)value),
                     "d"((uint32_t)(value >> 32))
                     : "memory");
}

static unsigned apic_read (
    unsigned reg
)
{
    return x2apic ? (uint32_t)read_msr(0x800 + reg / 16)
                  : apic_mmio[reg / 4];
}

static void apic_write (
    unsigned reg, uint32_t value
)
{
    if (x2apic)
    {
        write_msr(0x800 + reg / 16, value);
    }
    else
    {
        apic_mmio[reg / 4] = value;
    }
}

static int local_start (
    void
)
{
    unsigned eax, ebx, ecx, edx;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) ||
        !(edx & (1U << 9)))
    {
        return 0;
    }
    uint64_t base = read_msr(APIC_BASE_MSR);
    x2apic = (base & APIC_X2_MODE) != 0;
    if (!x2apic)
    {
        apic_mmio =
            vm_map_physical(base & 0x0000FFFFFFFFF000ULL,
                            PAGE_SIZE,
                            VM_DEVICE);
        if (!apic_mmio)
        {
            return 0;
        }
    }
    if (!(base & APIC_GLOBAL_ENABLE))
    {
        write_msr(APIC_BASE_MSR, base | APIC_GLOBAL_ENABLE);
    }

    apic_write(APIC_SPURIOUS,
               (apic_read(APIC_SPURIOUS) & ~0xFFU) | 0x1FF);
    // Retain virtual-wire delivery for the legacy PIC.
    apic_write(APIC_LVT_LINT0, 7U << 8);
    apic_write(APIC_LVT_TIMER,
               APIC_MASK | LOCAL_TIMER_VECTOR);
    apic_write(APIC_TIMER_DIVIDE, 3); // Divide by 16.
    apic_write(APIC_TIMER_INITIAL, UINT32_MAX);
    uint64_t start = clock_ms();
    while (clock_ms() - start < 10)
    {
        __asm__ volatile("pause");
    }
    unsigned elapsed =
        UINT32_MAX - apic_read(APIC_TIMER_CURRENT);
    if (!elapsed)
    {
        return 0;
    }

    local_timer = 1;
    apic_write(APIC_LVT_TIMER,
               (1U << 17) | LOCAL_TIMER_VECTOR);
    apic_write(APIC_TIMER_INITIAL, elapsed);
    return 1;
}

static int test_timer (
    void
)
{
    uint64_t start = clock_ms();
    uint64_t ticks = timer_ticks;
    __asm__ volatile("sti" ::: "memory");
    while (timer_ticks == ticks && clock_ms() - start < 120)
    {
        __asm__ volatile("pause");
    }
    __asm__ volatile("cli" ::: "memory");
    return timer_ticks != ticks;
}

void timer_start (
    void
)
{
    clock_init();
    if (local_start() && test_timer())
    {
        usable = 1;
        serial_write_string("[ TIMER ] Local APIC ready\n");
        return;
    }
    if (local_timer)
    {
        apic_write(APIC_LVT_TIMER,
                   APIC_MASK | LOCAL_TIMER_VECTOR);
        local_timer = 0;
    }
    timer_init();
    pic_unmask(0);
    usable = test_timer();
    serial_write_string(
        usable ? "[ TIMER ] PIT ready\n"
               : "[ TIMER ] No scheduling interrupt\n"
    );
}

int timer_preemptive (
    void
)
{
    return usable;
}

void timer_local_interrupt (
    void
)
{
    if (local_timer)
    {
        timer_handler_main();
        apic_write(APIC_EOI, 0);
    }
}
