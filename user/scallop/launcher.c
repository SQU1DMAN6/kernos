#include "../../kernel/include/file_api.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../kernos.h"
#include "desktop.h"

static char path_value[FS_MAX_PATH + 4097];

static int compare (
    const char *a, const char *b
)
{
    for (; *a && *a == *b; a++, b++)
    {
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int elf_suffix (
    const char *name
)
{
    size_t length = strlen(name);
    return length > 4 && strcmp(name + length - 4, ".elf");
}

int executable (
    const char *path
)
{
    int64_t fd = kernos_call(5, (uintptr_t)path, 0, 0);
    if (fd < 0)
    {
        return 0;
    }
    uint8_t magic[4] = {0};
    int64_t count =
        kernos_call(6, fd, magic, sizeof(magic));
    kernos_call(7, fd, 0, 0);
    return count == 4 && magic[0] == 0x7F &&
           magic[1] == 'E' && magic[2] == 'L' &&
           magic[3] == 'F';
}

static void directory (
    desktop_t *d, const char *path
)
{
    const size_t prefix = strlen(path);
    file_directory_t entry = {
        .header = FILE_REQUEST(file_directory_t),
        .path = (uintptr_t)path};
    // Match the shell's suffix precedence inside each PATH
    // entry.
    for (int suffix = 1; suffix >= 0; suffix--)
    {
        entry.cookie = 0;
        while (d->app_count < APP_LIMIT &&
               kernos_call(USER_FILE_V1,
                           FILE_READ_DIRECTORY,
                           &entry,
                           sizeof(entry)) > 0)
        {
            if (entry.type != FS_FILE ||
                elf_suffix(entry.name) != suffix ||
                prefix + strlen(entry.name) + 2 >
                    FS_MAX_PATH)
            {
                continue;
            }
            app_t candidate = {0};
            strcpy(candidate.name, entry.name);
            if (suffix)
            {
                candidate.name[strlen(entry.name) - 4] = 0;
            }
            if (strcmp(candidate.name, "scallop") ||
                strcmp(candidate.name, "storage-init"))
            {
                continue;
            }
            unsigned i = 0;
            while (i < d->app_count &&
                   !strcmp(d->apps[i].name, candidate.name))
            {
                i++;
            }
            if (i < d->app_count)
            {
                continue;
            }
            strcpy(candidate.path, path);
            size_t start = prefix;
            if (start && candidate.path[start - 1] != '/')
            {
                candidate.path[start++] = '/';
            }
            strcpy(candidate.path + start, entry.name);
            if (metadata_claims(candidate.name))
            {
                continue;
            }
            // Extensionless names are candidates only when
            // they are ELF files.
            if (!suffix && !executable(candidate.path))
            {
                continue;
            }
            d->apps[d->app_count++] = candidate;
        }
    }
}

int discover (
    desktop_t *d
)
{
    file_path_snapshot_t request = {
        .header = FILE_REQUEST(file_path_snapshot_t),
        .address = (uintptr_t)path_value,
        .capacity = sizeof(path_value)};
    int64_t result = kernos_call(USER_FILE_V1,
                                 FILE_PATH_SNAPSHOT,
                                 &request,
                                 sizeof(request));
    d->app_count = 0;
    metadata_discover(d);
    if (result < 0)
    {
        return result;
    }
    char *line = path_value;
    while (*line && *line != '\n')
    {
        line++;
    }
    while (*line)
    {
        char *start = ++line;
        while (*line && *line != '\n')
        {
            line++;
        }
        char end = *line;
        *line = 0;
        if (*start)
        {
            directory(d, start);
        }
        *line = end;
    }
    for (unsigned i = 1; i < d->app_count; i++)
    {
        app_t item = d->apps[i];
        unsigned j = i;
        while (j &&
               compare(d->apps[j - 1].name, item.name) > 0)
        {
            d->apps[j] = d->apps[j - 1];
            j--;
        }
        d->apps[j] = item;
    }
    return 0;
}

const char *child_name (
    const desktop_t *d, uint64_t pid
)
{
    for (unsigned i = 0; i < WINDOW_LIMIT; i++)
    {
        if (d->children[i].pid == pid)
        {
            return d->children[i].name;
        }
    }
    return "Application";
}
