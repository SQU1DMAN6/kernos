#include "../include/runtime.h"
#include "../include/memory.h"
#include "../include/paging.h"
#include "../include/pmm.h"
#include "../include/ramfs.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/vfs.h"

#define ARCHIVE_BLOCK 512
#define RAM_HEADROOM (128 * 1024)
#define PATH_DEPTH_LIMIT 8

typedef struct
{
    char name[100];
    char mode[8], uid[8], gid[8], size[12], mtime[12];
    char checksum[8], type, link[100], magic[6], version[2];
    char user[32], group[32], major[8], minor[8],
        prefix[155];
    char padding[12];
} tar_header_t;

_Static_assert(sizeof(tar_header_t) == ARCHIVE_BLOCK,
               "USTAR header");

typedef struct
{
    char path[FS_MAX_PATH];
    uint64_t size;
    fs_type_t type;
} archive_entry_t;

const boot_module_t *runtime_module (
    const boot_info_t *boot
)
{
    static const char name[] = "kernos-runtime";
    for (const mb_tag_t *tag = boot_next(boot, 0); tag;
         tag = boot_next(boot, tag))
    {
        if (tag->type != MB_MODULE ||
            tag->size !=
                sizeof(boot_module_t) + sizeof(name))
        {
            continue;
        }
        const boot_module_t *module = (const void *)tag;
        if (module->start && module->start < module->end &&
            module->command[sizeof(name) - 1] == 0 &&
            strncmp(module->command,
                    name,
                    sizeof(name) - 1))
        {
            return module;
        }
    }
    return 0;
}

static int all_zero (
    const uint8_t *data, size_t size
)
{
    for (size_t i = 0; i < size; i++)
    {
        if (data[i])
        {
            return 0;
        }
    }
    return 1;
}

static int read_octal (
    const char *field, size_t size, uint64_t *number
)
{
    uint64_t value = 0;
    size_t digits = 0;
    while (digits < size && field[digits] >= '0' &&
           field[digits] <= '7')
    {
        unsigned digit = field[digits++] - '0';
        if (value > (UINT64_MAX - digit) / 8)
        {
            return 0;
        }
        value = value * 8 + digit;
    }
    if (!digits)
    {
        return 0;
    }
    for (size_t i = digits; i < size; i++)
    {
        if (field[i] && field[i] != ' ')
        {
            return 0;
        }
    }
    *number = value;
    return 1;
}

static int valid_header (
    const tar_header_t *header
)
{
    if (!strncmp(header->magic, "ustar", 5) ||
        header->magic[5] ||
        !strncmp(header->version, "00", 2))
    {
        return 0;
    }
    uint64_t expected;
    if (!read_octal(header->checksum,
                    sizeof(header->checksum),
                    &expected))
    {
        return 0;
    }
    const uint8_t *bytes = (const void *)header;
    size_t checksum = offsetof(tar_header_t, checksum);
    uint64_t sum = 0;
    for (size_t i = 0; i < ARCHIVE_BLOCK; i++)
    {
        sum +=
            i >= checksum &&
                    i < checksum + sizeof(header->checksum)
                ? ' '
                : bytes[i];
    }
    return sum == expected;
}

static size_t field_length (
    const char *text, size_t limit
)
{
    size_t length = 0;
    while (length < limit && text[length])
    {
        length++;
    }
    return length;
}

static int valid_path (
    const char *path
)
{
    if (!*path)
    {
        return 0;
    }
    unsigned depth = 0;
    while (*path)
    {
        const char *part = path;
        while (*path && *path != '/')
        {
            unsigned c = (unsigned char)*path++;
            if (c < 32 || c == 127 || c == ':')
            {
                return 0;
            }
        }
        size_t length = path - part;
        if (!length || length >= FS_MAX_NAME ||
            (length <= 2 && part[0] == '.' &&
             (length == 1 || part[1] == '.')) ||
            ++depth > PATH_DEPTH_LIMIT)
        {
            return 0;
        }
        if (*path && !*++path)
        {
            return 0;
        }
    }
    return 1;
}

static int archive_entry (
    const tar_header_t *header, archive_entry_t *entry
)
{
    if (!valid_header(header) ||
        !read_octal(header->size,
                    sizeof(header->size),
                    &entry->size))
    {
        return 0;
    }
    if (header->type == '5' && !entry->size)
    {
        entry->type = FS_DIRECTORY;
    }
    else if (header->type == '0' || !header->type)
    {
        entry->type = FS_FILE;
    }
    else
    {
        return 0;
    }
    size_t prefix = field_length(header->prefix,
                                 sizeof(header->prefix));
    size_t name =
        field_length(header->name, sizeof(header->name));
    if (!name || prefix + name + 7 > sizeof(entry->path))
    {
        return 0;
    }
    strcpy(entry->path, "RAM:/");
    char *out = entry->path + 5;
    if (prefix)
    {
        memcpy(out, header->prefix, prefix);
        out += prefix;
        *out++ = '/';
    }
    memcpy(out, header->name, name);
    out += name;
    if (entry->type == FS_DIRECTORY && out[-1] == '/')
    {
        out--;
    }
    *out = 0;
    return valid_path(entry->path + 5);
}

static int copy_entry (
    const archive_entry_t *entry, const uint8_t *contents
)
{
    if (entry->type == FS_DIRECTORY)
    {
        return vfs_create(entry->path, FS_DIRECTORY);
    }
    int fd =
        vfs_open(entry->path,
                 VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE);
    if (fd < 0)
    {
        return fd;
    }
    int64_t written = vfs_write(fd, contents, entry->size);
    int status = vfs_close(fd);
    if (written < 0 || (uint64_t)written != entry->size ||
        status < 0)
    {
        return written < 0  ? (int)written
               : status < 0 ? status
                            : K_IO;
    }
    fd = vfs_open(entry->path, VFS_READ);
    if (fd < 0)
    {
        return fd;
    }

    uint8_t buffer[ARCHIVE_BLOCK];
    uint64_t offset = 0;
    uint64_t left = entry->size;
    while (left)
    {
        size_t chunk =
            left < sizeof(buffer) ? left : sizeof(buffer);
        if (vfs_read(fd, buffer, chunk) != (int64_t)chunk)
        {
            status = K_IO;
            break;
        }
        for (size_t i = 0; i < chunk; i++)
        {
            if (buffer[i] != contents[offset + i])
            {
                status = K_CORRUPT;
                break;
            }
        }
        if (status < 0)
        {
            break;
        }
        offset += chunk;
        left -= chunk;
    }
    int closed = vfs_close(fd);
    return status < 0 ? status : closed;
}

static int walk_archive (
    const uint8_t *archive,
    size_t size,
    size_t budget,
    uint64_t pages,
    int copy
)
{
    for (size_t offset = 0; size - offset >= ARCHIVE_BLOCK;)
    {
        const uint8_t *header = archive + offset;
        if (all_zero(header, ARCHIVE_BLOCK))
        {
            return size - offset >= 2 * ARCHIVE_BLOCK &&
                           all_zero(header, size - offset)
                       ? 0
                       : K_CORRUPT;
        }

        archive_entry_t entry;
        offset += ARCHIVE_BLOCK;
        if (!archive_entry((const void *)header, &entry) ||
            entry.size > size - offset)
        {
            return K_CORRUPT;
        }
        size_t padded = (entry.size + ARCHIVE_BLOCK - 1) &
                        ~(size_t)(ARCHIVE_BLOCK - 1);
        if (padded > size - offset)
        {
            return K_CORRUPT;
        }

        size_t node_cost = ramfs_node_cost();
        size_t data_cost = ramfs_data_cost(entry.size);
        uint64_t data_pages =
            (entry.size + PAGE_SIZE - 1) / PAGE_SIZE;
        if ((entry.size && !data_cost) ||
            data_pages > pages || budget < node_cost ||
            budget - node_cost < data_cost)
        {
            return K_NOMEM;
        }
        budget -= node_cost + data_cost;
        pages -= data_pages;
        if (copy)
        {
            int status =
                copy_entry(&entry, archive + offset);
            if (status < 0)
            {
                return status;
            }
        }
        offset += padded;
    }
    return K_CORRUPT;
}

int runtime_import (
    const boot_info_t *boot
)
{
    const boot_module_t *module = runtime_module(boot);
    if (!module)
    {
        return K_NOENT;
    }
    uint64_t cookie = 0;
    fs_info_t info;
    if (vfs_readdir("RAM:/", &cookie, &info) != 0)
    {
        return K_BUSY;
    }

    // One large free block can satisfy the complete import.
    // Parsing and verification scratch space is on the
    // stack.
    size_t largest = heap_largest_free();
    if (largest < RAM_HEADROOM)
    {
        return K_NOMEM;
    }
    size_t budget = largest - RAM_HEADROOM;
    const uint8_t *archive =
        (const void *)(uintptr_t)module->start;
    size_t size = module->end - module->start;
    uint64_t pages = pmm_available_pages();
    pages = pages > 32 ? pages - 32 : 0;
    int status =
        walk_archive(archive, size, budget, pages, 0);
    if (!status)
    {
        status =
            walk_archive(archive, size, budget, pages, 1);
        if (status < 0)
        {
            ramfs_discard_boot_files();
        }
    }
    if (!status)
    {
        uint64_t reclaimed =
            pmm_release_runtime_module(module);
        serial_write_string(
            "[ RUNTIME ] Boot module pages released "
        );
        serial_write_hex64(reclaimed);
        serial_write_char('\n');
    }
    return status;
}
