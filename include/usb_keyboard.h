#ifndef USB_KEYBOARD_H
#define USB_KEYBOARD_H

#include <stdint.h>

typedef struct
{
    uint8_t modifiers;
    uint8_t keys[6];
    uint8_t repeat;
    uint64_t repeat_at;
} usb_keyboard_t;

void usb_keyboard_report (usb_keyboard_t *keyboard,
                          const uint8_t report[8],
                          uint64_t now);
void usb_keyboard_repeat (usb_keyboard_t *keyboard,
                          uint64_t now);

#endif
