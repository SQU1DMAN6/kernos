#include "../include/hid_i2c.h"
#include "../include/clock.h"
#include "../include/disk_endian.h"

#define DESCRIPTOR_SIZE 30

static int read_register (
    hid_i2c_pointer_t *device,
    uint16_t reg,
    uint8_t *data,
    size_t length
)
{
    uint8_t address[2];
    store16(address, reg);
    return device->transfer(device->context,
                            address,
                            sizeof(address),
                            data,
                            length,
                            45);
}

static int command (
    hid_i2c_pointer_t *device,
    uint8_t argument,
    uint8_t opcode
)
{
    uint8_t packet[4] = {0, 0, argument, opcode};
    store16(packet, device->command_register);
    return device->transfer(
        device->context, packet, sizeof(packet), 0, 0, 10
    );
}

int hid_i2c_input_mode (
    hid_i2c_pointer_t *device
)
{
    device->contact = 0;
    if (!device->mouse_feature)
    {
        return 1;
    }
    // Feature report 4, Digitiser Input Mode. Zero selects
    // the device's relative Mouse collection.
    uint8_t packet[10] = {
        0, 0, 0x34, 0x03, 0, 0, 4, 0, 4, 0};
    packet[9] = device->digitiser ? 3 : 0;
    store16(packet, device->command_register);
    store16(packet + 4, device->data_register);
    return device->transfer(
        device->context, packet, sizeof(packet), 0, 0, 10
    );
}

static int has_mouse_feature (
    const uint8_t *descriptor, size_t length
)
{
    // Input Mode in the captured SYNA3132 Feature
    // collection.
    static const uint8_t mode[] = {
        0x05, 0x0D, 0x09, 0x0E, 0xA1, 0x01, 0x85, 0x04,
        0x09, 0x22, 0xA1, 0x02, 0x09, 0x52, 0x15, 0x00,
        0x25, 0x0A, 0x75, 0x08, 0x95, 0x01, 0xB1, 0x02};
    for (size_t i = 0; i + sizeof(mode) <= length; i++)
    {
        size_t matched = 0;
        while (matched < sizeof(mode) &&
               descriptor[i + matched] == mode[matched])
        {
            matched++;
        }
        if (matched == sizeof(mode))
        {
            return 1;
        }
    }
    return 0;
}

static int synaptics_digitiser_layout (
    const uint8_t *descriptor, size_t length
)
{
    // Finger records, contact count and button offsets
    // below are specific to the captured 844-byte layout.
    uint32_t fingerprint = UINT32_C(2166136261);
    for (size_t i = 0; i < length; i++)
    {
        fingerprint = (fingerprint ^ descriptor[i]) *
                      UINT32_C(16777619);
    }
    return length == 844 &&
           fingerprint == UINT32_C(0xF0A745A0);
}

static hid_i2c_result_t digitiser_report (
    hid_i2c_pointer_t *device,
    const uint8_t *data,
    size_t length,
    user_event_t *event
)
{
    if (length != 35 || data[33] > 5)
    {
        return HID_I2C_ERROR;
    }
    *event = (user_event_t){.type = INPUT_POINTER,
                            .buttons = data[34] & 1};
    int first = -1, active = -1;
    for (unsigned i = 0; i < 5 && data[33]; i++)
    {
        unsigned at = 1 + i * 6;
        if ((data[at] & 3) != 3)
        {
            continue;
        }
        if (first < 0)
        {
            first = at;
        }
        if (device->contact &&
            ((data[at] >> 2) & 7) == device->contact_id)
        {
            active = at;
        }
    }
    if (active < 0)
    {
        active = first;
        device->contact = 0;
    }
    if (active >= 0)
    {
        uint16_t x = le16(data + active + 1),
                 y = le16(data + active + 3);
        if (x > 1392 || y > 972)
        {
            return HID_I2C_ERROR;
        }
        if (device->contact)
        {
            event->x = (int)x - device->contact_x;
            event->y = (int)y - device->contact_y;
        }
        device->contact = 1;
        device->contact_id = (data[active] >> 2) & 7;
        device->contact_x = x;
        device->contact_y = y;
    }
    return HID_I2C_REPORT;
}

hid_i2c_result_t hid_i2c_pointer_read (
    hid_i2c_pointer_t *device, user_event_t *event
)
{
    if (!device->pending(device->context))
    {
        return HID_I2C_EMPTY;
    }
    uint8_t packet[HID_I2C_MAX_REPORT];
    size_t capacity = device->maximum_input;
    if (capacity < 2 || capacity > sizeof(packet) ||
        !device->transfer(
            device->context, 0, 0, packet, capacity, 8
        ))
    {
        return HID_I2C_ERROR;
    }
    uint16_t size = le16(packet);
    if (!size)
    {
        device->contact = 0;
        return HID_I2C_RESET;
    }
    if (size < 3 || size > capacity)
    {
        return HID_I2C_ERROR;
    }
    if (device->digitiser)
    {
        return packet[2] == 3 ? digitiser_report(device,
                                                 packet + 2,
                                                 size - 2,
                                                 event)
                              : HID_I2C_IGNORED;
    }
    if (device->relative.id &&
        packet[2] != device->relative.id)
    {
        return HID_I2C_IGNORED;
    }
    return hid_pointer_report(&device->relative,
                              packet + 2,
                              size - 2,
                              event)
               ? HID_I2C_REPORT
               : HID_I2C_ERROR;
}

const char *hid_i2c_synaptics_start (
    hid_i2c_pointer_t *device, uint16_t descriptor_register
)
{
    uint8_t header[DESCRIPTOR_SIZE];
    if (!read_register(device,
                       descriptor_register,
                       header,
                       sizeof(header)))
    {
        return "HID descriptor read failed";
    }
    uint16_t descriptor_bytes = le16(header + 4);
    uint16_t report_register = le16(header + 6);
    device->maximum_input = le16(header + 10);
    device->command_register = le16(header + 16);
    device->data_register = le16(header + 18);
    if (le16(header) != DESCRIPTOR_SIZE ||
        le16(header + 2) != 0x0100 ||
        le16(header + 20) != 0x06CB ||
        le16(header + 22) != 0xD013 || !descriptor_bytes ||
        descriptor_bytes > HID_I2C_MAX_REPORT ||
        device->maximum_input < 6 ||
        device->maximum_input > HID_I2C_MAX_REPORT ||
        !report_register || !device->command_register ||
        !device->data_register)
    {
        return "HID descriptor identity or size mismatch";
    }

    if (!command(device, 0, 8) && !command(device, 0, 8))
    {
        return "SET_POWER failed";
    }
    uint64_t issued = clock_ms();
    while (clock_ms() - issued < 60)
    {
        __asm__ volatile("pause");
    }
    if (!command(device, 0, 1))
    {
        return "RESET command failed";
    }
    user_event_t event;
    issued = clock_ms();
    for (;;)
    {
        hid_i2c_result_t result =
            hid_i2c_pointer_read(device, &event);
        if (result == HID_I2C_RESET)
        {
            break;
        }
        if (clock_ms() - issued >= 750)
        {
            return "RESET acknowledgement timed out";
        }
        __asm__ volatile("pause");
    }

    uint8_t descriptor[HID_I2C_MAX_REPORT];
    if (!read_register(device,
                       report_register,
                       descriptor,
                       descriptor_bytes) ||
        !hid_pointer_descriptor(&device->relative,
                                descriptor,
                                descriptor_bytes) ||
        device->relative.id != 2 ||
        (device->relative.bits + 7U) / 8U + 3 >
            device->maximum_input)
    {
        return "relative report descriptor unsupported";
    }
    device->mouse_feature =
        has_mouse_feature(descriptor, descriptor_bytes);
    if (device->digitiser &&
        (!device->mouse_feature ||
         !synaptics_digitiser_layout(descriptor,
                                     descriptor_bytes) ||
         device->maximum_input < 37))
    {
        return "digitiser report layout unsupported";
    }
    return hid_i2c_input_mode(device)
               ? 0
               : "mouse Input Mode failed";
}
