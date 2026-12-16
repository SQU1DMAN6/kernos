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

static int temporary_ext (
    const char *path,
    char out[FS_MAX_PATH],
    int open_file,
    const char *extension
)
{
    static unsigned next;
    static const char digits[] = "0123456789ABCDEF";
    size_t prefix = 0;
    for (size_t i = 0; path[i]; i++)
        if (path[i] == '/')
            prefix = i + 1;
    char name[] = "KRN00000.TMP";
    memcpy(name + 9, extension, 3);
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

static int temporary (
    const char *path, char out[FS_MAX_PATH], int open_file
)
{
    return temporary_ext(path, out, open_file, "TMP");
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
    status = vfs_check_remove_tree(source);
    if (status < 0)
    {
        return status;
    }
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

static int destination_status (
    const char *path, int replace, int *exists
)
{
    fs_info_t info;
    int status = sys_stat(path, &info);
    *exists = status == 0;
    if (!*exists)
    {
        return status == K_NOENT ? 0 : status;
    }
    if (info.type != FS_FILE)
    {
        return K_ISDIR;
    }
    if (info.readonly)
    {
        return K_READONLY;
    }
    return replace ? 0 : K_EXISTS;
}

int file_stage_begin (
    file_stage_t *stage,
    const char *path,
    int replace,
    uint64_t expected_revision
)
{
    if (stage->active)
    {
        return K_BUSY;
    }
    uint64_t revision;
    int status = vfs_revision(path, &revision);
    if (status < 0 || (expected_revision &&
                       expected_revision != revision))
    {
        return status < 0 ? status : K_CHANGED;
    }
    int exists;
    status = destination_status(path, replace, &exists);
    if (status < 0)
    {
        return status;
    }
    status = temporary(path, stage->temporary, 1);
    if (status < 0)
    {
        return status;
    }
    stage->descriptor = status;
    stage->active = 1;
    stage->replace = replace;
    strcpy(stage->destination, path);
    return vfs_revision(path, &stage->revision);
}

static int check_revision (
    const file_stage_t *stage
)
{
    uint64_t revision;
    int status =
        vfs_revision(stage->destination, &revision);
    if (status < 0)
    {
        return status;
    }
    return revision == stage->revision ? 0 : K_CHANGED;
}

int64_t file_stage_append (
    file_stage_t *stage, const void *data, size_t size
)
{
    if (!stage->active)
    {
        return K_INVALID;
    }
    int status = check_revision(stage);
    if (status < 0)
    {
        return status;
    }
    int64_t count =
        sys_write(stage->descriptor, data, size);
    if (count != (int64_t)size)
    {
        return count < 0 ? count : K_IO;
    }
    status =
        vfs_revision(stage->destination, &stage->revision);
    return status < 0 ? status : count;
}

int file_stage_abort (
    file_stage_t *stage, file_issue_t *issue
)
{
    if (!stage->active)
    {
        return K_INVALID;
    }
    stage->active = 0;
    int status = sys_close(stage->descriptor);
    clean_temporary(stage->temporary, issue);
    return status < 0 ? status : issue->path[0] ? K_IO : 0;
}

static int write_text (
    int fd, const char *text
)
{
    size_t length = strlen(text);
    int64_t written = sys_write(fd, text, length);
    return written < 0                 ? written
           : (size_t)written == length ? 0
                                       : K_IO;
}

static int close_written (
    int fd, int status
)
{
    int closed = sys_close(fd);
    return status ? status : closed;
}

static int write_recovery (
    const file_stage_t *stage,
    const char *backup,
    char record[FS_MAX_PATH],
    file_issue_t *issue
)
{
    int fd =
        temporary_ext(stage->destination, record, 1, "REC");
    if (fd < 0)
    {
        return fd;
    }
    const char *lines[] = {
        stage->destination, stage->temporary, backup};
    int status = write_text(fd, "KERNOS-REPLACE-1\n");
    for (size_t i = 0;
         !status && i < sizeof(lines) / sizeof(*lines);
         i++)
    {
        const char *local = lines[i];
        if (*local)
        {
            while (*local != ':')
            {
                local++;
            }
            local++;
        }
        status = write_text(fd, local);
        if (!status)
        {
            status = write_text(fd, "\n");
        }
    }
    status = close_written(fd, status);
    if (status < 0)
    {
        clean_temporary(record, issue);
    }
    return status;
}

static int mark_published (
    const char *record
)
{
    int fd = sys_open(record, VFS_WRITE | VFS_APPEND);
    return fd < 0 ? fd
                  : close_written(
                        fd, write_text(fd, "published\n")
                    );
}

int file_stage_commit (
    file_stage_t *stage, file_issue_t *issue
)
{
    if (!stage->active)
    {
        return K_INVALID;
    }
    int status = check_revision(stage);
    if (status < 0)
    {
        file_stage_abort(stage, issue);
        return status;
    }
    stage->active = 0;
    status = sys_close(stage->descriptor);
    if (!status)
    {
        status = sys_sync_path(stage->temporary);
    }
    int exists = 0;
    if (!status)
    {
        status = destination_status(stage->destination,
                                    stage->replace,
                                    &exists);
    }
    char backup[FS_MAX_PATH] = {0};
    char record[FS_MAX_PATH] = {0};
    if (!status && exists)
    {
        status = temporary(stage->destination, backup, 0);
    }
    if (!status && stage->record_recovery)
    {
        status =
            write_recovery(stage, backup, record, issue);
    }
    if (status < 0)
    {
        clean_temporary(stage->temporary, issue);
        return status;
    }

    status =
        exists ? sys_rename(stage->destination, backup) : 0;
    if (status < 0)
    {
        if (record[0])
        {
            strcpy(issue->path, record);
        }
        else
        {
            clean_temporary(stage->temporary, issue);
        }
        return status;
    }
    status =
        sys_rename(stage->temporary, stage->destination);
    if (status < 0)
    {
        if (record[0])
        {
            strcpy(issue->path, record);
        }
        else if (exists &&
                 sys_rename(backup, stage->destination) < 0)
        {
            strcpy(issue->path, backup);
        }
        else
        {
            clean_temporary(stage->temporary, issue);
        }
        return status;
    }
    status = sys_sync_path(stage->destination);
    if (!status && record[0])
    {
        status = mark_published(record);
    }
    if (status < 0)
    {
        if (record[0] || exists)
        {
            strcpy(issue->path,
                   record[0] ? record : backup);
        }
        return status;
    }
    if (exists)
    {
        clean_temporary(backup, issue);
        if (!issue->path[0] &&
            sys_sync_path(stage->destination) < 0)
        {
            strcpy(issue->path, backup);
        }
    }
    if (record[0] && !issue->path[0])
    {
        clean_temporary(record, issue);
        if (!issue->path[0] &&
            sys_sync_path(stage->destination) < 0)
        {
            strcpy(issue->path, record);
        }
    }
    return 0;
}

int file_save (
    const char *path,
    const void *data,
    size_t size,
    int replace,
    file_issue_t *issue
)
{
    file_stage_t stage = {0};
    int status = file_stage_begin(&stage, path, replace, 0);
    if (status < 0)
    {
        return status;
    }
    int64_t written = file_stage_append(&stage, data, size);
    if (written < 0)
    {
        file_stage_abort(&stage, issue);
        return written;
    }
    return file_stage_commit(&stage, issue);
}
