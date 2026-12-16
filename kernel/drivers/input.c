#include "../include/input.h"
#include "../include/io.h"
#include "../include/keyboard.h"
#include "../include/process.h"

static unsigned key_count[256], button_count[3];

int input_key_held (
    uint8_t position
)
{
    return key_count[position] != 0;
}

unsigned input_modifiers (
    void
)
{
    return ((key_count[0x2A] || key_count[0x36])
                ? INPUT_SHIFT
                : 0) |
           ((key_count[0x1D] || key_count[0x9D])
                ? INPUT_CTRL
                : 0) |
           ((key_count[0x38] || key_count[0xB8]) ? INPUT_ALT
                                                 : 0) |
           ((key_count[0xDB] || key_count[0xDC])
                ? INPUT_SUPER
                : 0);
}

uint32_t input_buttons (
    void
)
{
    uint32_t buttons = 0;
    for (unsigned i = 0; i < 3; i++)
    {
        buttons |= (button_count[i] != 0) << i;
    }
    return buttons;
}

void input_key (
    input_source_t *source, uint8_t position, unsigned flags
)
{
    uint8_t *byte = &source->keys[position / 8];
    unsigned bit = 1U << (position % 8);
    int held = (*byte & bit) != 0;
    int down = (flags & INPUT_PRESS) != 0;
    unsigned *count = &key_count[position];
    int emit;
    if (held == down)
    {
        emit =
            held && (flags & INPUT_REPEAT) && *count == 1;
    }
    else if (down)
    {
        *byte |= bit;
        emit = (*count)++ == 0;
    }
    else
    {
        *byte &= ~bit;
        emit = --*count == 0;
    }
    if (emit)
    {
        keyboard_key_event(position & 0x7F,
                           position & 0x80,
                           input_modifiers(),
                           flags);
    }
}

void input_pointer (
    input_source_t *source, user_event_t event
)
{
    // PS/2 auxiliary packets can arrive during a polled
    // USB or I²C callback.
    uint64_t flags = interrupts_save();
    uint32_t previous = input_buttons();
    uint32_t buttons = event.buttons & 7;
    for (unsigned i = 0; i < 3; i++)
    {
        unsigned bit = 1U << i;
        if ((source->buttons ^ buttons) & bit)
        {
            if (buttons & bit)
            {
                button_count[i]++;
            }
            else
            {
                button_count[i]--;
            }
        }
    }
    source->buttons = buttons;
    event.buttons = input_buttons();
    event.modifiers = input_modifiers();
    if (previous != event.buttons || event.x || event.y ||
        event.wheel)
    {
        process_input_event(&event);
    }
    interrupts_restore(flags);
}

void input_release (
    input_source_t *source
)
{
    for (unsigned i = 0; i < sizeof(source->keys) * 8; i++)
    {
        if (source->keys[i / 8] & (1U << (i % 8)))
        {
            input_key(source, i, 0);
        }
    }
    input_pointer(source,
                  (user_event_t){.type = INPUT_POINTER,
                                 .flags =
                                     INPUT_POINTER_CANCEL});
}
