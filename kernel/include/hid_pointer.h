#ifndef KERNOS_HID_POINTER_H
#define KERNOS_HID_POINTER_H

#include "process_api.h"
#include <stddef.h>

typedef struct
{
    uint16_t offset;
    uint8_t width;
    uint8_t signed_value;
} hid_pointer_field_t;

typedef struct
{
    hid_pointer_field_t x, y, wheel, button[3];
    uint16_t bits;
    uint8_t id;
} hid_pointer_t;

int hid_pointer_descriptor (hid_pointer_t *layout,
                            const uint8_t *descriptor,
                            size_t length);
int hid_pointer_report (const hid_pointer_t *layout,
                        const uint8_t *data,
                        size_t length,
                        user_event_t *event);

#endif
