#include "../include/system.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/terminal.h"

static char cwd[FS_MAX_PATH] = "RAM:/";

static int protects_cwd (
    const char *path
)
{
    char actual[FS_MAX_PATH];
    if (vfs_realpath(path, actual) < 0)
        return 0;
    int size = strlen(actual);
    return strncmp(cwd, actual, size) &&
           (actual[size - 1] == '/' || !cwd[size] ||
            cwd[size] == '/');
}

static int canonical_path (
    const char *path, char *out, int allow_missing
)
{
    int status = vfs_realpath(path, out);
    if (status != K_NOENT || !allow_missing)
        return status;

    char parent[FS_MAX_PATH];
    strcpy(parent, path);
    char *leaf = parent;
    for (char *p = parent; *p; p++)
        if (*p == '/')
            leaf = p + 1;
    size_t leaf_offset = leaf - parent;
    if (leaf[-2] == ':')
        *leaf = 0;
    else
        leaf[-1] = 0;

    fs_info_t info;
    status = vfs_stat(parent, &info);
    if (status < 0)
        return status;
    if (info.type != FS_DIRECTORY)
        return K_NOTDIR;
    status = vfs_realpath(parent, out);
    if (status < 0)
        return status;
    size_t length = strlen(out);
    if (length + (out[length - 1] != '/') +
            strlen(path + leaf_offset) >=
        FS_MAX_PATH)
        return K_PATH;
    if (out[length - 1] != '/')
        out[length++] = '/';
    strcpy(out + length, path + leaf_offset);
    return 0;
}

int64_t sys_dispatch (
    unsigned number, uintptr_t a, uintptr_t b, uintptr_t c
)
{
    switch (number)
    {
    case SYS_READ:
        return a > INT32_MAX ? K_INVALID
                             : vfs_read(a, (void *)b, c);
    case SYS_WRITE:
        return a > INT32_MAX
                   ? K_INVALID
                   : vfs_write(a, (const void *)b, c);
    case SYS_CLOSE:
        return a > INT32_MAX ? K_INVALID : vfs_close(a);
    case SYS_DISK_LIST:
        return storage_list(a, (storage_info_t *)b);
    case SYS_MOUNT:
        return a >= VFS_RAM || b > 1 ? K_PARTITION
                                     : storage_mount(a, b);
    case SYS_UMOUNT:
    {
        uint32_t volume;
        if (a >= VFS_RAM)
            return K_PARTITION;
        if (vfs_volume(cwd, &volume) == 0 && volume == a)
            return K_BUSY;
        return storage_unmount(a);
    }
    case SYS_SYNC:
        return vfs_sync();
    case SYS_PWD:
    {
        size_t size = strlen(cwd) + 1;
        if (!a || b < size)
            return K_RANGE;
        memcpy((void *)a, cwd, size);
        return 0;
    }
    case SYS_TERMINAL_WRITE:
        return terminal_write((const void *)a, b);
    case SYS_TERMINAL_READ:
        return terminal_read((char *)a, b);
    case SYS_TERMINAL_CLEAR:
        clear_screen();
        return 0;
    case SYS_TERMINAL_SCROLL:
        terminal_scroll((int)a);
        return 0;
    case SYS_TERMINAL_STATE:
        return terminal_get_state((terminal_state_t *)a);
    case SYS_TERMINAL_ALTERNATE:
        return a > 1 ? K_INVALID : terminal_alternate(a);
    case SYS_TERMINAL_PRESENT:
        return terminal_present(
            (const char *)a, b, (const terminal_cursor_t *)c
        );
    case SYS_TERMINAL_KEY:
        return terminal_read_key();
    case SYS_TERMINAL_FONT:
        return a > UINT32_MAX ? K_INVALID
                              : terminal_set_font(a);
    default:
        break;
    }

    if (number != SYS_OPEN && number != SYS_PATH &&
        number != SYS_SYNC_PATH &&
        (number < SYS_CREATE || number > SYS_CHDIR))
        return K_UNSUPPORTED;

    char path[FS_MAX_PATH];
    int status = vfs_resolve(cwd, (const char *)a, path);
    if (status < 0)
        return status;
    switch (number)
    {
    case SYS_PATH:
        return !b || c > 1
                   ? K_INVALID
                   : canonical_path(path, (char *)b, c);
    case SYS_SYNC_PATH:
        return vfs_sync_path(path);
    case SYS_OPEN:
        return b > UINT32_MAX ? K_INVALID
                              : vfs_open(path, b);
    case SYS_CREATE:
        return vfs_create(path, FS_FILE);
    case SYS_MKDIR:
        return vfs_create(path, FS_DIRECTORY);
    case SYS_DELETE:
        return vfs_remove(path, FS_FILE);
    case SYS_RMDIR:
        return protects_cwd(path)
                   ? K_BUSY
                   : vfs_remove(path, FS_DIRECTORY);
    case SYS_STAT:
        return vfs_stat(path, (fs_info_t *)b);
    case SYS_READDIR:
        return vfs_readdir(path,
                           (uint64_t *)b,
                           (fs_info_t *)c);
    case SYS_RENAME:
    {
        char target[FS_MAX_PATH];
        status = vfs_resolve(cwd, (const char *)b, target);
        if (status < 0)
            return status;
        return protects_cwd(path)
                   ? K_BUSY
                   : vfs_rename(path, target);
    }
    case SYS_CHDIR:
    {
        fs_info_t info;
        status = vfs_stat(path, &info);
        if (status < 0)
            return status;
        if (info.type != FS_DIRECTORY)
            return K_NOTDIR;
        char actual[FS_MAX_PATH];
        status = vfs_realpath(path, actual);
        if (!status)
            strcpy(cwd, actual);
        return status;
    }
    default:
        return K_UNSUPPORTED;
    }
}

#define CALL(service, a, b, c)                             \
    sys_dispatch(service,                                  \
                 (uintptr_t)(a),                           \
                 (uintptr_t)(b),                           \
                 (uintptr_t)(c))

int sys_open (
    const char *path, unsigned flags
)
{
    return CALL(SYS_OPEN, path, flags, 0);
}
int64_t sys_read (
    int fd, void *buf, size_t n
)
{
    return CALL(SYS_READ, fd, buf, n);
}
int64_t sys_write (
    int fd, const void *buf, size_t n
)
{
    return CALL(SYS_WRITE, fd, buf, n);
}
int sys_close (
    int fd
)
{
    return CALL(SYS_CLOSE, fd, 0, 0);
}
int sys_create (
    const char *p
)
{
    return CALL(SYS_CREATE, p, 0, 0);
}
int sys_delete (
    const char *p
)
{
    return CALL(SYS_DELETE, p, 0, 0);
}
int sys_mkdir (
    const char *p
)
{
    return CALL(SYS_MKDIR, p, 0, 0);
}
int sys_rmdir (
    const char *p
)
{
    return CALL(SYS_RMDIR, p, 0, 0);
}
int sys_rename (
    const char *a, const char *b
)
{
    return CALL(SYS_RENAME, a, b, 0);
}
int sys_stat (
    const char *p, fs_info_t *i
)
{
    return CALL(SYS_STAT, p, i, 0);
}
int sys_readdir (
    const char *p, uint64_t *c, fs_info_t *i
)
{
    return CALL(SYS_READDIR, p, c, i);
}
int sys_chdir (
    const char *p
)
{
    return CALL(SYS_CHDIR, p, 0, 0);
}
int sys_pwd (
    char *p, size_t n
)
{
    return CALL(SYS_PWD, p, n, 0);
}
int sys_disk_list (
    size_t index, storage_info_t *info
)
{
    return CALL(SYS_DISK_LIST, index, info, 0);
}
int sys_mount (
    unsigned number, int writable
)
{
    return CALL(SYS_MOUNT, number, writable, 0);
}
int sys_umount (
    unsigned number
)
{
    return CALL(SYS_UMOUNT, number, 0, 0);
}
int sys_sync (
    void
)
{
    return CALL(SYS_SYNC, 0, 0, 0);
}
int sys_path (
    const char *path, char *out, int allow_missing
)
{
    return CALL(SYS_PATH, path, out, allow_missing);
}
int sys_sync_path (
    const char *path
)
{
    return CALL(SYS_SYNC_PATH, path, 0, 0);
}
int64_t sys_terminal_write (
    const void *p, size_t n
)
{
    return CALL(SYS_TERMINAL_WRITE, p, n, 0);
}
int64_t sys_terminal_read (
    char *p, size_t n
)
{
    return CALL(SYS_TERMINAL_READ, p, n, 0);
}
void sys_terminal_clear (
    void
)
{
    CALL(SYS_TERMINAL_CLEAR, 0, 0, 0);
}
void sys_terminal_scroll (
    int lines
)
{
    CALL(SYS_TERMINAL_SCROLL, lines, 0, 0);
}
int sys_terminal_get_state (
    terminal_state_t *s
)
{
    return CALL(SYS_TERMINAL_STATE, s, 0, 0);
}
int sys_terminal_set_font (
    terminal_font_t font
)
{
    return CALL(SYS_TERMINAL_FONT, font, 0, 0);
}
int sys_terminal_alternate (
    int enabled
)
{
    return CALL(SYS_TERMINAL_ALTERNATE, enabled, 0, 0);
}
int sys_terminal_present (
    const char *cells,
    size_t count,
    const terminal_cursor_t *cursor
)
{
    return CALL(SYS_TERMINAL_PRESENT, cells, count, cursor);
}
int sys_terminal_key (
    void
)
{
    return CALL(SYS_TERMINAL_KEY, 0, 0, 0);
}

const char *sys_error (
    int status
)
{
    switch (status)
    {
    case K_INVALID:
        return "Invalid arguments";
    case K_NOENT:
        return "File or directory not found";
    case K_READONLY:
        return "Read-only";
    case K_UNSUPPORTED:
        return "Unsupported";
    case K_PARTITION:
        return "Invalid partition number";
    case K_IO:
        return "Device I/O failure";
    case K_NOMEM:
        return "Out of memory";
    case K_BUSY:
        return "Resource busy";
    case K_PATH:
        return "Invalid or unmounted path";
    case K_EXISTS:
        return "Already exists";
    case K_NOTDIR:
        return "Not a directory";
    case K_ISDIR:
        return "Is a directory";
    case K_NOTEMPTY:
        return "Directory is not empty";
    case K_NOSPACE:
        return "No space available";
    case K_RANGE:
        return "Value out of range";
    case K_CORRUPT:
        return "Invalid on-disk structure";
    case K_CROSS_DEVICE:
        return "Cannot rename across filesystems";
    case K_AGAIN:
        return "No input available";
    default:
        return "Unknown error";
    }
}
