#include "../include/fat_names.h"
#include "../include/disk_endian.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/vfs.h"

static const unsigned positions[VFAT_SLOT_UNITS] = {
    1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};

static uint8_t checksum (
    const uint8_t raw[11]
)
{
    uint8_t result = 0;
    for (unsigned i = 0; i < 11; i++)
        result = ((result >> 1) | (result << 7)) + raw[i];
    return result;
}

static unsigned upper (
    unsigned c
)
{
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static unsigned lower (
    unsigned c
)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

int vfat_equal (
    const char *a, const char *b
)
{
    while (*a && *b)
        if (upper((uint8_t)*a++) != upper((uint8_t)*b++))
            return 0;
    return *a == *b;
}

static int forbidden (
    unsigned c
)
{
    if (c < 32 || c == 127 || c == 0xFFFF || c == 0xFFFE)
        return 1;
    const char *invalid = "\"*/:<>?\\|";
    while (*invalid)
        if (c == (unsigned)*invalid++)
            return 1;
    return 0;
}

void vfat_short_name (
    const uint8_t raw[32], char *text
)
{
    unsigned n = 0;
    for (unsigned i = 0; i < 8 && raw[i] != ' '; i++)
        text[n++] =
            raw[i] < 32 || raw[i] >= 127
                ? '?'
                : (raw[12] & 8 ? lower(raw[i]) : raw[i]);
    if (raw[8] != ' ')
    {
        text[n++] = '.';
        for (unsigned i = 8; i < 11 && raw[i] != ' '; i++)
            text[n++] = raw[i] < 32 || raw[i] >= 127
                            ? '?'
                            : (raw[12] & 16 ? lower(raw[i])
                                            : raw[i]);
    }
    text[n] = 0;
}

void vfat_collect (
    vfat_name_t *name, const uint8_t raw[32]
)
{
    unsigned sequence = raw[0] & 0x1F;
    if ((raw[0] & 0xA0) || !sequence ||
        sequence > VFAT_MAX_SLOTS || raw[12] ||
        le16(raw + 26))
    {
        name->total = 0;
        return;
    }
    if (raw[0] & 0x40)
    {
        name->total = name->remaining = sequence;
        name->checksum = raw[13];
    }
    if (!name->total || name->remaining != sequence ||
        name->checksum != raw[13])
    {
        name->total = 0;
        return;
    }
    for (unsigned i = 0; i < VFAT_SLOT_UNITS; i++)
        name->units[(sequence - 1) * VFAT_SLOT_UNITS + i] =
            le16(raw + positions[i]);
    name->remaining--;
}

static unsigned utf8_append (
    char *text, unsigned n, unsigned c
)
{
    unsigned bytes = c < 0x80      ? 1
                     : c < 0x800   ? 2
                     : c < 0x10000 ? 3
                                   : 4;
    if (bytes >= FS_MAX_NAME - n)
        return 0;
    unsigned end = n + bytes;
    for (unsigned i = end - 1; i > n; i--, c >>= 6)
        text[i] = 0x80 | (c & 0x3F);
    static const uint8_t prefix[] = {
        0, 0, 0xC0, 0xE0, 0xF0};
    text[n] = prefix[bytes] | c;
    return end;
}

int vfat_display (
    const vfat_name_t *name,
    const uint8_t raw[32],
    char *text
)
{
    if (!name->total || name->remaining ||
        name->checksum != checksum(raw))
        return 0;
    unsigned n = 0, i = 0;
    unsigned size = name->total * VFAT_SLOT_UNITS;
    for (; i < size && name->units[i]; i++)
    {
        unsigned c = name->units[i];
        if (i >= VFAT_MAX_UNITS || forbidden(c))
            return 0;
        if (c >= 0xD800 && c <= 0xDBFF)
        {
            if (++i >= size || i >= VFAT_MAX_UNITS)
                return 0;
            unsigned low = name->units[i];
            if (low < 0xDC00 || low > 0xDFFF)
                return 0;
            c = 0x10000 + ((c - 0xD800) << 10) + low -
                0xDC00;
        }
        else if (c >= 0xDC00 && c <= 0xDFFF)
            return 0;
        n = utf8_append(text, n, c);
        if (!n)
            return 0;
    }
    if (i < size)
        for (++i; i < size; i++)
            if (name->units[i] != 0xFFFF)
                return 0;
    text[n] = 0;
    return n && !strcmp(text, ".") && !strcmp(text, "..");
}

int vfat_encode (
    const char *text, uint16_t units[VFAT_MAX_UNITS]
)
{
    if (!*text || *text == ' ' || strcmp(text, ".") ||
        strcmp(text, ".."))
        return K_PATH;
    unsigned n = 0;
    const uint8_t *p = (const uint8_t *)text;
    while (*p)
    {
        unsigned c = *p++, extra = 0, minimum = 0;
        if (c >= 0xC2 && c < 0xE0)
        {
            c &= 0x1F;
            extra = 1;
            minimum = 0x80;
        }
        else if (c >= 0xE0 && c < 0xF0)
        {
            c &= 0xF;
            extra = 2;
            minimum = 0x800;
        }
        else if (c >= 0xF0 && c <= 0xF4)
        {
            c &= 7;
            extra = 3;
            minimum = 0x10000;
        }
        else if (c >= 0x80)
            return K_PATH;
        while (extra--)
        {
            if ((*p & 0xC0) != 0x80)
                return K_PATH;
            c = (c << 6) | (*p++ & 0x3F);
        }
        if (c < minimum || c > 0x10FFFF ||
            (c >= 0xD800 && c <= 0xDFFF) || forbidden(c) ||
            n + (c >= 0x10000) >= VFAT_MAX_UNITS)
            return K_PATH;
        if (c >= 0x10000)
        {
            c -= 0x10000;
            units[n++] = 0xD800 | (c >> 10);
            units[n++] = 0xDC00 | (c & 0x3FF);
        }
        else
            units[n++] = c;
    }
    return p[-1] == ' ' || p[-1] == '.' ? K_PATH : (int)n;
}

static uint8_t alias_char (
    unsigned c
)
{
    c = upper(c);
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
               ? c
               : '_';
}

void vfat_alias (
    const char *name, unsigned number, uint8_t raw[11]
)
{
    char digits[7];
    unsigned n = 0;
    do
    {
        digits[n++] = '0' + number % 10;
        number /= 10;
    } while (number);
    const char *dot = 0;
    for (const char *p = name + 1; *p; p++)
        if (*p == '.')
            dot = p;
    memset(raw, ' ', 11);
    unsigned prefix = 0;
    for (const char *p = name;
         *p && p != dot && prefix < 7 - n;
         p++)
        if (*p != ' ' && *p != '.')
            raw[prefix++] = alias_char((uint8_t)*p);
    if (!prefix)
        raw[prefix++] = '_';
    raw[prefix++] = '~';
    while (n)
        raw[prefix++] = digits[--n];
    if (dot)
        for (unsigned i = 0; i < 3 && dot[i + 1]; i++)
            raw[8 + i] = alias_char((uint8_t)dot[i + 1]);
}

void vfat_slot (
    const uint16_t *units,
    unsigned length,
    unsigned sequence,
    const uint8_t short_entry[32],
    uint8_t slot[32]
)
{
    memset(slot, 0, 32);
    unsigned offset = (sequence - 1) * VFAT_SLOT_UNITS;
    slot[0] =
        sequence |
        (offset + VFAT_SLOT_UNITS >= length ? 0x40 : 0);
    slot[11] = 0x0F;
    slot[13] = checksum(short_entry);
    for (unsigned i = 0; i < VFAT_SLOT_UNITS; i++, offset++)
        store16(slot + positions[i],
                offset < length    ? units[offset]
                : offset == length ? 0
                                   : 0xFFFF);
}
