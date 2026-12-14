#ifndef KERNOS_LOGITECH_DJ_H
#define KERNOS_LOGITECH_DJ_H

#include "usb_keyboard.h"
#include <stddef.h>

typedef struct
{
    struct
    {
        usb_keyboard_t keyboard;
        input_source_t pointer;
        uint8_t reports;
    } devices[6];
    int selected;
} logitech_dj_t;

enum
{
    DJ_IGNORED,
    DJ_NOTIFICATION,
    DJ_KEY,
    DJ_POINTER
};

int logitech_dj_descriptor (const uint8_t *data,
                            size_t length);
int logitech_dj_report (logitech_dj_t *dj,
                        const uint8_t *data,
                        size_t length,
                        uint64_t now,
                        user_event_t *pointer);
void logitech_dj_reset (logitech_dj_t *dj);
void logitech_dj_repeat (logitech_dj_t *dj, uint64_t now);

#endif
