#ifndef FAT_NAMES_H
#define FAT_NAMES_H

#include <stddef.h>
#include <stdint.h>

#define VFAT_MAX_UNITS 255
#define VFAT_SLOT_UNITS 13
#define VFAT_MAX_SLOTS 20

typedef struct
{
    uint16_t units[VFAT_SLOT_UNITS * VFAT_MAX_SLOTS];
    unsigned total, remaining;
    uint8_t checksum;
} vfat_name_t;

void vfat_collect (vfat_name_t *name,
                   const uint8_t raw[32]);
int vfat_display (const vfat_name_t *name,
                  const uint8_t raw[32],
                  char *text);
void vfat_short_name (const uint8_t raw[32], char *text);
int vfat_equal (const char *a, const char *b);
int vfat_encode (const char *text,
                 uint16_t units[VFAT_MAX_UNITS]);
void vfat_alias (const char *name,
                 unsigned number,
                 uint8_t raw[11]);
void vfat_slot (const uint16_t *units,
                unsigned length,
                unsigned sequence,
                const uint8_t short_entry[32],
                uint8_t slot[32]);

#endif
