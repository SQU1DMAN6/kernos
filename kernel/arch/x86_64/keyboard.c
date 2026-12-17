#include "../../include/keyboard.h"
#include "../../include/admin.h"
#include "../../include/clock.h"
#include "../../include/input.h"
#include "../../include/io.h"
#include "../../include/keyboard_map.h"
#include "../../include/process.h"
#include "../../include/shell.h"
#include "../../include/system.h"
#include "../../include/terminal.h"
#include "../../include/touchpad.h"
#include "../../include/xhci.h"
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

typedef struct
{
    uint8_t code, extended, modifiers, flags;
} key_event_t;

static scan_byte_t queue[QUEUE_CAPACITY];
static key_event_t key_events[QUEUE_CAPACITY];
static unsigned key_head, key_tail;
static unsigned head, tail;
static uint64_t drops, handled_drops;
static keyboard_stats_t stats;
static int has_tsc;

static input_source_t ps2_keys, ps2_mouse;
static int key_queue_lost;
static uint8_t held[256], mouse_packet[3];
static unsigned mouse_used;
static int ps2_pointer;
static unsigned polled_usb;
static int polled_legacy, checking_cancel, cancelled;
static unsigned pause_bytes;
static int caps_lock, extended;

static int controller_ready (
    void
)
{
    for (unsigned i = 0; i < 32768; i++)
    {
        if (!(read_port(STATUS_PORT) & INPUT_FULL))
        {
            return 1;
        }
    }
    return 0;
}

static int controller_command (
    uint8_t command
)
{
    if (!controller_ready())
    {
        return 0;
    }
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
        {
            continue;
        }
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
    {
        return 0;
    }

    for (unsigned i = 0;
         i < 32 && (read_port(STATUS_PORT) & OUTPUT_FULL);
         i++)
    {
        (void)read_port(DATA_PORT);
    }

    uint8_t config;
    if (!controller_command(0x20) ||
        !controller_read(&config) ||
        !controller_command(0x60) || !controller_ready())
    {
        return 0;
    }

    // Enable IRQ1 and translation from set 2 to set 1.
    write_port(DATA_PORT, (config | 0x41) & ~0x10);
    return controller_command(0xAE);
}

static int mouse_enable_reports (
    void
)
{
    if (!controller_command(0xD4) || !controller_ready())
    {
        return 0;
    }
    write_port(DATA_PORT, 0xF4);
    for (unsigned i = 0; i < 32768; i++)
    {
        uint8_t status = read_port(STATUS_PORT);
        if ((status &
             (OUTPUT_FULL | AUX_DATA | DATA_ERROR)) ==
            (OUTPUT_FULL | AUX_DATA))
        {
            return read_port(DATA_PORT) == 0xFA;
        }
    }
    return 0;
}

int ps2_pointer_init (
    void
)
{
    uint8_t config;
    if (!controller_command(0xAD))
    {
        return 0;
    }
    for (unsigned i = 0;
         i < 32 && (read_port(STATUS_PORT) & OUTPUT_FULL);
         i++)
    {
        (void)read_port(DATA_PORT);
    }
    if (controller_command(0xA8) &&
        controller_command(0x20) &&
        controller_read(&config) && !(config & 0x20) &&
        mouse_enable_reports() &&
        controller_command(0x60) && controller_ready())
    {
        write_port(DATA_PORT, config | 2);
        ps2_pointer = 1;
    }
    if (!ps2_pointer)
    {
        controller_command(0xA7);
    }
    controller_command(0xAE);
    return ps2_pointer;
}

static void ps2_pointer_byte (
    uint8_t byte
)
{
    if (!mouse_used && !(byte & 8))
    {
        return;
    }
    mouse_packet[mouse_used++] = byte;
    if (mouse_used != sizeof(mouse_packet))
    {
        return;
    }
    mouse_used = 0;
    unsigned header = mouse_packet[0];
    user_event_t event = {.type = INPUT_POINTER,
                          .x = (int)mouse_packet[1] -
                               ((header & 0x10) ? 256 : 0),
                          .y = ((header & 0x20) ? 256 : 0) -
                               (int)mouse_packet[2],
                          .buttons = header & 7};
    if (header & 0xC0)
    {
        event.x = event.y = 0;
    }
    input_pointer(&ps2_mouse, event);
}

static uint64_t read_cycles (
    void
)
{
    uint32_t low, high;
    if (!has_tsc)
    {
        return 0;
    }
    __asm__ volatile("lfence; rdtsc; lfence"
                     : "=a"(low), "=d"(high)::"memory");
    return ((uint64_t)high << 32) | low;
}

static void drain_controller (
    void
)
{
    for (unsigned i = 0; i < 32; i++)
    {
        uint8_t status = read_port(STATUS_PORT);
        if (!(status & OUTPUT_FULL) || status == 0xFF)
        {
            return;
        }

        uint8_t code = read_port(DATA_PORT);
        if (status & AUX_DATA)
        {
            if (ps2_pointer && !(status & DATA_ERROR))
            {
                ps2_pointer_byte(code);
            }
            else
            {
                mouse_used = 0;
                input_pointer(&ps2_mouse,
                              (user_event_t){
                                  .type = INPUT_POINTER});
            }
            continue;
        }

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

void keyboard_irq (
    void
)
{
    drain_controller();
}

void keyboard_poll (
    void
)
{
    static uint64_t next_poll;
    uint64_t now = clock_ms();
    if (now < next_poll)
    {
        return;
    }

    next_poll = now + 1;

    // IRQ1 and the poller read the same output buffer.
    uint64_t flags = interrupts_save();
    drain_controller();
    interrupts_restore(flags);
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

static unsigned key_value (
    uint8_t code, int is_extended, int shifted
)
{
    if (is_extended)
    {
        switch (code)
        {
        case 0x4B:
            return TERM_KEY_LEFT;
        case 0x4D:
            return TERM_KEY_RIGHT;
        case 0x48:
            return TERM_KEY_UP;
        case 0x50:
            return TERM_KEY_DOWN;
        case 0x47:
            return TERM_KEY_HOME;
        case 0x4F:
            return TERM_KEY_END;
        case 0x53:
            return TERM_KEY_DELETE;
        case 0x49:
            return TERM_KEY_PAGE_UP;
        case 0x51:
            return TERM_KEY_PAGE_DOWN;
        case 0x1C:
            return '\n';
        default:
            return 0;
        }
    }
    switch (code)
    {
    case 0x01:
        return 27;
    case 0x0E:
        return '\b';
    case 0x0F:
        return '\t';
    case 0x1C:
        return '\n';
    }
    unsigned char character = shifted
                                  ? keyboard_shift_map[code]
                                  : keyboard_map[code];
    if (caps_lock && character >= 'a' && character <= 'z')
    {
        character -= 'a' - 'A';
    }
    else if (caps_lock && character >= 'A' &&
             character <= 'Z')
    {
        character += 'a' - 'A';
    }
    return character;
}

static int scroll_key (
    unsigned key, int shifted, int control
)
{
    if ((!shifted && !control) ||
        (key != TERM_KEY_UP && key != TERM_KEY_DOWN))
    {
        return 0;
    }

    terminal_state_t display;
    int lines = 1;
    if (shifted && control &&
        !sys_terminal_get_state(&display))
    {
        lines = display.rows;
    }
    sys_terminal_scroll(key == TERM_KEY_UP ? lines
                                           : -lines);
    return 1;
}

static unsigned word_key (
    unsigned key
)
{
    switch (key)
    {
    case TERM_KEY_LEFT:
        return TERM_KEY_WORD_LEFT;
    case TERM_KEY_RIGHT:
        return TERM_KEY_WORD_RIGHT;
    case TERM_KEY_DELETE:
        return TERM_KEY_WORD_DELETE;
    case '\b':
        return TERM_KEY_WORD_BACKSPACE;
    default:
        return 0;
    }
}

static void apply_key (
    uint8_t code, int is_extended, int shifted, int control
)
{
    if (!is_extended && code == 0x3A)
    {
        caps_lock = !caps_lock;
        return;
    }

    unsigned key = key_value(code, is_extended, shifted);
    if (admin_capture_key(control ? 0 : key))
    {
        return;
    }
    if (checking_cancel)
    {
        cancelled |= key == 27;
        scroll_key(key, shifted, control);
        return;
    }
    if (terminal_capture_key(control ? word_key(key) : key))
    {
        return;
    }
    if (process_input_key(control ? 0 : key))
    {
        return;
    }
    if (key == 27)
    {
        sys_terminal_scroll(0);
        return;
    }
    if (scroll_key(key, shifted, control))
    {
        return;
    }

    switch (key)
    {
    case TERM_KEY_UP:
        shell_history_move(-1);
        return;
    case TERM_KEY_DOWN:
        shell_history_move(1);
        return;
    case '\n':
        execute_command();
        return;
    default:
        terminal_input_key(control ? word_key(key) : key);
        return;
    }
}

void keyboard_key_event (
    uint8_t code,
    int is_extended,
    unsigned modifiers,
    unsigned flags
)
{
    if (code >= 128)
    {
        return;
    }
    if (key_head - key_tail == QUEUE_CAPACITY)
    {
        stats.dropped++;
        key_tail = key_head;
        key_queue_lost = 1;
    }
    key_events[key_head++ % QUEUE_CAPACITY] = (key_event_t){
        code, is_extended != 0, modifiers, flags};
}

static void handle_scan_byte (
    uint8_t code
)
{
    if (pause_bytes)
    {
        pause_bytes--;
        return;
    }
    if (code == 0xE1)
    {
        pause_bytes = 5;
        extended = 0;
        return;
    }
    if (code == 0xE0)
    {
        extended = 1;
        return;
    }

    int is_extended = extended;
    extended = 0;
    int pressed = !(code & 0x80);
    code &= 0x7F;
    unsigned index = code + (is_extended ? 128 : 0);
    unsigned flags = pressed ? INPUT_PRESS : 0;
    if (pressed && held[index])
    {
        if (code == 0x3A && !is_extended)
        {
            return;
        }
        flags |= INPUT_REPEAT;
    }
    held[index] = pressed;
    input_key(&ps2_keys, index, flags);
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
        pause_bytes = 0;
        extended = 0;
        for (unsigned i = 0; i < sizeof(held); i++)
        {
            held[i] = 0;
        }
        input_release(&ps2_keys);
    }

    for (unsigned i = 0; i < 64; i++)
    {
        unsigned index =
            __atomic_load_n(&tail, __ATOMIC_RELAXED);
        if (index ==
            __atomic_load_n(&head, __ATOMIC_ACQUIRE))
        {
            break;
        }

        scan_byte_t *slot = &queue[index % QUEUE_CAPACITY];
        scan_byte_t event = *slot;
        if (admin_capturing())
        {
            *slot = (scan_byte_t){0};
        }
        __atomic_store_n(&tail,
                         index + 1,
                         __ATOMIC_RELEASE);
        uint64_t elapsed = read_cycles() - event.received;
        stats.processed++;
        stats.total_cycles += elapsed;
        if (elapsed > stats.longest_cycles)
        {
            stats.longest_cycles = elapsed;
        }
        handle_scan_byte(event.code);
    }

    if (key_queue_lost)
    {
        // The shared staging queue lost events. Replay only
        // into the raw event stream, never into the CLI.
        key_queue_lost = 0;
        key_tail = key_head;
        process_input_event(&(user_event_t){
            .type = INPUT_RESET});
        unsigned modifiers = input_modifiers();
        for (unsigned i = 0; i < 256; i++)
        {
            if (input_key_held(i))
            {
                process_input_event(&(user_event_t){
                    .type = INPUT_KEY,
                    .code = (i & 0x7F) | ((i & 0x80) << 1),
                    .flags = INPUT_PRESS | INPUT_REPEAT,
                    .modifiers = modifiers});
            }
        }
        process_input_event(&(user_event_t){
            .type = INPUT_POINTER,
            .buttons = input_buttons()});
    }

    while (key_head != key_tail)
    {
        key_event_t *slot =
            &key_events[key_tail++ % QUEUE_CAPACITY];
        key_event_t key = *slot;
        if (admin_capturing())
        {
            *slot = (key_event_t){0};
        }
        unsigned code =
            key.code | (key.extended ? 0x100U : 0);
        if (admin_attention_key(code,
                                key.modifiers,
                                key.flags))
        {
            continue;
        }
        process_input_event(&(user_event_t){
            .type = INPUT_KEY,
            .code = code,
            .modifiers = key.modifiers,
            .flags = key.flags});
        if (key.flags & INPUT_PRESS)
        {
            apply_key(key.code,
                      key.extended,
                      key.modifiers & INPUT_SHIFT,
                      key.modifiers & INPUT_CTRL);
        }
    }
}

void keyboard_set_polling (
    int legacy, unsigned usb_hosts
)
{
    polled_legacy = legacy;
    polled_usb = usb_hosts;
}

int keyboard_poll_sources (
    void
)
{
    if (polled_usb)
    {
        polled_usb = xhci_poll();
    }
    if (polled_legacy)
    {
        keyboard_poll();
    }
    touchpad_poll();
    return polled_legacy || polled_usb;
}

int keyboard_check_cancel (
    void
)
{
    checking_cancel = 1;
    cancelled = 0;
    keyboard_poll_sources();
    keyboard_process();
    checking_cancel = 0;
    return cancelled;
}

keyboard_stats_t keyboard_stats (
    void
)
{
    return stats;
}
