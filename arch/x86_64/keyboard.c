#include "../../include/keyboard.h"
#include "../../include/io.h"
#include "../../include/keyboard_map.h"
#include "../../include/shell.h"
#include "../../include/string.h"
#include "../../include/terminal.h"
#include <cpuid.h>

#define DATA_PORT 0x60
#define STATUS_PORT 0x64
#define OUTPUT_FULL 0x01
#define INPUT_FULL 0x02
#define AUX_DATA 0x20
#define DATA_ERROR 0xC0
#define QUEUE_CAPACITY 256U

typedef struct
{
    uint64_t received;
    uint8_t code;
} scan_byte_t;

static scan_byte_t queue[QUEUE_CAPACITY];
static unsigned head, tail;
static uint64_t drops, handled_drops;
static keyboard_stats_t stats;
static int has_tsc;

static unsigned shifts;
static unsigned pause_bytes;
static int caps_lock, caps_down, extended;

static int controller_ready (
    void
)
{
    for (unsigned i = 0; i < 32768; i++)
    {
        if (!(read_port(STATUS_PORT) & INPUT_FULL))
            return 1;
    }
    return 0;
}

static int controller_command (
    uint8_t command
)
{
    if (!controller_ready())
        return 0;
    write_port(STATUS_PORT, command);
    return 1;
}

static int controller_read (
    uint8_t *value
)
{
    for (unsigned i = 0; i < 32768; i++)
    {
        uint8_t status = read_port(STATUS_PORT);
        if (!(status & OUTPUT_FULL))
            continue;
        uint8_t data = read_port(DATA_PORT);
        if (!(status & (AUX_DATA | DATA_ERROR)))
        {
            *value = data;
            return 1;
        }
    }
    return 0;
}

int keyboard_init (
    void
)
{
    unsigned eax, ebx, ecx, edx;
    has_tsc = __get_cpuid(1, &eax, &ebx, &ecx, &edx) &&
              (edx & (1U << 4));
    if (read_port(STATUS_PORT) == 0xFF ||
        !controller_command(0xAD))
        return 0;

    for (unsigned i = 0;
         i < 32 && (read_port(STATUS_PORT) & OUTPUT_FULL);
         i++)
        (void)read_port(DATA_PORT);

    uint8_t config;
    if (!controller_command(0x20) ||
        !controller_read(&config) ||
        !controller_command(0x60) || !controller_ready())
        return 0;

    // Enable IRQ1 and translation from set 2 to set 1.
    write_port(DATA_PORT, (config | 0x41) & ~0x10);
    return controller_command(0xAE);
}

static uint64_t read_cycles (
    void
)
{
    uint32_t low, high;
    if (!has_tsc)
        return 0;
    __asm__ volatile("lfence; rdtsc; lfence"
                     : "=a"(low), "=d"(high)::"memory");
    return ((uint64_t)high << 32) | low;
}

void keyboard_irq (
    void
)
{
    for (unsigned i = 0; i < 32; i++)
    {
        uint8_t status = read_port(STATUS_PORT);
        if (!(status & OUTPUT_FULL) || status == 0xFF)
            return;

        uint8_t code = read_port(DATA_PORT);
        if (status & AUX_DATA)
            continue;

        unsigned write_index =
            __atomic_load_n(&head, __ATOMIC_RELAXED);
        unsigned read_index =
            __atomic_load_n(&tail, __ATOMIC_ACQUIRE);
        if ((status & DATA_ERROR) ||
            write_index - read_index == QUEUE_CAPACITY)
        {
            __atomic_add_fetch(&drops, 1, __ATOMIC_RELAXED);
            continue;
        }

        queue[write_index % QUEUE_CAPACITY] =
            (scan_byte_t){read_cycles(), code};
        __atomic_store_n(&head,
                         write_index + 1,
                         __ATOMIC_RELEASE);
    }
}

int keyboard_pending (
    void
)
{
    return __atomic_load_n(&head, __ATOMIC_ACQUIRE) !=
               __atomic_load_n(&tail, __ATOMIC_RELAXED) ||
           __atomic_load_n(&drops, __ATOMIC_RELAXED) !=
               handled_drops;
}

static int handle_scan_byte (
    uint8_t code
)
{
    if (pause_bytes)
    {
        pause_bytes--;
        return 0;
    }
    if (code == 0xE1)
    {
        pause_bytes = 5;
        extended = 0;
        return 0;
    }
    if (code == 0xE0)
    {
        extended = 1;
        return 0;
    }

    if (extended)
    {
        extended = 0;
        switch (code)
        {
        case 0x4B:
            if (input_cursor)
                input_cursor--;
            return 1;
        case 0x4D:
            if (input_cursor < input_length)
                input_cursor++;
            return 1;
        case 0x48:
            return shell_history_move(-1);
        case 0x50:
            return shell_history_move(1);
        case 0x47:
            input_cursor = 0;
            return 1;
        case 0x4F:
            input_cursor = input_length;
            return 1;
        case 0x53:
            term_del();
            return 1;
        case 0x1C: // Keypad Enter
            break;
        default:
            return 0;
        }
    }

    int released = (code & 0x80) != 0;
    code &= 0x7F;
    if (code == 0x2A || code == 0x36)
    {
        unsigned mask = code == 0x2A ? 1 : 2;
        if (released)
            shifts &= ~mask;
        else
            shifts |= mask;
        return 0;
    }

    if (code == 0x3A)
    {
        if (!released && !caps_down)
            caps_lock = !caps_lock;
        caps_down = !released;
        return 0;
    }

    if (released)
        return 0;
    if (code == 0x1C)
    {
        execute_command();
        return 0;
    }

    if (code == 0x0E)
    {
        term_backspace();
        return 1;
    }

    char character = shifts ? keyboard_shift_map[code]
                            : keyboard_map[code];
    if (caps_lock && character >= 'a' && character <= 'z')
        character -= 'a' - 'A';
    else if (caps_lock && character >= 'A' &&
             character <= 'Z')
        character += 'a' - 'A';

    if (!character || input_length == INPUT_BUFFER_SIZE - 1)
        return 0;

    memmove(input_buffer + input_cursor + 1,
            input_buffer + input_cursor,
            input_length - input_cursor + 1);
    input_buffer[input_cursor++] = character;
    input_length++;
    return 1;
}

void keyboard_process (
    void
)
{
    if (__atomic_load_n(&drops, __ATOMIC_RELAXED) !=
        handled_drops)
    {
        uint64_t flags = interrupts_save();
        uint64_t latest =
            __atomic_load_n(&drops, __ATOMIC_RELAXED);
        unsigned write_index =
            __atomic_load_n(&head, __ATOMIC_RELAXED);
        unsigned read_index =
            __atomic_load_n(&tail, __ATOMIC_RELAXED);
        stats.dropped += (latest - handled_drops) +
                         (write_index - read_index);
        handled_drops = latest;
        __atomic_store_n(&tail,
                         write_index,
                         __ATOMIC_RELEASE);
        interrupts_restore(flags);
        shifts = pause_bytes = 0;
        caps_down = extended = 0;
    }

    int changed = 0;
    for (unsigned i = 0; i < 64; i++)
    {
        unsigned index =
            __atomic_load_n(&tail, __ATOMIC_RELAXED);
        if (index ==
            __atomic_load_n(&head, __ATOMIC_ACQUIRE))
            break;

        scan_byte_t event = queue[index % QUEUE_CAPACITY];
        __atomic_store_n(&tail,
                         index + 1,
                         __ATOMIC_RELEASE);
        uint64_t elapsed = read_cycles() - event.received;
        stats.processed++;
        stats.total_cycles += elapsed;
        if (elapsed > stats.longest_cycles)
            stats.longest_cycles = elapsed;
        changed |= handle_scan_byte(event.code);
    }

    if (changed)
        redraw_input_line();
}

keyboard_stats_t keyboard_stats (
    void
)
{
    return stats;
}
