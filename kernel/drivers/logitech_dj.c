#include "../include/logitech_dj.h"

int logitech_dj_descriptor (
    const uint8_t *data, size_t length
)
{
    // The DJ short collection has 14-byte input and
    // output payloads after report ID 0x20.
    static const uint8_t collection[] = {
        0x06, 0,    0xFF, 0x09, 4,    0xA1, 1,
        0x85, 0x20, 0x75, 8,    0x95, 14,   0x15,
        0,    0x26, 0xFF, 0,    0x09, 0x41, 0x81,
        0,    0x09, 0x41, 0x91, 0};
    for (size_t i = 0; i + sizeof(collection) <= length;
         i++)
    {
        size_t matched = 0;
        while (matched < sizeof(collection) &&
               data[i + matched] == collection[matched])
        {
            matched++;
        }
        if (matched == sizeof(collection))
        {
            return 1;
        }
    }
    return 0;
}

int logitech_dj_report (
    logitech_dj_t *dj,
    const uint8_t *data,
    size_t length,
    uint64_t now,
    user_event_t *pointer
)
{
    if ((length != 15 || data[0] != 0x20) &&
        (length != 32 || data[0] != 0x21))
    {
        return 0;
    }
    unsigned index = data[1];
    if (!index || index > 6)
    {
        return 0;
    }
    index--;
    switch (data[2])
    {
    case 0x41:
        if (!(data[3] & 2) && (data[6] & 6))
        {
            dj->devices[index].reports = data[6] & 6;
            dj->selected = 1;
            return DJ_NOTIFICATION;
        }
        break;
    case 0x40:
    case 0x42:
        if (data[2] == 0x40 || data[3] == 1)
        {
            usb_keyboard_reset(
                &dj->devices[index].keyboard
            );
            input_release(&dj->devices[index].pointer);
            if (data[2] == 0x40)
            {
                dj->devices[index].reports = 0;
            }
        }
        return DJ_NOTIFICATION;
    case 1:
        if (dj->devices[index].reports & 2)
        {
            uint8_t boot[8] = {data[3],
                               0,
                               data[4],
                               data[5],
                               data[6],
                               data[7],
                               data[8],
                               data[9]};
            usb_keyboard_report(
                &dj->devices[index].keyboard, boot, now
            );
            return DJ_KEY;
        }
        break;
    case 2:
        if (dj->devices[index].reports & 4)
        {
            unsigned x = data[5] | ((data[6] & 15U) << 8);
            unsigned y =
                (data[6] >> 4) | ((unsigned)data[7] << 4);
            *pointer = (user_event_t){
                .type = INPUT_POINTER,
                .x = (int)x - (x & 0x800U ? 4096 : 0),
                .y = (int)y - (y & 0x800U ? 4096 : 0),
                .wheel = (int8_t)data[8],
                .buttons = data[3] & 7};
            input_pointer(&dj->devices[index].pointer,
                          *pointer);
            return DJ_POINTER;
        }
        break;
    }
    return 0;
}

void logitech_dj_reset (
    logitech_dj_t *dj
)
{
    for (unsigned i = 0; i < 6; i++)
    {
        usb_keyboard_reset(&dj->devices[i].keyboard);
        input_release(&dj->devices[i].pointer);
    }
    *dj = (logitech_dj_t){0};
}

void logitech_dj_repeat (
    logitech_dj_t *dj, uint64_t now
)
{
    for (unsigned i = 0; i < 6; i++)
    {
        usb_keyboard_repeat(&dj->devices[i].keyboard, now);
    }
}
