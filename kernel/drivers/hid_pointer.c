#include "../include/hid_pointer.h"

typedef struct
{
    unsigned page, bits, count, id;
    int signed_value;
} global_t;

typedef struct
{
    uint32_t usages[16], low, high;
    unsigned count;
    int range;
} local_t;

static uint32_t usage_at (
    const local_t *local, unsigned field
)
{
    if (local->count)
    {
        return local->usages[field < local->count
                                 ? field
                                 : local->count - 1];
    }
    if (local->range && field <= local->high - local->low)
    {
        return local->low + field;
    }
    return 0;
}

static void input_fields (
    hid_pointer_t *layout,
    const global_t *global,
    const local_t *local,
    unsigned flags
)
{
    if ((flags & 3) == 2 && global->bits <= 32)
    {
        for (unsigned i = 0; i < global->count; i++)
        {
            uint32_t usage = usage_at(local, i);
            hid_pointer_field_t field = {
                .offset = layout->bits + global->bits * i,
                .width = global->bits,
                .signed_value = global->signed_value};
            if (usage >= 0x90001 && usage <= 0x90003 &&
                !(flags & 4))
            {
                layout->button[usage - 0x90001] = field;
            }
            else if (flags & 4)
            {
                if (usage == 0x10030)
                {
                    layout->x = field;
                }
                else if (usage == 0x10031)
                {
                    layout->y = field;
                }
                else if (usage == 0x10038)
                {
                    layout->wheel = field;
                }
            }
        }
    }
}

int hid_pointer_descriptor (
    hid_pointer_t *layout,
    const uint8_t *descriptor,
    size_t length
)
{
    // Bound distinct input layouts independently of the USB
    // maximum packet size.
    hid_pointer_t reports[16] = {0};
    global_t global = {0}, saved[4];
    local_t local = {0};
    unsigned depth = 0, mouse_depth = 0, pushed = 0,
             used = 1;
    int numbered = 0;
    size_t at = 0;
    while (at < length)
    {
        unsigned item = descriptor[at++];
        unsigned size = item & 3;
        size = size == 3 ? 4 : size;
        if (item == 0xFE || size > length - at)
        {
            return 0;
        }
        uint32_t value = 0;
        for (unsigned i = 0; i < size; i++)
        {
            value |= (uint32_t)descriptor[at++] << (8 * i);
        }
        switch (item & 0xFC)
        {
        case 0x04:
            if (value > UINT16_MAX)
            {
                return 0;
            }
            global.page = value;
            break;
        case 0x14:
            global.signed_value =
                size && ((value >> (size * 8 - 1)) & 1);
            break;
        case 0x74:
            global.bits = value;
            break;
        case 0x84:
            if (!value || value > 255)
            {
                return 0;
            }
            global.id = value;
            numbered = 1;
            break;
        case 0x94:
            global.count = value;
            break;
        case 0xA4:
            if (pushed == 4)
            {
                return 0;
            }
            saved[pushed++] = global;
            break;
        case 0xB4:
            if (!pushed)
            {
                return 0;
            }
            global = saved[--pushed];
            break;
        case 0x08:
        case 0x18:
        case 0x28:
            if (size < 4)
            {
                value |= global.page << 16;
            }
            if ((item & 0xFC) == 0x18)
            {
                local.low = value;
            }
            else if ((item & 0xFC) == 0x28)
            {
                local.high = value;
                local.range = value >= local.low;
            }
            else if (local.count < 16)
            {
                local.usages[local.count++] = value;
            }
            break;
        case 0xA0:
            depth++;
            if (value == 1 && !mouse_depth &&
                usage_at(&local, 0) == 0x10002)
            {
                mouse_depth = depth;
            }
            break;
        case 0xC0:
            if (!depth)
            {
                return 0;
            }
            if (depth-- == mouse_depth)
            {
                mouse_depth = 0;
            }
            break;
        case 0x80:
        {
            unsigned slot = 0;
            while (slot < used &&
                   reports[slot].id != global.id)
            {
                slot++;
            }
            if (slot == 16 || !global.bits ||
                global.bits > 8192 ||
                global.count >
                    (8192U - reports[slot].bits) /
                        global.bits)
            {
                return 0;
            }
            if (slot == used)
            {
                reports[used++].id = global.id;
            }
            if (mouse_depth)
            {
                input_fields(
                    &reports[slot], &global, &local, value
                );
            }
            reports[slot].bits +=
                global.bits * global.count;
            break;
        }
        default:
            break;
        }
        if (!(item & 12))
        {
            local = (local_t){0};
        }
    }
    if (depth || pushed || (numbered && reports[0].bits))
    {
        return 0;
    }
    for (unsigned i = 0; i < used; i++)
    {
        if (reports[i].x.width && reports[i].y.width)
        {
            *layout = reports[i];
            return 1;
        }
    }
    return 0;
}

static int32_t field_at (
    const uint8_t *data, hid_pointer_field_t field
)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < field.width; i++)
    {
        unsigned bit = field.offset + i;
        value |=
            ((uint32_t)(data[bit / 8] >> (bit % 8)) & 1)
            << i;
    }
    if (field.signed_value && field.width &&
        field.width < 32)
    {
        uint32_t sign = 1U << (field.width - 1);
        value = (value ^ sign) - sign;
    }
    return (int32_t)value;
}

int hid_pointer_report (
    const hid_pointer_t *layout,
    const uint8_t *data,
    size_t length,
    user_event_t *event
)
{
    if (layout->id)
    {
        if (!length || *data != layout->id)
        {
            return 0;
        }
        data++;
        length--;
    }
    if (length < (size_t)(layout->bits + 7) / 8)
    {
        return 0;
    }
    *event = (user_event_t){
        .type = INPUT_POINTER,
        .x = field_at(data, layout->x),
        .y = field_at(data, layout->y),
        .wheel = field_at(data, layout->wheel)};
    for (unsigned i = 0; i < 3; i++)
    {
        event->buttons |=
            (field_at(data, layout->button[i]) != 0) << i;
    }
    return 1;
}
