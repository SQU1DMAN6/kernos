#include "../../include/boot.h"
#include "../../include/disk_endian.h"
#include "../../include/paging.h"

int boot_info_open (
    boot_info_t *info, uint32_t address
)
{
    if (address < PAGE_SIZE || (address & 7))
        return 0;

    uint32_t size = *(const uint32_t *)(uintptr_t)address;
    if (size < 16 || (size & 7) ||
        (uint64_t)address + size > BOOT_IDENTITY_LIMIT)
        return 0;

    for (size_t offset = 8; offset < size;)
    {
        const mb_tag_t *tag =
            (const mb_tag_t *)((uintptr_t)address + offset);
        if (tag->size < sizeof(*tag) ||
            tag->size > size - offset)
            return 0;

        if (tag->type == MB_END)
        {
            if (tag->size != sizeof(*tag) ||
                offset != size - sizeof(*tag))
                return 0;
            *info = (boot_info_t){address, size};
            return 1;
        }

        offset += ((size_t)tag->size + 7) & ~(size_t)7;
    }
    return 0;
}

const mb_tag_t *boot_next (
    const boot_info_t *info, const mb_tag_t *tag
)
{
    if (!tag)
        return (const mb_tag_t *)(info->address + 8);
    if (tag->type == MB_END)
        return 0;
    return (const mb_tag_t *)((uintptr_t)tag +
                              (((size_t)tag->size + 7) &
                               ~(size_t)7));
}

const mb_tag_t *boot_find (
    const boot_info_t *info, uint32_t type
)
{
    for (const mb_tag_t *tag = boot_next(info, 0); tag;
         tag = boot_next(info, tag))
    {
        if (tag->type == type)
            return tag;
    }
    return 0;
}

int boot_has_option (
    const boot_info_t *info, const char *option
)
{
    const mb_tag_t *tag = boot_find(info, MB_COMMAND_LINE);
    if (!tag)
        return 0;

    const char *command = (const char *)(tag + 1);
    size_t length = tag->size - sizeof(*tag);
    if (!length || command[length - 1] != 0)
        return 0;

    while (*command)
    {
        while (*command == ' ')
            command++;
        const char *expected = option;
        while (*expected && *expected == *command)
        {
            expected++;
            command++;
        }
        if (!*expected && (!*command || *command == ' '))
            return 1;
        while (*command && *command != ' ')
            command++;
    }
    return 0;
}

int boot_option_value (
    const boot_info_t *info,
    const char *key,
    char *value,
    size_t capacity
)
{
    const mb_tag_t *tag = boot_find(info, MB_COMMAND_LINE);
    if (!tag)
    {
        return 0;
    }
    const char *command = (const char *)(tag + 1);
    size_t length = tag->size - sizeof(*tag);
    if (!length || command[length - 1])
    {
        return -1;
    }
    int found = 0;
    while (*command)
    {
        while (*command == ' ' || *command == '\t')
        {
            command++;
        }
        const char *start = command;
        while (*command && *command != ' ' &&
               *command != '\t')
        {
            command++;
        }
        const char *part = start, *expected = key;
        while (part < command && *expected &&
               *part == *expected)
        {
            part++;
            expected++;
        }
        if (*expected || part == command || *part != '=')
        {
            continue;
        }
        part++;
        if (found || part == command ||
            (size_t)(command - part) >= capacity)
        {
            return -1;
        }
        size_t used = 0;
        while (part < command)
        {
            value[used++] = *part++;
        }
        value[used] = 0;
        found = 1;
    }
    return found;
}

int boot_acpi_nvs_contains (
    const boot_info_t *info, uint64_t address, size_t length
)
{
    const mb_tag_t *tag = boot_find(info, MB_MEMORY_MAP);
    if (!tag || tag->size < 16)
    {
        return 0;
    }
    const uint8_t *bytes = (const uint8_t *)tag;
    uint32_t stride = le32(bytes + 8);
    if (stride < 24 || le32(bytes + 12) ||
        (tag->size - 16) % stride)
    {
        return 0;
    }
    for (size_t i = 16; i < tag->size; i += stride)
    {
        const uint8_t *entry = bytes + i;
        uint64_t base = le64(entry);
        uint64_t bytes_in_range = le64(entry + 8);
        if (le32(entry + 16) == 4 && address >= base &&
            address - base <= bytes_in_range &&
            length <= bytes_in_range - (address - base))
        {
            return 1;
        }
    }
    return 0;
}
