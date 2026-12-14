#include "../kernel/include/hid_pointer.h"
#include <assert.h>
#include <stdio.h>

int main (
    void
)
{
    const uint8_t
        descriptor[] =
            {
                0x05, 1,    0x09, 2,
                0xA1, 1, // Mouse application
                0x85, 7, // Report ID 7
                0x05, 9,    0x19, 1,
                0x29, 3, // Buttons 1 through 3
                0x15, 0,    0x75, 1,
                0x95, 3,    0x81, 2,
                0x75, 5,    0x95, 1,
                0x81, 1, // Padding
                0x05, 1,    0x09, 0x30,
                0x09, 0x31, 0x16, 0x01,
                0x80, 0x75, 16,   0x95,
                2,    0x81, 6, // Signed relative X and Y
                0x09, 0x38, 0x15, 0x81,
                0x75, 8,    0x95, 1,
                0x81, 6,    0xC0};
    hid_pointer_t layout;
    assert(hid_pointer_descriptor(&layout,
                                  descriptor,
                                  sizeof(descriptor)));
    user_event_t event;
    const uint8_t report[] = {
        7, 5, 0xF0, 0xFF, 0x34, 0x12, 0xFE};
    assert(hid_pointer_report(
        &layout, report, sizeof(report), &event
    ));
    assert(event.type == INPUT_POINTER && event.x == -16 &&
           event.y == 0x1234 && event.wheel == -2 &&
           event.buttons == 5);
    assert(!hid_pointer_report(
        &layout, report, sizeof(report) - 1, &event
    ));
    const uint8_t other[] = {9, 5, 0, 0, 0, 0, 0};
    assert(!hid_pointer_report(
        &layout, other, sizeof(other), &event
    ));
    for (size_t length = 0; length < sizeof(descriptor);
         length++)
    {
        assert(!hid_pointer_descriptor(&layout,
                                       descriptor,
                                       length));
    }
    puts("Relative HID report ID, signed axes, wheel, "
         "buttons and truncation passed");
}
