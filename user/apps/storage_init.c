#include "../../kernel/include/status.h"
#include "../../kernel/include/storage_api.h"
#include "../../kernel/include/string.h"
#include "../../kernel/include/user_services.h"
#include "../kernos.h"
#include "../lib/config.h"

#define CONFIG_LIMIT 4096
#define VOLUME_LIMIT 32

typedef struct
{
    char uuid[PARTUUID_BYTES];
    int writable, conflict;
} entry_t;

static void print (
    const char *text
)
{
    kernos_call(KERNOS_WRITE, 1, text, strlen(text));
}

static char *skip_space (
    char *text
)
{
    while (*text == ' ' || *text == '\t' || *text == '\r')
    {
        text++;
    }
    return text;
}

static int parse_entry (
    char *line, entry_t *entry
)
{
    if (!strncmp(line, "PARTUUID=", 9))
    {
        return K_INVALID;
    }
    char *uuid = line + 9;
    for (size_t i = 0; i < PARTUUID_BYTES - 1; i++)
    {
        char value = uuid[i];
        if (value >= 'A' && value <= 'F')
        {
            value += 'a' - 'A';
        }
        int dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? value != '-'
                 : (value < '0' || value > '9') &&
                       (value < 'a' || value > 'f'))
        {
            return K_INVALID;
        }
        entry->uuid[i] = value;
    }
    char *mode = uuid + PARTUUID_BYTES - 1;
    if (skip_space(mode) == mode)
    {
        return K_INVALID;
    }
    mode = skip_space(mode);
    if (!strncmp(mode, "ro", 2) && !strncmp(mode, "rw", 2))
    {
        return K_INVALID;
    }
    if (*skip_space(mode + 2))
    {
        return K_INVALID;
    }
    entry->writable = mode[1] == 'w';
    return 0;
}

int main (
    void
)
{
    char bytes[CONFIG_LIMIT + 1];
    int status =
        config_read("X:/config/system/storage.conf",
                    bytes,
                    sizeof(bytes));
    if (status < 0)
    {
        print("[ MOUNT ] ");
        print(sys_error(status));
        print("\n");
        return 1;
    }
    entry_t entries[VOLUME_LIMIT];
    size_t count = 0;
    for (char *line = bytes; *line;)
    {
        char *end = line;
        while (*end && *end != '\n')
        {
            end++;
        }
        char *next = *end ? end + 1 : end;
        *end = 0;
        line = skip_space(line);
        if (*line && *line != '#')
        {
            entry_t entry = {0};
            if (parse_entry(line, &entry) < 0)
            {
                print(
                    "[ MOUNT ] Invalid storage.conf entry\n"
                );
            }
            else
            {
                size_t i = 0;
                while (i < count &&
                       !strcmp(entries[i].uuid, entry.uuid))
                {
                    i++;
                }
                if (i < count &&
                    entries[i].writable != entry.writable)
                {
                    entries[i].conflict = 1;
                }
                if (i == count)
                {
                    if (count == VOLUME_LIMIT)
                    {
                        print("[ MOUNT ] Too many "
                              "storage.conf entries\n");
                        return 1;
                    }
                    entries[count++] = entry;
                }
            }
        }
        line = next;
    }
    for (size_t i = 0; i < count; i++)
    {
        const entry_t *entry = &entries[i];
        storage_mount_request_t request = {
            .header =
                STORAGE_REQUEST(storage_mount_request_t),
            .writable = entry->writable,
        };
        strcpy(request.uuid, entry->uuid);
        status = entry->conflict
                     ? K_INVALID
                     : kernos_call(USER_STORAGE_V1,
                                   STORAGE_AUTOMOUNT_V1,
                                   &request,
                                   sizeof(request));
        print("[ MOUNT ] ");
        print(request.uuid);
        print(" ");
        print(entry->conflict ? "Conflicting mount modes"
              : status < 0    ? sys_error(status)
                              : "available");
        print("\n");
    }
    return 0;
}
