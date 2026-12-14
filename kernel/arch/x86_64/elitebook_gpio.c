#include "../../include/disk_endian.h"
#include "../../include/elitebook_touchpad.h"

// The 8D84 firmware defines GNVS and its fields in the
// DSDT. Read its simple declarations without evaluating AML
// methods.
static int matches (
    const void *left, const void *right, size_t size
)
{
    const uint8_t *a = left, *b = right;
    for (size_t i = 0; i < size; i++)
    {
        if (a[i] != b[i])
        {
            return 0;
        }
    }
    return 1;
}

static int integer (
    const uint8_t **position,
    const uint8_t *end,
    uint64_t *value
)
{
    const uint8_t *p = *position;
    if (p == end)
    {
        return 0;
    }
    unsigned op = *p++;
    unsigned size;
    switch (op)
    {
    case 0x0A:
        size = 1;
        break;
    case 0x0B:
        size = 2;
        break;
    case 0x0C:
        size = 4;
        break;
    case 0x0E:
        size = 8;
        break;
    default:
        return 0;
    }
    if ((size_t)(end - p) < size)
    {
        return 0;
    }
    *value = 0;
    for (unsigned i = 0; i < size; i++)
    {
        *value |= (uint64_t)*p++ << (i * 8);
    }
    *position = p;
    return 1;
}

static int package_length (
    const uint8_t **position,
    const uint8_t *end,
    unsigned *length
)
{
    const uint8_t *p = *position;
    if (p == end)
    {
        return 0;
    }
    unsigned lead = *p++;
    unsigned follow = lead >> 6;
    if ((size_t)(end - p) < follow ||
        (follow && (lead & 0x30)))
    {
        return 0;
    }
    *length = lead & (follow ? 0xF : 0x3F);
    for (unsigned i = 0; i < follow; i++)
    {
        *length |= (unsigned)*p++ << (4 + i * 8);
    }
    *position = p;
    return 1;
}

static int field (
    const uint8_t *position,
    const uint8_t *end,
    const char region[4],
    const char target[4],
    unsigned bits,
    elitebook_nvs_field_t *resource
)
{
    if (end - position < 3 || position[0] != 0x5B ||
        position[1] != 0x81)
    {
        return 0;
    }
    position += 2;
    unsigned length;
    const uint8_t *p = position;
    if (!package_length(&p, end, &length) ||
        length > (size_t)(end - position) ||
        length < (size_t)(p - position) + 5 ||
        !matches(p, region, 4))
    {
        return 0;
    }

    const uint8_t *limit = position + length;
    p += 5; // Region name and FieldFlags.
    unsigned offset = 0;
    while (p < limit)
    {
        unsigned width;
        const uint8_t *name = p;
        if (!*p)
        {
            p++;
        }
        else if (((*p >= 'A' && *p <= 'Z') || *p == '_') &&
                 limit - p >= 4)
        {
            p += 4;
        }
        else
        {
            return 0;
        }
        if (!package_length(&p, limit, &width) ||
            width > resource->size * 8 - offset)
        {
            return 0;
        }
        if (*name && width == bits && !(offset & 7) &&
            matches(name, target, 4))
        {
            resource->offset = offset / 8;
            return 1;
        }
        offset += width;
    }
    return 0;
}

static const uint8_t *literal_region (
    const uint8_t *position,
    const uint8_t *end,
    elitebook_nvs_field_t *resource
)
{
    uint64_t length, base;
    if (!integer(&position, end, &base) ||
        !integer(&position, end, &length) || base < 4096 ||
        base > UINT64_MAX - length || !length ||
        length > 16384)
    {
        return 0;
    }
    *resource = (elitebook_nvs_field_t){.base = base,
                                        .size = length};
    return position;
}

int elitebook_touchpad_nvs (
    const acpi_table_t *dsdt, elitebook_nvs_t *resources
)
{
    *resources = (elitebook_nvs_t){0};
    if (!dsdt || dsdt->length < sizeof(*dsdt) ||
        !matches(dsdt->signature, "DSDT", 4) ||
        !matches(dsdt->oem_id, "HPQOEM", 6) ||
        !matches(dsdt->oem_table_id, "8D84    ", 8) ||
        dsdt->oem_revision != 2)
    {
        return 0;
    }
    const uint8_t *begin = (const uint8_t *)(dsdt + 1);
    const uint8_t *end =
        (const uint8_t *)dsdt + dsdt->length;
    static const uint8_t gnvs[] = {
        0x5B, 0x80, 'G', 'N', 'V', 'S', 0};
    static const uint8_t pnva[] = {0x5B,
                                   0x80,
                                   'P',
                                   'N',
                                   'V',
                                   'A',
                                   0,
                                   'P',
                                   'N',
                                   'V',
                                   'B',
                                   'P',
                                   'N',
                                   'V',
                                   'L'};
    static const uint8_t hbnv[] = {0x5B,
                                   0x80,
                                   'H',
                                   'B',
                                   'N',
                                   'V',
                                   0,
                                   'H',
                                   'B',
                                   'N',
                                   'B',
                                   'H',
                                   'B',
                                   'N',
                                   'L'};
    elitebook_nvs_field_t host = {0};
    for (const uint8_t *p = begin; end - p >= 7; p++)
    {
        if (matches(p, gnvs, sizeof(gnvs)))
        {
            const uint8_t *next = literal_region(
                p + sizeof(gnvs), end, &resources->gpdi
            );
            if (!next || !field(next,
                                end,
                                "GNVS",
                                "GPDI",
                                32,
                                &resources->gpdi))
            {
                return 0;
            }
            resources->wiring = resources->gpdi;
            if (!field(next,
                       end,
                       "GNVS",
                       "TPDM",
                       8,
                       &resources->wiring))
            {
                return 0;
            }
        }
        else if (matches(p,
                         "\x08"
                         "PNVB",
                         5))
        {
            const uint8_t *next = p + 5;
            uint64_t base, length;
            if (!integer(&next, end, &base) ||
                end - next < 5 ||
                !matches(next,
                         "\x08"
                         "PNVL",
                         5))
            {
                return 0;
            }
            next += 5;
            if (!integer(&next, end, &length) ||
                base < 4096 || base > UINT64_MAX - length ||
                !length || length > 16384 ||
                (size_t)(end - next) < sizeof(pnva) ||
                !matches(next, pnva, sizeof(pnva)))
            {
                return 0;
            }
            resources->sideband = (elitebook_nvs_field_t){
                .base = base, .size = length};
            resources->chipset = resources->sideband;
            if (!field(next + sizeof(pnva),
                       end,
                       "PNVA",
                       "PCHS",
                       16,
                       &resources->chipset))
            {
                resources->chipset =
                    (elitebook_nvs_field_t){0};
            }
            if (!field(next + sizeof(pnva),
                       end,
                       "PNVA",
                       "SBRG",
                       64,
                       &resources->sideband))
            {
                return 0;
            }
        }
        if (end - p >= 5 && matches(p,
                                    "\x08"
                                    "HBNB",
                                    5))
        {
            const uint8_t *next = p + 5;
            uint64_t base, length;
            if (integer(&next, end, &base) &&
                end - next >= 5 &&
                matches(next,
                        "\x08"
                        "HBNL",
                        5))
            {
                next += 5;
                if (integer(&next, end, &length) &&
                    base >= 4096 && length >= 30 &&
                    length <= 4096 &&
                    base <= UINT64_MAX - length)
                {
                    host = (elitebook_nvs_field_t){
                        .base = base, .size = length};
                }
            }
        }
        if (host.size &&
            (size_t)(end - p) >= sizeof(hbnv) &&
            matches(p, hbnv, sizeof(hbnv)))
        {
            resources->mmio32 = resources->mmio32_length =
                host;
            if (!field(p + sizeof(hbnv),
                       end,
                       "HBNV",
                       "M32B",
                       32,
                       &resources->mmio32) ||
                !field(p + sizeof(hbnv),
                       end,
                       "HBNV",
                       "M32L",
                       32,
                       &resources->mmio32_length))
            {
                resources->mmio32 =
                    (elitebook_nvs_field_t){0};
            }
        }
    }
    return resources->gpdi.offset &&
           resources->sideband.offset;
}

uint64_t elitebook_touchpad_pad (
    uint64_t sideband, uint32_t gpio
)
{
    // GPCS, GCOM, GGRP and GNMB from the 8D84 firmware.
    static const uint32_t community[] = {
        0x700000, 0x710000, 0x730000, 0x740000, 0x750000};
    static const struct
    {
        uint16_t offset;
        uint8_t pins;
    } groups[][3] = {
        {{0x600, 24}, {0x780, 24}},
        {{0x600, 26}, {0x7A0, 25}, {0x930, 14}},
        {{0x600, 26}, {0x7A0, 26}, {0x940, 14}},
        {{0x600, 8}},
        {{0x600, 25}, {0x790, 24}, {0x910, 18}}};
    unsigned c = (gpio >> 10) & 7, group = (gpio >> 7) & 7,
             pin = gpio & 127;
    if (!gpio || gpio == UINT32_MAX || !sideband ||
        (sideband & 0xFFFF) ||
        sideband > UINT64_MAX - 0x760000 ||
        c >= sizeof(community) / sizeof(*community) ||
        group >= 3 || pin >= groups[c][group].pins)
    {
        return 0;
    }
    return sideband + community[c] +
           groups[c][group].offset + pin * 16;
}
