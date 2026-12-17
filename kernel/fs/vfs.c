#include "../include/vfs.h"
#include "../include/status.h"
#include "../include/string.h"

#define MOUNT_LIMIT 32
#define FILE_LIMIT 32

typedef struct
{
    const fs_ops_t *ops;
    void *context;
    uint32_t volume;
    int readonly;
    unsigned users;
    uint64_t revision;
    int offline;
} mount_t;

typedef struct
{
    mount_t *mount;
    uint64_t offset;
    unsigned flags;
    fs_read_cursor_t read_cursor;
    char path[FS_MAX_PATH];
} file_t;

static mount_t mounts[MOUNT_LIMIT];
static file_t files[FILE_LIMIT];
static uint32_t root_volume = VFS_RAM;
static uint64_t root_generation;
static int admin_access;
static uint64_t revision_sequence;

int ramfs_init (void);

int vfs_init (
    void
)
{
    return ramfs_init();
}

static mount_t *find_mount (
    uint32_t volume
)
{
    for (unsigned i = 0; i < MOUNT_LIMIT; i++)
        if (mounts[i].ops && !mounts[i].offline &&
            mounts[i].volume == volume)
            return &mounts[i];
    return 0;
}

int vfs_mount (
    uint32_t volume,
    const fs_ops_t *ops,
    void *context,
    int readonly
)
{
    if (!ops || !ops->stat)
        return K_INVALID;
    if (find_mount(volume))
        return K_BUSY;
    for (unsigned i = 0; i < MOUNT_LIMIT; i++)
        if (!mounts[i].ops)
        {
            mounts[i] =
                (mount_t){.ops = ops,
                          .context = context,
                          .volume = volume,
                          .readonly = readonly,
                          .revision = ++revision_sequence};
            return 0;
        }
    return K_NOSPACE;
}

int vfs_unmount (
    uint32_t volume
)
{
    if (volume == VFS_RAM)
        return K_READONLY;
    mount_t *mount = find_mount(volume);
    if (!mount)
        return K_PATH;
    if (mount->users)
        return K_BUSY;
    int status = mount->ops->sync(mount->context);
    if (status < 0)
        return status;
    mount->ops->release(mount->context);
    *mount = (mount_t){0};
    if (root_volume == volume)
    {
        root_volume = VFS_RAM;
        root_generation++;
    }
    return 0;
}

void vfs_disconnect (
    uint32_t volume
)
{
    mount_t *mount = find_mount(volume);
    if (!mount || volume == VFS_RAM)
    {
        return;
    }
    if (root_volume == volume)
    {
        root_volume = VFS_RAM;
        root_generation++;
    }
    mount->offline = 1;
    if (!mount->users)
    {
        mount->ops->release(mount->context);
        *mount = (mount_t){0};
    }
}

int vfs_bind_root (
    uint32_t volume
)
{
    if (volume == VFS_RAM || !find_mount(volume))
    {
        return K_PATH;
    }
    if (root_volume != volume)
    {
        root_volume = volume;
        root_generation++;
    }
    return 0;
}

uint64_t vfs_root_generation (
    void
)
{
    return root_generation;
}

int vfs_sync (
    void
)
{
    for (unsigned i = 0; i < MOUNT_LIMIT; i++)
        if (mounts[i].ops && !mounts[i].offline &&
            mounts[i].ops->sync)
        {
            int status =
                mounts[i].ops->sync(mounts[i].context);
            if (status < 0)
                return status;
        }
    return 0;
}

static const char *prefix (
    const char *path, uint32_t *volume
)
{
    if (!path)
        return 0;
    if (strncmp(path, "RAM:/", 5))
    {
        *volume = VFS_RAM;
        return path + 4;
    }
    if (strncmp(path, "X:/", 3) && root_volume != VFS_RAM)
    {
        *volume = root_volume;
        return path + 2;
    }
    uint64_t id = 0;
    const char *p = path;
    while (*p >= '0' && *p <= '9')
    {
        id = id * 10 + (*p++ - '0');
        if (id >= VFS_RAM)
            return 0;
    }
    if (p == path || *p != ':' || p[1] != '/')
        return 0;
    *volume = id;
    return p + 1;
}

int vfs_volume (
    const char *path, uint32_t *volume
)
{
    return prefix(path, volume) ? 0 : K_PATH;
}

static size_t write_prefix (
    char *out, uint32_t volume
)
{
    if (volume == VFS_RAM)
    {
        memcpy(out, "RAM:/", 5);
        return 5;
    }
    char digits[10];
    unsigned count = 0;
    do
    {
        digits[count++] = '0' + volume % 10;
        volume /= 10;
    } while (volume);
    size_t length = count;
    for (size_t i = 0; i < length; i++)
        out[i] = digits[--count];
    out[length++] = ':';
    out[length++] = '/';
    return length;
}

static int normalise (
    const char *path, char *out, size_t root, size_t *length
)
{
    while (*path)
    {
        if (*path == '/')
        {
            path++;
            continue;
        }
        const char *begin = path;
        while (*path && *path != '/')
        {
            if (*path == ':' || (unsigned char)*path < 32)
                return K_PATH;
            path++;
        }
        size_t size = path - begin;
        if (size == 1 && begin[0] == '.')
            continue;
        if (size == 2 && begin[0] == '.' && begin[1] == '.')
        {
            while (*length > root &&
                   out[*length - 1] != '/')
                --*length;
            if (*length > root)
                --*length;
            continue;
        }
        if (size >= FS_MAX_NAME ||
            *length + size + (*length > root) >=
                FS_MAX_PATH)
            return K_PATH;
        if (*length > root)
            out[(*length)++] = '/';
        memcpy(out + *length, begin, size);
        *length += size;
    }
    out[*length] = 0;
    return 0;
}

int vfs_resolve (
    const char *cwd, const char *path, char out[FS_MAX_PATH]
)
{
    if (!path || !*path || !out)
        return K_PATH;
    uint32_t volume;
    const char *local = prefix(path, &volume);
    if (local)
    {
        size_t root = write_prefix(out, volume),
               length = root;
        return normalise(local, out, root, &length);
    }
    const char *base = prefix(cwd, &volume);
    if (!base)
        return K_PATH;
    size_t root = write_prefix(out, volume), length = root;
    if (*path != '/')
    {
        int status = normalise(base, out, root, &length);
        if (status < 0)
            return status;
    }
    return normalise(path, out, root, &length);
}

void fs_parent (
    const char *path,
    char parent[FS_MAX_PATH],
    const char **name
)
{
    const char *slash = path;
    for (const char *p = path; *p; p++)
        if (*p == '/')
            slash = p;
    size_t length =
        slash == path ? 1 : (size_t)(slash - path);
    memcpy(parent, path, length);
    parent[length] = 0;
    *name = slash + 1;
}

static mount_t *resolve_mount (
    const char *path, const char **local
)
{
    uint32_t id;
    *local = prefix(path, &id);
    return *local ? find_mount(id) : 0;
}

void vfs_admin_access (
    int enabled
)
{
    // Trusted callers must finish the operation before
    // returning to the scheduler.
    admin_access = enabled;
}

static int same_component (
    const char *name, size_t length, const char *expected
)
{
    if (length != (size_t)strlen(expected))
    {
        return 0;
    }
    for (size_t i = 0; i < length; i++)
    {
        char ch = name[i];
        if (ch >= 'A' && ch <= 'Z')
        {
            ch += 'a' - 'A';
        }
        if (ch != expected[i])
        {
            return 0;
        }
    }
    return 1;
}

typedef enum
{
    ADMIN_UNRELATED,
    ADMIN_ANCESTOR,
    ADMIN_PRIVATE
} admin_path_t;

static admin_path_t admin_path (
    const mount_t *mount, const char *local
)
{
    if (admin_access || mount->volume == VFS_RAM)
    {
        return ADMIN_UNRELATED;
    }

    // Every persistent volume can later become the root.
    // Compare both the supplied name and the on-disk name
    // because FAT accepts a separate short alias.
    static const char *const names[] = {
        "config", "system", "admin"};
    const char *end = local;
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names);
         i++)
    {
        if (!end[1])
        {
            return ADMIN_ANCESTOR;
        }
        const char *start = ++end;
        while (*end && *end != '/')
        {
            end++;
        }
        if (!same_component(start, end - start, names[i]))
        {
            char lookup[FS_MAX_PATH];
            fs_info_t info;
            size_t length = end - local;
            if (length >= sizeof(lookup))
            {
                return ADMIN_PRIVATE;
            }
            memcpy(lookup, local, length);
            lookup[length] = 0;
            int status = mount->ops->stat(mount->context,
                                          lookup,
                                          &info);
            if (status)
            {
                return status == K_NOENT ||
                               status == K_NOTDIR
                           ? ADMIN_UNRELATED
                           : ADMIN_PRIVATE;
            }
            if (!same_component(info.name,
                                strlen(info.name),
                                names[i]))
            {
                return ADMIN_UNRELATED;
            }
        }
        if (!*end)
        {
            return i == 2 ? ADMIN_PRIVATE : ADMIN_ANCESTOR;
        }
    }
    return ADMIN_PRIVATE;
}

static int protects_admin_tree (
    const mount_t *mount, const char *local
)
{
    admin_path_t relation = admin_path(mount, local);
    if (relation == ADMIN_ANCESTOR)
    {
        fs_info_t info;
        int status = mount->ops->stat(
            mount->context, "/config/system/admin", &info
        );
        return status != K_NOENT && status != K_NOTDIR;
    }
    return relation == ADMIN_PRIVATE;
}

int vfs_revision (
    const char *path, uint64_t *revision
)
{
    const char *local;
    const mount_t *mount = resolve_mount(path, &local);
    if (!mount)
    {
        return K_PATH;
    }
    *revision = mount->revision;
    return 0;
}

int vfs_sync_path (
    const char *path
)
{
    const char *local;
    const mount_t *mount = resolve_mount(path, &local);
    if (!mount)
        return K_PATH;
    return mount->ops->sync
               ? mount->ops->sync(mount->context)
               : 0;
}

int vfs_stat (
    const char *path, fs_info_t *info
)
{
    const char *local;
    mount_t *mount = resolve_mount(path, &local);
    if (!info)
        return K_INVALID;
    if (!mount)
        return K_PATH;
    if (admin_path(mount, local) == ADMIN_PRIVATE)
    {
        return K_DENIED;
    }
    int status =
        mount->ops->stat(mount->context, local, info);
    if (!status && mount->readonly)
        info->readonly = 1;
    return status;
}

int vfs_realpath (
    const char *canonical, char out[FS_MAX_PATH]
)
{
    const char *local;
    mount_t *mount = resolve_mount(canonical, &local);
    if (!mount)
        return K_PATH;
    char lookup[FS_MAX_PATH];
    size_t length = write_prefix(out, mount->volume);
    out[length] = 0;
    while (local[1])
    {
        const char *component = ++local;
        while (*local && *local != '/')
            local++;
        size_t size = local - component;
        size_t start = length;
        if (out[start - 1] != '/')
            lookup[start++] = '/';
        if (start + size >= sizeof(lookup))
            return K_PATH;
        memcpy(lookup, out, length);
        memcpy(lookup + start, component, size);
        lookup[start + size] = 0;
        fs_info_t info;
        int status = vfs_stat(lookup, &info);
        if (status < 0)
            return status;
        size = strlen(info.name);
        if (!size || strcmp(info.name, ".") ||
            strcmp(info.name, ".."))
            return K_CORRUPT;
        for (size_t i = 0; i < size; i++)
            if (info.name[i] == '/' ||
                info.name[i] == ':' ||
                (unsigned char)info.name[i] < 32)
                return K_CORRUPT;
        if (start + size >= FS_MAX_PATH)
            return K_PATH;
        if (start > length)
            out[length++] = '/';
        memcpy(out + length, info.name, size + 1);
        length += size;
        if (!*local)
            break;
        if (info.type != FS_DIRECTORY)
            return K_NOTDIR;
    }
    return 0;
}

int vfs_readdir (
    const char *path, uint64_t *cookie, fs_info_t *info
)
{
    const char *local;
    mount_t *mount = resolve_mount(path, &local);
    if (!cookie || !info)
        return K_INVALID;
    if (!mount)
        return K_PATH;
    if (admin_path(mount, local) == ADMIN_PRIVATE)
    {
        return K_DENIED;
    }
    int status = mount->ops->readdir(
        mount->context, local, cookie, info
    );
    if (status > 0 && mount->readonly)
        info->readonly = 1;
    return status;
}

int vfs_create (
    const char *path, fs_type_t type
)
{
    const char *local;
    mount_t *mount = resolve_mount(path, &local);
    if (!mount)
        return K_PATH;
    admin_path_t relation = admin_path(mount, local);
    if (relation == ADMIN_PRIVATE ||
        (relation == ADMIN_ANCESTOR && type == FS_FILE))
    {
        return K_DENIED;
    }
    if (mount->readonly)
        return K_READONLY;
    if (!local[1])
        return K_EXISTS;
    mount->revision = ++revision_sequence;
    return mount->ops->create(mount->context, local, type);
}

int vfs_check_remove_tree (
    const char *path
)
{
    const char *local;
    mount_t *mount = resolve_mount(path, &local);
    if (!mount)
    {
        return K_PATH;
    }
    return protects_admin_tree(mount, local) ? K_DENIED : 0;
}

int vfs_remove (
    const char *path, fs_type_t type
)
{
    const char *local;
    mount_t *mount = resolve_mount(path, &local);
    if (!mount)
        return K_PATH;
    if (protects_admin_tree(mount, local))
    {
        return K_DENIED;
    }
    if (mount->readonly)
        return K_READONLY;
    // Disallow namespace changes with open files on this
    // mount, including aliases.
    if (mount->users || !local[1])
        return K_BUSY;
    mount->revision = ++revision_sequence;
    return mount->ops->remove(mount->context, local, type);
}

int vfs_rename (
    const char *from, const char *to
)
{
    const char *source, *dest;
    mount_t *a = resolve_mount(from, &source);
    mount_t *b = resolve_mount(to, &dest);
    if (!a || !b)
        return K_PATH;
    if (a != b)
        return K_CROSS_DEVICE;
    if (protects_admin_tree(a, source) ||
        admin_path(b, dest) != ADMIN_UNRELATED)
    {
        return K_DENIED;
    }
    if (a->readonly)
        return K_READONLY;
    if (a->users || !source[1] || !dest[1])
        return K_BUSY;
    a->revision = ++revision_sequence;
    return a->ops->rename(a->context, source, dest);
}

int vfs_open (
    const char *path, unsigned flags
)
{
    if (!(flags & (VFS_READ | VFS_WRITE)) ||
        (flags & ~63U) ||
        (!(flags & VFS_WRITE) &&
         (flags &
          (VFS_CREATE | VFS_TRUNCATE | VFS_APPEND))) ||
        ((flags & VFS_EXCLUSIVE) && !(flags & VFS_CREATE)))
        return K_INVALID;
    const char *local;
    mount_t *mount = resolve_mount(path, &local);
    if (!mount)
        return K_PATH;
    admin_path_t relation = admin_path(mount, local);
    if (relation == ADMIN_PRIVATE ||
        (relation == ADMIN_ANCESTOR && (flags & VFS_WRITE)))
    {
        return K_DENIED;
    }
    if ((flags & VFS_WRITE) && mount->readonly)
        return K_READONLY;
    unsigned fd = 0;
    while (fd < FILE_LIMIT && files[fd].mount)
        fd++;
    if (fd == FILE_LIMIT)
        return K_NOSPACE;
    fs_info_t info;
    int status =
        mount->ops->stat(mount->context, local, &info);
    if (status == K_NOENT && (flags & VFS_CREATE))
    {
        status = vfs_create(path, FS_FILE);
        info = (fs_info_t){0};
    }
    else if (!status && (flags & VFS_EXCLUSIVE))
        return K_EXISTS;
    if (status < 0)
        return status;
    if (info.type != FS_FILE)
        return K_ISDIR;
    if ((flags & VFS_WRITE) && info.readonly)
        return K_READONLY;
    if ((flags & VFS_TRUNCATE) && info.size)
    {
        mount->revision = ++revision_sequence;
        status =
            mount->ops->truncate(mount->context, local);
        if (status < 0)
            return status;
        info.size = 0;
    }
    file_t *file = &files[fd];
    *file = (file_t){
        .mount = mount,
        .flags = flags,
        .offset = (flags & VFS_APPEND) ? info.size : 0};
    strcpy(file->path, local);
    mount->users++;
    return fd;
}

static file_t *find_file (
    int fd
)
{
    return fd >= 0 && fd < FILE_LIMIT && files[fd].mount
               ? &files[fd]
               : 0;
}

int64_t vfs_read (
    int fd, void *buf, size_t size
)
{
    file_t *f = find_file(fd);
    if (!f || !(f->flags & VFS_READ) || (!buf && size) ||
        size > INT64_MAX)
        return K_INVALID;
    if (f->mount->offline)
    {
        return K_IO;
    }
    int64_t n = f->mount->ops->read(f->mount->context,
                                    f->path,
                                    f->offset,
                                    buf,
                                    size,
                                    &f->read_cursor);
    if (n > 0)
        f->offset += n;
    return n;
}

int64_t vfs_read_at (
    int fd, uint64_t offset, void *buffer, size_t size
)
{
    file_t *file = find_file(fd);
    if (!file || !(file->flags & VFS_READ) ||
        (!buffer && size) || size > INT64_MAX)
    {
        return K_INVALID;
        if (file->mount->offline)
        {
            return K_IO;
        }
    }
    return file->mount->ops->read(file->mount->context,
                                  file->path,
                                  offset,
                                  buffer,
                                  size,
                                  &file->read_cursor);
}

int64_t vfs_write (
    int fd, const void *buf, size_t size
)
{
    file_t *f = find_file(fd);
    if (!f || !(f->flags & VFS_WRITE) || (!buf && size) ||
        size > INT64_MAX)
        return K_INVALID;
    if (f->mount->offline)
    {
        return K_IO;
    }
    if (f->flags & VFS_APPEND)
    {
        fs_info_t info;
        int status = f->mount->ops->stat(f->mount->context,
                                         f->path,
                                         &info);
        if (status < 0)
            return status;
        f->offset = info.size;
    }
    int64_t n = f->mount->ops->write(
        f->mount->context, f->path, f->offset, buf, size
    );
    if (size)
    {
        f->mount->revision = ++revision_sequence;
    }
    if (n > 0)
        f->offset += n;
    return n;
}

int vfs_close (
    int fd
)
{
    file_t *f = find_file(fd);
    if (!f)
        return K_INVALID;
    mount_t *mount = f->mount;
    if (mount->offline)
    {
        f->mount = 0;
        if (!--mount->users)
        {
            mount->ops->release(mount->context);
            *mount = (mount_t){0};
        }
        return K_IO;
    }
    int status = (f->flags & VFS_WRITE) && mount->ops->sync
                     ? mount->ops->sync(mount->context)
                     : 0;
    mount->users--;
    f->mount = 0;
    return status;
}
