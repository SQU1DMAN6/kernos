#include "../include/usb_keyboard.h"
#include "../include/keyboard.h"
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

static void key_press (
    const usb_keyboard_t *keyboard, uint8_t usage
)
{
    uint8_t key = usage < sizeof(key_positions)
                      ? key_positions[usage]
                      : 0;
    if (key)
        keyboard_key_press(key & 0x7F,
                           key & EXTENDED,
                           keyboard->modifiers & 0x22,
                           keyboard->modifiers & 0x11);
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
            keyboard->repeat = 0;
            return;
        }
    }

    keyboard->modifiers = report[0];
    if (!contains(report + 2, keyboard->repeat))
        keyboard->repeat = 0;
    for (unsigned i = 2; i < 8; i++)
    {
        uint8_t usage = report[i];
        if (!usage || contains(keyboard->keys, usage))
            continue;
        key_press(keyboard, usage);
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
        key_press(keyboard, keyboard->repeat);
        keyboard->repeat_at = now + 40;
    }
}
