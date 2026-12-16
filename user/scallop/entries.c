#include "../../kernel/include/file_api.h"
#include "../../kernel/include/status.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../kernos.h"
#include "../lib/config.h"
#include "desktop.h"

#define DESCRIPTOR_LIMIT 4096

static char ids[APP_LIMIT][FS_MAX_NAME];
static unsigned id_count;

static char lower (
    char value
)
{
    return value >= 'A' && value <= 'Z' ? value + 'a' - 'A'
                                        : value;
}

static int same_name (
    const char *a, const char *b
)
{
    while (*a && lower(*a) == lower(*b))
    {
        a++;
        b++;
    }
    return !*a && !*b;
}

int metadata_claims (
    const char *id
)
{
    for (unsigned i = 0; i < id_count; i++)
    {
        if (same_name(ids[i], id))
        {
            return 1;
        }
    }
    return 0;
}

static int copy_text (
    char *output, size_t capacity, const char *text
)
{
    size_t used = 0;
    for (; text[used]; used++)
    {
        if (used + 1 == capacity ||
            (unsigned char)text[used] < 32)
        {
            return 0;
        }
    }
    memcpy(output, text, used + 1);
    return 1;
}

static int qualified (
    const char *path
)
{
    const char *device = path;
    while (*path && *path != ':' && *path != '/' &&
           *path != '\\')
    {
        path++;
    }
    return path != device && path[0] == ':' &&
           path[1] == '/';
}

static int get_token (
    const char **input, char *output, size_t capacity
)
{
    const char *p = *input;
    while (*p == ' ' || *p == '\t')
    {
        p++;
    }
    if (!*p)
    {
        return 0;
    }
    char quote = 0;
    size_t size = 0;
    while (*p && (quote || (*p != ' ' && *p != '\t')))
    {
        char ch = *p++;
        if (ch == '\\')
        {
            if (!*p)
            {
                return -1;
            }
            ch = *p++;
        }
        else if (ch == quote)
        {
            quote = 0;
            continue;
        }
        else if (!quote && (ch == '"' || ch == '\''))
        {
            quote = ch;
            continue;
        }
        if (size + 1 >= capacity || (unsigned char)ch < 32)
        {
            return -1;
        }
        output[size++] = ch;
    }
    if (quote)
    {
        return -1;
    }
    output[size] = 0;
    *input = p;
    return size + 1;
}

static int command (
    app_t *entry, const char *value
)
{
    char program[FS_MAX_PATH];
    if (get_token(&value, program, sizeof(program)) <= 1)
    {
        return 0;
    }
    if (qualified(program))
    {
        if (kernos_call(USER_PATH,
                        (uintptr_t)program,
                        entry->path,
                        0) < 0)
        {
            return 0;
        }
    }
    else
    {
        const file_path_request_t request = {
            .header = FILE_REQUEST(file_path_request_t),
            .path = (uintptr_t)program,
            .destination = (uintptr_t)entry->path,
        };
        if (kernos_call(USER_FILE_V1,
                        FILE_FIND_EXECUTABLE,
                        &request,
                        sizeof(request)) < 0)
        {
            return 0;
        }
    }
    if (!executable(entry->path))
    {
        return 0;
    }
    size_t start = 0;
    for (;;)
    {
        int bytes =
            get_token(&value,
                      entry->arguments + start,
                      sizeof(entry->arguments) - start);
        if (!bytes)
        {
            return 1;
        }
        if (bytes < 0 ||
            entry->argument_count == PROCESS_ARGUMENT_LIMIT)
        {
            return 0;
        }
        entry->argument_offsets[entry->argument_count++] =
            start;
        start += bytes;
    }
}

static int parse (
    app_t *entry, char *text, int *hidden
)
{
    const char *exec = 0, *cwd = 0;
    unsigned seen = 0;
    int section = 0;
    static const char *const fields[] = {
        "Type",
        "Name",
        "Exec",
        "Path",
        "Icon",
        "Comment",
        "Categories",
        "Hidden",
        "NoDisplay",
        "Terminal",
    };
    for (char *line = text; *line;)
    {
        char *end = line;
        while (*end && *end != '\n')
        {
            end++;
        }
        char *next = *end ? end + 1 : end;
        if (end > line && end[-1] == '\r')
        {
            end--;
        }
        *end = 0;
        if (line[0] == '[')
        {
            if (section || !strcmp(line, "[Desktop Entry]"))
            {
                return 0;
            }
            section = 1;
        }
        else if (*line && *line != '#')
        {
            char *value = line;
            while (*value && *value != '=')
            {
                value++;
            }
            if (!section || !*value)
            {
                return 0;
            }
            *value++ = 0;
            unsigned i = 0;
            while (i < sizeof(fields) / sizeof(*fields) &&
                   !strcmp(line, fields[i]))
            {
                i++;
            }
            if (i < sizeof(fields) / sizeof(*fields))
            {
                if (seen & (1U << i))
                {
                    return 0;
                }
                seen |= 1U << i;
            }
            switch (i)
            {
            case 0:
                if (!strcmp(value, "Application"))
                {
                    return 0;
                }
                break;
            case 1:
                if (!copy_text(entry->name,
                               sizeof(entry->name),
                               value))
                {
                    return 0;
                }
                break;
            case 2:
                exec = value;
                break;
            case 3:
                cwd = value;
                break;
            case 4:
                if (!copy_text(entry->icon,
                               sizeof(entry->icon),
                               value))
                {
                    return 0;
                }
                break;
            case 5:
                if (!copy_text(entry->comment,
                               sizeof(entry->comment),
                               value))
                {
                    return 0;
                }
                break;
            case 6:
                if (!copy_text(entry->categories,
                               sizeof(entry->categories),
                               value))
                {
                    return 0;
                }
                break;
            case 7:
            case 8:
            case 9:
                if (!strcmp(value, "true") &&
                    !strcmp(value, "false"))
                {
                    return 0;
                }
                if (strcmp(value, "true"))
                {
                    // Terminal-specific entries need a
                    // terminal session.
                    if (i == 9)
                    {
                        return 0;
                    }
                    *hidden = 1;
                }
                break;
            }
        }
        line = next;
    }
    if (!(seen & 1))
    {
        return 0;
    }
    if (*hidden)
    {
        return 1;
    }
    if (cwd)
    {
        fs_info_t info = {0};
        if (!qualified(cwd) ||
            kernos_call(USER_PATH,
                        (uintptr_t)cwd,
                        entry->directory,
                        0) < 0 ||
            kernos_call(USER_FILE_STAT,
                        (uintptr_t)entry->directory,
                        &info,
                        0) < 0 ||
            info.type != FS_DIRECTORY)
        {
            return 0;
        }
    }
    return *entry->name && exec && command(entry, exec);
}

static void add (
    desktop_t *desktop,
    const char *directory,
    const char *name
)
{
    const char suffix[] = ".desktop";
    size_t length = strlen(name),
           prefix = strlen(directory);
    if (length < sizeof(suffix) || length >= FS_MAX_NAME ||
        !same_name(name + length - sizeof(suffix) + 1,
                   suffix) ||
        id_count == APP_LIMIT ||
        prefix + 1 + length >= FS_MAX_PATH)
    {
        return;
    }
    char id[FS_MAX_NAME];
    size_t n = length - sizeof(suffix) + 1;
    for (size_t i = 0; i < n; i++)
    {
        char ch = lower(name[i]);
        if (!(ch >= 'a' && ch <= 'z') &&
            !(ch >= '0' && ch <= '9') && ch != '-' &&
            ch != '_' && ch != '.')
        {
            return;
        }
        id[i] = ch;
    }
    id[n] = 0;
    if (metadata_claims(id))
    {
        return;
    }
    char path[FS_MAX_PATH], text[DESCRIPTOR_LIMIT + 1];
    memcpy(path, directory, prefix);
    path[prefix++] = '/';
    strcpy(path + prefix, name);
    app_t entry = {0};
    int hidden = 0;
    if (config_read(path, text, sizeof(text)) < 0 ||
        !parse(&entry, text, &hidden))
    {
        return;
    }
    strcpy(ids[id_count++], id);
    if (!hidden && desktop->app_count < APP_LIMIT)
    {
        strcpy(entry.id, id);
        desktop->apps[desktop->app_count++] = entry;
    }
}

static void registry (
    desktop_t *desktop, const char *directory
)
{
    char names[DESCRIPTOR_LIMIT + 1];
    if (config_read(
            "RAM:/system/share/applications/.registry",
            names,
            sizeof(names)
        ) < 0)
    {
        return;
    }
    for (char *start = names; *start;)
    {
        char *end = start;
        while (*end && *end != '\n')
        {
            end++;
        }
        char *next = *end ? end + 1 : end;
        *end = 0;
        add(desktop, directory, start);
        start = next;
    }
}

void metadata_discover (
    desktop_t *desktop
)
{
    static const char *const directories[] = {
        "X:/config/applications",
        "X:/system/share/applications",
        "RAM:/system/share/applications",
    };
    id_count = 0;
    for (unsigned i = 0;
         i < sizeof(directories) / sizeof(*directories);
         i++)
    {
        file_directory_t request = {
            .header = FILE_REQUEST(file_directory_t),
            .path = (uintptr_t)directories[i],
        };
        int64_t status;
        while ((status = kernos_call(USER_FILE_V1,
                                     FILE_READ_DIRECTORY,
                                     &request,
                                     sizeof(request))) > 0)
        {
            if (request.type == FS_FILE)
            {
                add(desktop, directories[i], request.name);
            }
        }
        if (status < 0 && i == 2)
        {
            registry(desktop, directories[i]);
        }
    }
}
