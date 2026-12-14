#ifndef KERNOS_DISK_ENDIAN_H
#define KERNOS_DISK_ENDIAN_H

#include <stdint.h>

static inline uint16_t le16 (
    const uint8_t *p
)
{
    return p[0] | (uint16_t)p[1] << 8;
}

static inline uint32_t le32 (
    const uint8_t *p
)
{
    return le16(p) | (uint32_t)le16(p + 2) << 16;
}

static inline uint64_t le64 (
    const uint8_t *p
)
{
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static inline void store16 (
    uint8_t *p, uint16_t value
)
{
    p[0] = value;
    p[1] = value >> 8;
}

static inline void store32 (
    uint8_t *p, uint32_t value
)
{
    store16(p, value);
    store16(p + 2, value >> 16);
}

#endif
