#ifndef BOOT_H
#define BOOT_H

#include <stddef.h>
#include <stdint.h>

#define MULTIBOOT2_MAGIC 0x36D76289
#define MB_END 0
#define MB_COMMAND_LINE 1
#define MB_MODULE 3
#define MB_MEMORY_MAP 6
#define MB_FRAMEBUFFER 8
#define MB_ACPI_OLD 14
#define MB_ACPI_NEW 15

typedef struct
{
    uint32_t type;
    uint32_t size;
} mb_tag_t;

typedef struct
{
    uintptr_t address;
    size_t size;
} boot_info_t;

typedef struct
{
    mb_tag_t header;
    uint32_t start, end;
    char command[];
} boot_module_t;

int boot_info_open (boot_info_t *info, uint32_t address);
const mb_tag_t *boot_next (const boot_info_t *info,
                           const mb_tag_t *tag);
const mb_tag_t *boot_find (const boot_info_t *info,
                           uint32_t type);
int boot_acpi_nvs_contains (const boot_info_t *info,
                            uint64_t address,
                            size_t length);
int boot_has_option (const boot_info_t *info,
                     const char *option);
// Returns 1 for a unique assignment, 0 if absent, or -1
// for an empty, repeated or oversized value.
int boot_option_value (const boot_info_t *info,
                       const char *key,
                       char *value,
                       size_t capacity);

#endif
