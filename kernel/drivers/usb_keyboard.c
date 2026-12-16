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
    [0x49] = EXTENDED | 0x52,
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

static uint8_t position (
    unsigned usage
)
{
    static const uint8_t modifiers[] = {
        0x1D, 0x2A, 0x38, 0xDB, 0x9D, 0x36, 0xB8, 0xDC};
    if (usage >= 0xE0 && usage <= 0xE7)
    {
        return modifiers[usage - 0xE0];
    }
    return usage < sizeof(key_positions)
               ? key_positions[usage]
               : 0;
}

void usb_keyboard_reset (
    usb_keyboard_t *keyboard
)
{
    input_release(&keyboard->source);
    keyboard->repeat = 0;
}

void usb_keyboard_usages (
    usb_keyboard_t *keyboard,
    const uint8_t usages[32],
    uint64_t now
)
{
    uint8_t keys[32] = {0};
    const unsigned first_modifier = 0xE0;
    for (unsigned usage = 0; usage < 256; usage++)
    {
        uint8_t key = position(usage);
        if (key &&
            (usages[usage / 8] & (1U << (usage % 8))))
        {
            keys[key / 8] |= 1U << (key % 8);
        }
    }
    for (unsigned usage = first_modifier;
         usage < first_modifier + 8;
         usage++)
    {
        uint8_t key = position(usage);
        input_key(&keyboard->source,
                  key,
                  keys[key / 8] & (1U << (key % 8))
                      ? INPUT_PRESS
                      : 0);
    }
    for (unsigned key = 1; key < 256; key++)
    {
        unsigned mask = 1U << (key % 8);
        int down = (keys[key / 8] & mask) != 0;
        if (down ==
            !!(keyboard->source.keys[key / 8] & mask))
        {
            continue;
        }
        input_key(&keyboard->source,
                  key,
                  down ? INPUT_PRESS : 0);
        if (!down && keyboard->repeat == key)
        {
            keyboard->repeat = 0;
        }
        if (down && key != position(CAPS_LOCK) &&
            key != position(ENTER) &&
            key != position(KEYPAD_ENTER))
        {
            keyboard->repeat = key;
            keyboard->repeat_at = now + 450;
        }
    }
}

void usb_keyboard_report (
    usb_keyboard_t *keyboard,
    const uint8_t report[8],
    uint64_t now
)
{
    uint8_t usages[32] = {[0xE0 / 8] = report[0]};
    for (unsigned i = 2; i < 8; i++)
    {
        unsigned usage = report[i];
        if (usage && usage < 4)
        {
            usb_keyboard_reset(keyboard);
            return;
        }
        usages[usage / 8] |= 1U << (usage % 8);
    }
    usb_keyboard_usages(keyboard, usages, now);
}

void usb_keyboard_repeat (
    usb_keyboard_t *keyboard, uint64_t now
)
{
    if (keyboard->repeat && now >= keyboard->repeat_at)
    {
        input_key(&keyboard->source,
                  keyboard->repeat,
                  INPUT_PRESS | INPUT_REPEAT);
        keyboard->repeat_at = now + 40;
    }
}
