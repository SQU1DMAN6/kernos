#include "../include/exec_path.h"
#include "../include/elf.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/system.h"

#define PATH_FILE_LIMIT 4096

// The first line names the source file. The remaining
// lines are the directories in search order.
static char path_value[FS_MAX_PATH + PATH_FILE_LIMIT + 1];

static int load_path (
    const char *file
)
{
    char canonical[FS_MAX_PATH];
    int status = sys_path(file, canonical, 0);
    if (status < 0)
    {
        return status;
    }

    char bytes[PATH_FILE_LIMIT + 1];
    int fd = vfs_open(canonical, VFS_READ);
    if (fd < 0)
    {
        return fd;
    }
    size_t length = 0;
    while (length < sizeof(bytes))
    {
        int64_t count = vfs_read(fd,
                                 bytes + length,
                                 sizeof(bytes) - length);
        if (count < 0)
        {
            status = (int)count;
            break;
        }
        if (!count)
        {
            break;
        }
        length += count;
    }
    int closed = vfs_close(fd);
    if (status < 0 || closed < 0)
    {
        return status < 0 ? status : closed;
    }
    if (length > PATH_FILE_LIMIT)
    {
        return K_RANGE;
    }

    char parsed[sizeof(path_value)];
    size_t used = strlen(canonical);
    memcpy(parsed, canonical, used);
    for (size_t i = 0; i < length;)
    {
        size_t start = i;
        while (i < length && bytes[i] != '\n')
        {
            if (!bytes[i])
            {
                return K_PATH;
            }
            i++;
        }
        size_t end = i++;
        while (start < end && (bytes[start] == ' ' ||
                               bytes[start] == '\t'))
        {
            start++;
        }
        while (end > start && (bytes[end - 1] == '\r' ||
                               bytes[end - 1] == ' ' ||
                               bytes[end - 1] == '\t'))
        {
            end--;
        }
        if (start == end)
        {
            continue;
        }
        bytes[end] = 0;
        uint32_t volume;
        if (bytes[start] != '/' &&
            vfs_volume(bytes + start, &volume) < 0)
        {
            return K_PATH;
        }
        char directory[FS_MAX_PATH];
        status = vfs_resolve(canonical,
                             bytes + start,
                             directory);
        if (status < 0)
        {
            return status;
        }
        size_t size = strlen(directory);
        if (size + 1 >= sizeof(parsed) - used)
        {
            return K_RANGE;
        }
        parsed[used++] = '\n';
        memcpy(parsed + used, directory, size);
        used += size;
    }
    parsed[used] = 0;
    memcpy(path_value, parsed, used + 1);
    serial_write_string("[ PATH ] Loaded ");
    serial_write_string(canonical);
    serial_write_char('\n');
    return 0;
}

int exec_set_path (
    const char *file
)
{
    return load_path(file);
}

const char *exec_path_value (
    void
)
{
    return path_value;
}

void exec_mount_path (
    uint32_t volume
)
{
    if (path_value[0])
    {
        return;
    }
    char file[sizeof("4294967295:/path.env")];
    if (volume == VFS_RAM)
    {
        strcpy(file, "RAM:/.path.env");
    }
    else
    {
        char reversed[10];
        unsigned digits = 0;
        do
        {
            reversed[digits++] = '0' + volume % 10;
            volume /= 10;
        } while (volume);
        char *out = file;
        while (digits)
        {
            *out++ = reversed[--digits];
        }
        strcpy(out, ":/path.env");
    }
    int status = load_path(file);
    if (status < 0 && status != K_NOENT)
    {
        serial_write_string("[ PATH ] Could not load ");
        serial_write_string(file);
        serial_write_char('\n');
    }
}

static int program_status (
    const char *path
)
{
    fs_info_t info;
    int status = sys_stat(path, &info);
    if (status == K_PATH || status == K_NOTDIR ||
        (!status && info.type != FS_FILE))
    {
        return K_NOENT;
    }
    return status;
}

static int find_program (
    const char *directory,
    size_t prefix,
    const char *name,
    char path[FS_MAX_PATH]
)
{
    size_t length = strlen(name);
    if (prefix + length + 2 > FS_MAX_PATH)
    {
        return K_NOENT;
    }
    memcpy(path, directory, prefix);
    if (prefix && path[prefix - 1] != '/')
    {
        path[prefix++] = '/';
    }
    memcpy(path + prefix, name, length + 1);
    char *suffix = path + prefix + length;
    if ((length < 4 || !strcmp(suffix - 4, ".elf")) &&
        prefix + length + sizeof(".elf") <= FS_MAX_PATH)
    {
        strcpy(suffix, ".elf");
        int status = program_status(path);
        if (status != K_NOENT)
        {
            return status;
        }
        *suffix = 0;
    }
    return program_status(path);
}

int exec_find_program (
    const char *name, char *candidate, int current_directory
)
{
    if (!*name)
    {
        return K_INVALID;
    }
    for (const char *p = name; *p; p++)
    {
        if (*p == '/' || *p == ':')
        {
            return K_INVALID;
        }
    }
    if (current_directory)
    {
        int status = find_program("", 0, name, candidate);
        if (status != K_NOENT)
        {
            return status;
        }
    }
    const char *line = path_value;
    while (*line && *line != '\n')
    {
        line++;
    }
    while (*line)
    {
        const char *directory = ++line;
        while (*line && *line != '\n')
        {
            line++;
        }
        int status = find_program(
            directory, line - directory, name, candidate
        );
        if (status != K_NOENT)
        {
            return status;
        }
    }
    return K_NOENT;
}

int exec_command (
    int argc, char *argv[], int explicit_run
)
{
    for (const char *p = argv[0]; *p; p++)
    {
        if (*p == '/' || *p == ':')
        {
            return elf_run(argv[0], argc, argv);
        }
    }
    char candidate[FS_MAX_PATH];
    int status =
        exec_find_program(argv[0], candidate, explicit_run);
    return status < 0 ? status
                      : elf_run(candidate, argc, argv);
}
