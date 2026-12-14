#ifndef KERNOS_HID_KEYBOARD_H
#define KERNOS_HID_KEYBOARD_H

#include <stddef.h>
#include <stdint.h>

#define HID_KEYBOARD_REPORTS 8

typedef struct
{
    uint16_t offset, count;
    uint8_t slot, size, first, last, bitmap;
} hid_key_field_t;

typedef struct
{
    uint16_t bits;
    uint8_t id, keys[32];
} hid_key_report_t;

typedef struct
{
    hid_key_report_t reports[HID_KEYBOARD_REPORTS];
    hid_key_field_t fields[24];
    unsigned used, count;
} hid_keyboard_t;

int hid_keyboard_descriptor (hid_keyboard_t *layout,
                             const uint8_t *data,
                             size_t length,
                             size_t packet);
int hid_keyboard_decode (hid_keyboard_t *layout,
                         const uint8_t *data,
                         size_t length,
                         uint8_t keys[32]);

#endif
