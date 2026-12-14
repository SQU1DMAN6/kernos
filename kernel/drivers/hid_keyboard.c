#include "../include/hid_keyboard.h"
#include "../include/string.h"

typedef struct
{
    unsigned usage_page, size, count, id, minimum;
    int negative;
} globals_t;

int hid_keyboard_descriptor (
    hid_keyboard_t *layout,
    const uint8_t *data,
    size_t length,
    size_t packet
)
{
    globals_t global = {0}, stack[4];
    unsigned depth = 0, keyboard = 0, pushed = 0;
    unsigned first = 0, last = 0;
    *layout = (hid_keyboard_t){.used = 1};
    for (size_t at = 0; at < length;)
    {
        unsigned item = data[at++], size = item & 3;
        size = size == 3 ? 4 : size;
        if (item == 0xFE || size > length - at)
        {
            return 0;
        }
        uint32_t value = 0;
        for (unsigned i = 0; i < size; i++)
        {
            value |= (uint32_t)data[at++] << (8 * i);
        }
        switch (item & 0xFC)
        {
        case 0x04:
            global.usage_page = value;
            break;
        case 0x14:
            global.negative =
                size && ((value >> (8 * size - 1)) & 1);
            global.minimum = value;
            break;
        case 0x74:
            global.size = value;
            break;
        case 0x94:
            global.count = value;
            break;
        case 0x84:
            if (!value || value > 255)
            {
                return 0;
            }
            global.id = value;
            break;
        case 0xA4:
            if (pushed == 4)
            {
                return 0;
            }
            stack[pushed++] = global;
            break;
        case 0xB4:
            if (!pushed)
            {
                return 0;
            }
            global = stack[--pushed];
            break;
        case 0x08:
            first = last = value;
            break;
        case 0x18:
            first = value;
            break;
        case 0x28:
            last = value;
            break;
        case 0xA0:
            depth++;
            if (!keyboard && value == 1 &&
                global.usage_page == 1 && first == 6)
            {
                keyboard = depth;
            }
            break;
        case 0xC0:
            if (!depth)
            {
                return 0;
            }
            if (depth-- == keyboard)
            {
                keyboard = 0;
            }
            break;
        case 0x80:
        {
            unsigned slot = 0;
            while (slot < layout->used &&
                   layout->reports[slot].id != global.id)
            {
                slot++;
            }
            if (slot == HID_KEYBOARD_REPORTS ||
                !global.size)
            {
                return 0;
            }
            hid_key_report_t *report =
                &layout->reports[slot];
            if (global.count >
                (8192U - report->bits) / global.size)
            {
                return 0;
            }
            if (slot == layout->used)
            {
                layout->used++;
                report->id = global.id;
            }
            if (keyboard && global.usage_page == 7 &&
                !(value & 5) && last >= first &&
                last <= 255 && global.count &&
                !global.negative && global.size <= 16)
            {
                int bitmap = (value & 2) != 0;
                if ((bitmap &&
                     (global.size != 1 ||
                      global.count > last - first + 1)) ||
                    (!bitmap && global.minimum != first) ||
                    layout->count ==
                        sizeof(layout->fields) /
                            sizeof(*layout->fields))
                {
                    return 0;
                }
                layout->fields[layout->count++] =
                    (hid_key_field_t){.slot = slot,
                                      .offset =
                                          report->bits,
                                      .count = global.count,
                                      .size = global.size,
                                      .first = first,
                                      .last = last,
                                      .bitmap = bitmap};
            }
            report->bits += global.count * global.size;
            break;
        }
        }
        if (!(item & 12))
        {
            first = last = 0;
        }
    }

    if (!layout->count || depth || pushed ||
        (layout->used > 1 && layout->reports[0].bits))
    {
        return 0;
    }
    for (unsigned i = 0; i < layout->count; i++)
    {
        hid_key_report_t *report =
            &layout->reports[layout->fields[i].slot];
        if ((report->bits + 7U) / 8 + !!report->id > packet)
        {
            return 0;
        }
    }
    return 1;
}

int hid_keyboard_decode (
    hid_keyboard_t *layout,
    const uint8_t *data,
    size_t length,
    uint8_t keys[32]
)
{
    if (!length)
    {
        return 0;
    }
    unsigned id = layout->used > 1 ? *data++ : 0;
    length -= layout->used > 1;
    for (unsigned slot = 0; slot < layout->used; slot++)
    {
        hid_key_report_t *report = &layout->reports[slot];
        if (report->id != id || !report->bits ||
            length < (report->bits + 7U) / 8)
        {
            continue;
        }
        uint8_t state[32] = {0};
        for (unsigned f = 0; f < layout->count; f++)
        {
            const hid_key_field_t *field =
                &layout->fields[f];
            if (field->slot != slot)
            {
                continue;
            }
            for (unsigned i = 0; i < field->count; i++)
            {
                unsigned value = 0,
                         offset = field->offset +
                                  i * field->size;
                for (unsigned b = 0; b < field->size; b++)
                {
                    value |= ((data[(offset + b) / 8] >>
                               ((offset + b) % 8)) &
                              1U)
                             << b;
                }
                if (value && field->bitmap)
                {
                    value = field->first + i;
                }
                if (value && value >= field->first &&
                    value <= field->last)
                {
                    if (value < 4)
                    {
                        for (unsigned r = 0;
                             r < layout->used;
                             r++)
                        {
                            memset(layout->reports[r].keys,
                                   0,
                                   sizeof(state));
                        }
                        return -1;
                    }
                    state[value / 8] |= 1U << (value % 8);
                }
            }
        }
        memcpy(report->keys, state, sizeof(state));
        memset(keys, 0, sizeof(state));
        for (unsigned r = 0; r < layout->used; r++)
        {
            for (unsigned i = 0; i < sizeof(state); i++)
            {
                keys[i] |= layout->reports[r].keys[i];
            }
        }
        return 1;
    }
    return 0;
}
