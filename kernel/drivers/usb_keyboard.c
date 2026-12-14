#include "../include/usb_keyboard.h"
#include "../include/keyboard.h"
#include "../include/process.h"
#include "../include/string.h"

#define EXTENDED 0x80
#define CAPS_LOCK 0x39
#define ENTER 0x28
#define KEYPAD_ENTER 0x58

// USB Keyboard/Keypad usages mapped to the existing Set 1
// key positions.
static const uint8_t key_positions[0x65] = {
    [0x04] = 0x1E,
    0x30,
    0x2E,
    0x20,
    0x12,
    0x21,
    0x22,
    0x23,
    0x17,
    0x24,
    0x25,
    0x26,
    0x32,
    0x31,
    0x18,
    0x19,
    0x10,
    0x13,
    0x1F,
    0x14,
    0x16,
    0x2F,
    0x11,
    0x2D,
    0x15,
    0x2C,
    [0x1E] = 0x02,
    0x03,
    0x04,
    0x05,
    0x06,
    0x07,
    0x08,
    0x09,
    0x0A,
    0x0B,
    [0x28] = 0x1C,
    0x01,
    0x0E,
    0x0F,
    0x39,
    0x0C,
    0x0D,
    0x1A,
    0x1B,
    0x2B,
    0x2B,
    0x27,
    0x28,
    0x29,
    0x33,
    0x34,
    0x35,
    0x3A,
    [0x3A] = 0x3B,
    0x3C,
    0x3D,
    0x3E,
    0x3F,
    0x40,
    0x41,
    0x42,
    0x43,
    0x44,
    0x57,
    0x58,
    [0x4A] = EXTENDED | 0x47,
    [0x4B] = EXTENDED | 0x49,
    [0x4C] = EXTENDED | 0x53,
    EXTENDED | 0x4F,
    [0x4E] = EXTENDED | 0x51,
    [0x4F] = EXTENDED | 0x4D,
    EXTENDED | 0x4B,
    EXTENDED | 0x50,
    EXTENDED | 0x48,
    [0x54] = 0x35,
    0x37,
    0x4A,
    0x4E,
    0x1C,
    [0x59] = 0x02,
    0x03,
    0x04,
    0x05,
    0x06,
    0x07,
    0x08,
    0x09,
    0x0A,
    0x0B,
    0x34,
    [0x64] = 0x2B,
};

static void emit_key (
    const usb_keyboard_t *keyboard,
    uint8_t key,
    unsigned flags
)
{
    if (key)
    {
        unsigned mods = keyboard->modifiers;
        keyboard_key_event(
            key & 0x7F,
            key & EXTENDED,
            ((mods & 0x22) ? INPUT_SHIFT : 0) |
                ((mods & 0x11) ? INPUT_CTRL : 0) |
                ((mods & 0x44) ? INPUT_ALT : 0) |
                ((mods & 0x88) ? INPUT_SUPER : 0),
            flags
        );
    }
}

static void emit_usage (
    const usb_keyboard_t *keyboard,
    uint8_t usage,
    unsigned flags
)
{
    if (usage < sizeof(key_positions))
    {
        emit_key(keyboard, key_positions[usage], flags);
    }
}

static int contains (
    const uint8_t *keys, uint8_t usage
)
{
    for (unsigned i = 0; i < 6; i++)
    {
        if (keys[i] == usage)
            return 1;
    }
    return 0;
}

void usb_keyboard_report (
    usb_keyboard_t *keyboard,
    const uint8_t report[8],
    uint64_t now
)
{
    for (unsigned i = 2; i < 8; i++)
    {
        if (report[i] > 0 && report[i] < 4)
        {
            *keyboard = (usb_keyboard_t){0};
            process_input_event(&(user_event_t){
                .type = INPUT_RESET});
            return;
        }
    }

    unsigned changed = keyboard->modifiers ^ report[0];
    keyboard->modifiers = report[0];
    static const uint8_t modifier_keys[] = {0x1D,
                                            0x2A,
                                            0x38,
                                            EXTENDED | 0x5B,
                                            EXTENDED | 0x1D,
                                            0x36,
                                            EXTENDED | 0x38,
                                            EXTENDED |
                                                0x5C};
    for (unsigned i = 0; i < sizeof(modifier_keys); i++)
    {
        unsigned bit = 1U << i;
        if (changed & bit)
        {
            emit_key(keyboard,
                     modifier_keys[i],
                     (report[0] & bit) ? INPUT_PRESS : 0);
        }
    }
    for (unsigned i = 0; i < sizeof(keyboard->keys); i++)
    {
        uint8_t usage = keyboard->keys[i];
        if (usage && !contains(report + 2, usage))
        {
            emit_usage(keyboard, usage, 0);
        }
    }
    if (!contains(report + 2, keyboard->repeat))
        keyboard->repeat = 0;
    for (unsigned i = 2; i < 8; i++)
    {
        uint8_t usage = report[i];
        if (!usage || contains(keyboard->keys, usage))
            continue;
        emit_usage(keyboard, usage, INPUT_PRESS);
        if (usage < sizeof(key_positions) &&
            key_positions[usage] && usage != CAPS_LOCK &&
            usage != ENTER && usage != KEYPAD_ENTER)
        {
            keyboard->repeat = usage;
            keyboard->repeat_at = now + 450;
        }
    }
    memcpy(keyboard->keys,
           report + 2,
           sizeof(keyboard->keys));
}

void usb_keyboard_repeat (
    usb_keyboard_t *keyboard, uint64_t now
)
{
    if (keyboard->repeat && now >= keyboard->repeat_at)
    {
        emit_usage(keyboard,
                   keyboard->repeat,
                   INPUT_PRESS | INPUT_REPEAT);
        keyboard->repeat_at = now + 40;
    }
}
