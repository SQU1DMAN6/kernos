#include "../include/file_ops.h"
#include "../include/memory.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/system.h"

#define WALK_LIMIT (FS_MAX_PATH / 2)

typedef struct
{
    uint64_t cookie;
    unsigned source_length, target_length;
} frame_t;

static int within (
    const char *parent, const char *child
)
{
    size_t length = strlen(parent);
    return strncmp(parent, child, length) &&
           (parent[length - 1] == '/' || !child[length] ||
            child[length] == '/');
}

static int root_path (
    const char *path
)
{
    return path[strlen(path) - 1] == '/';
}

static int unsafe_leaf (
    const char *path
)
{
    const char *end = path + strlen(path);
    while (end > path && end[-1] == '/')
        end--;
    const char *start = end;
    while (start > path && start[-1] != '/')
        start--;
    return (end - start == 1 && start[0] == '.') ||
           (end - start == 2 && start[0] == '.' &&
            start[1] == '.');
}

static int protects_directory (
    const char *path
)
{
    char cwd[FS_MAX_PATH];
    return root_path(path) || (!sys_pwd(cwd, sizeof(cwd)) &&
                               within(path, cwd));
}

static int append (
    char path[FS_MAX_PATH], const char *name
)
{
    if (!*name || strcmp(name, ".") || strcmp(name, ".."))
        return K_CORRUPT;
    for (const char *c = name; *c; c++)
        if (*c == '/' || *c == ':' ||
            (unsigned char)*c < 32)
            return K_CORRUPT;
    size_t length = strlen(path), count = strlen(name);
    int slash = path[length - 1] != '/';
    if (length + slash + count >= FS_MAX_PATH)
        return K_PATH;
    if (slash)
        path[length++] = '/';
    memcpy(path + length, name, count + 1);
    return 0;
}

static int same_ascii_name (
    const char *a, const char *b
)
{
    while (*a && *b)
    {
        unsigned char x = *a++, y = *b++;
        if (x >= 'a' && x <= 'z')
            x -= 'a' - 'A';
        if (y >= 'a' && y <= 'z')
            y -= 'a' - 'A';
        if (x != y)
            return 0;
    }
    return *a == *b;
}

static int temporary (
    const char *path, char out[FS_MAX_PATH], int open_file
)
{
    static unsigned next;
    static const char digits[] = "0123456789ABCDEF";
    size_t prefix = 0;
    for (size_t i = 0; path[i]; i++)
        if (path[i] == '/')
            prefix = i + 1;
    char name[] = "KRN00000.TMP";
    if (prefix + sizeof(name) > FS_MAX_PATH)
        return K_PATH;
    memcpy(out, path, prefix);
    for (unsigned attempt = 0; attempt < 256; attempt++)
    {
        unsigned index = next++;
        for (unsigned i = 0; i < 5; i++, index >>= 4)
            name[7 - i] = digits[index & 15];
        memcpy(out + prefix, name, sizeof(name));
        // The target itself may not exist yet.
        if (same_ascii_name(path + prefix, name))
            continue;
        if (open_file)
        {
            int fd = sys_open(
                out, VFS_WRITE | VFS_CREATE | VFS_EXCLUSIVE
            );
            if (fd != K_EXISTS)
                return fd;
        }
        else
        {
            fs_info_t info;
            int status = sys_stat(out, &info);
            if (status)
                return status == K_NOENT ? 0 : status;
        }
    }
    return K_NOSPACE;
}

static void clean_temporary (
    const char *path, file_issue_t *issue
)
{
    if (sys_delete(path) < 0)
        strcpy(issue->path, path);
}

static int copy_regular (
    const char *from, const char *to, file_issue_t *issue
)
{
    int source = sys_open(from, VFS_READ);
    if (source < 0)
        return source;
    char scratch[FS_MAX_PATH];
    int dest = temporary(to, scratch, 1);
    if (dest < 0)
    {
        sys_close(source);
        return dest;
    }

    uint8_t buffer[4096];
    int status = 0;
    for (;;)
    {
        int64_t count =
            sys_read(source, buffer, sizeof(buffer));
        if (count <= 0)
        {
            status = count;
            break;
        }
        int64_t written = sys_write(dest, buffer, count);
        if (written != count)
        {
            status = written < 0 ? written : K_IO;
            break;
        }
    }
    int closed = sys_close(source),
        closed_dest = sys_close(dest);
    if (!status)
        status = closed < 0 ? closed : closed_dest;
    if (!status)
        status = sys_rename(scratch, to);
    if (status < 0)
        clean_temporary(scratch, issue);
    return status;
}

static int walk (
    char *source, char *target, file_issue_t *issue
)
{
    // Keep one path per side and only cookies and lengths
    // per level.
    frame_t stack[WALK_LIMIT];
    unsigned depth = 1;
    stack[0] = (frame_t){
        0, strlen(source), target ? strlen(target) : 0};
    int status;
    for (;;)
    {
        frame_t *frame = &stack[depth - 1];
        fs_info_t entry;
        status =
            sys_readdir(source, &frame->cookie, &entry);
        if (status < 0)
            break;
        if (!status)
        {
            if (!target)
                status = sys_rmdir(source);
            if (status < 0 || --depth == 0)
                break;
            frame = &stack[depth - 1];
            source[frame->source_length] = 0;
            if (target)
                target[frame->target_length] = 0;
            else
                frame->cookie = 0; // RAM directory cookies
                                   // are positional.
            continue;
        }

        status = append(source, entry.name);
        if (!status && target)
            status = append(target, entry.name);
        if (status < 0)
            break;
        if (!target && entry.readonly)
        {
            status = K_READONLY;
            break;
        }
        if (entry.type == FS_DIRECTORY)
        {
            if (depth == WALK_LIMIT)
            {
                status = K_PATH;
                break;
            }
            if (target && (status = sys_mkdir(target)) < 0)
                break;
            stack[depth++] =
                (frame_t){0,
                          strlen(source),
                          target ? strlen(target) : 0};
            continue;
        }
        status = target
                     ? copy_regular(source, target, issue)
                     : sys_delete(source);
        if (status < 0)
            break;
        source[frame->source_length] = 0;
        if (target)
            target[frame->target_length] = 0;
        else
            frame->cookie = 0;
    }
    if (status < 0 && !issue->path[0])
        strcpy(issue->path, source);
    return status;
}

static int copy_path (
    char *from,
    char *to,
    fs_type_t type,
    file_issue_t *issue
)
{
    fs_info_t info;
    int status = sys_stat(to, &info);
    if (status != K_NOENT)
        return status < 0 ? status : K_EXISTS;
    if (type == FS_FILE)
        return copy_regular(from, to, issue);
    if (within(from, to))
        return K_INVALID;
    status = sys_mkdir(to);
    if (status < 0)
        return status;
    return walk(from, to, issue);
}

int file_copy (
    const char *from,
    const char *to,
    int recursive,
    file_issue_t *issue
)
{
    char source[FS_MAX_PATH], target[FS_MAX_PATH];
    fs_info_t info;
    int status = sys_path(from, source, 0);
    if (!status)
        status = sys_stat(source, &info);
    if (!status && info.type == FS_DIRECTORY && !recursive)
        status = K_ISDIR;
    if (!status)
        status = sys_path(to, target, 1);
    return status < 0 ? status
                      : copy_path(
                            source, target, info.type, issue
                        );
}

int file_remove (
    const char *path, int recursive, file_issue_t *issue
)
{
    if (!recursive)
        return sys_delete(path);
    if (unsafe_leaf(path))
        return K_INVALID;
    char source[FS_MAX_PATH];
    int status = sys_path(path, source, 0);
    if (status < 0)
        return status;
    if (protects_directory(source))
        return K_BUSY;
    fs_info_t info;
    status = sys_stat(source, &info);
    if (status < 0)
        return status;
    if (info.readonly)
        return K_READONLY;
    return info.type == FS_DIRECTORY
               ? walk(source, 0, issue)
               : sys_delete(source);
}

int file_move (
    const char *from, const char *to, file_issue_t *issue
)
{
    char source[FS_MAX_PATH], target[FS_MAX_PATH];
    int status = sys_path(from, source, 0);
    if (!status)
        status = sys_path(to, target, 1);
    if (status < 0)
        return status;
    if (unsafe_leaf(from) || protects_directory(source))
        return K_BUSY;

    uint32_t first, second;
    vfs_volume(source, &first);
    vfs_volume(target, &second);
    if (first == second)
        return sys_rename(source, to);

    fs_info_t info;
    status = sys_stat(source, &info);
    if (status < 0)
        return status;
    if (info.readonly)
        return K_READONLY;
    status = copy_path(source, target, info.type, issue);
    if (!status)
        status = sys_sync_path(target);
    if (!status)
        status = info.type == FS_FILE
                     ? sys_delete(source)
                     : walk(source, 0, issue);
    return status;
}

int file_save (
    const char *path,
    const void *data,
    size_t size,
    int replace,
    file_issue_t *issue
)
{
    fs_info_t info;
    int status = sys_stat(path, &info);
    int exists = status == 0;
    if (!exists && status != K_NOENT)
        return status;
    if (exists)
    {
        if (info.type != FS_FILE)
            return K_ISDIR;
        if (info.readonly)
            return K_READONLY;
        if (!replace)
            return K_EXISTS;
    }

    char stage[FS_MAX_PATH], backup[FS_MAX_PATH];
    int fd = temporary(path, stage, 1);
    if (fd < 0)
        return fd;
    int64_t written = sys_write(fd, data, size);
    status = sys_close(fd);
    if (written != (int64_t)size)
        status = written < 0 ? written : K_IO;
    if (!status)
        status = sys_sync_path(stage);
    if (!status && exists)
    {
        status = temporary(path, backup, 0);
        if (!status)
            status = sys_rename(path, backup);
    }
    if (status < 0)
    {
        clean_temporary(stage, issue);
        return status;
    }

    status = sys_rename(stage, path);
    if (status < 0)
    {
        if (exists && sys_rename(backup, path) < 0)
            strcpy(issue->path, backup);
        else
            clean_temporary(stage, issue);
        return status;
    }
    status = sys_sync_path(path);
    if (status < 0)
    {
        if (exists)
            strcpy(issue->path, backup);
        return status;
    }
    if (exists)
    {
        clean_temporary(backup, issue);
        // The replacement is already durable. Report a
        // cleanup failure separately.
        if (!issue->path[0] && sys_sync_path(path) < 0)
            strcpy(issue->path, backup);
    }
    return 0;
}
