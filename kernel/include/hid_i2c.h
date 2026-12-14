#ifndef KERNOS_HID_I2C_H
#define KERNOS_HID_I2C_H

#include "hid_pointer.h"

#define HID_I2C_MAX_REPORT 1024U

typedef struct
{
    void *context;
    int (*transfer)(void *context,
                    const uint8_t *write,
                    size_t written,
                    uint8_t *read,
                    size_t requested,
                    unsigned timeout_ms);
    int (*pending)(void *context);
    void (*close)(void *context);
    hid_pointer_t relative;
    uint16_t maximum_input, command_register, data_register;
    int mouse_feature, digitiser, contact;
    uint16_t contact_x, contact_y;
    uint8_t contact_id;
} hid_i2c_pointer_t;

typedef enum
{
    HID_I2C_ERROR = -1,
    HID_I2C_IGNORED = -2,
    HID_I2C_EMPTY = 0,
    HID_I2C_REPORT,
    HID_I2C_RESET
} hid_i2c_result_t;

// Returns a diagnostic stage on failure, or null on
// success.
const char *
hid_i2c_synaptics_start (hid_i2c_pointer_t *device,
                         uint16_t descriptor_register);
hid_i2c_result_t
hid_i2c_pointer_read (hid_i2c_pointer_t *device,
                      user_event_t *event);
int hid_i2c_input_mode (hid_i2c_pointer_t *device);

#endif
