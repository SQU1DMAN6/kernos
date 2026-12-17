#ifndef KERNOS_VFS_H
#define KERNOS_VFS_H

#include <stddef.h>
#include <stdint.h>

#define FS_MAX_NAME 256
#define FS_MAX_PATH 512
#define VFS_RAM UINT32_MAX

typedef enum
{
    FS_FILE,
    FS_DIRECTORY
} fs_type_t;

typedef struct
{
    char name[FS_MAX_NAME];
    uint64_t size;
    fs_type_t type;
    int readonly;
} fs_info_t;

// Per-descriptor position for backends that follow a block
// chain.
typedef struct
{
    uint64_t generation, length;
    uint32_t block, index;
} fs_read_cursor_t;

enum
{
    VFS_READ = 1,
    VFS_WRITE = 2,
    VFS_CREATE = 4,
    VFS_TRUNCATE = 8,
    VFS_APPEND = 16,
    VFS_EXCLUSIVE = 32
};

// Backends receive a canonical volume-local path beginning
// with '/'. Directory enumeration returns 1 for an entry or
// 0 at the end.
typedef struct
{
    int (*stat)(void *, const char *, fs_info_t *);
    int (*readdir)(void *,
                   const char *,
                   uint64_t *,
                   fs_info_t *);
    int (*create)(void *, const char *, fs_type_t);
    int (*remove)(void *, const char *, fs_type_t);
    int (*rename)(void *, const char *, const char *);
    int (*truncate)(void *, const char *);
    int64_t (*read)(void *,
                    const char *,
                    uint64_t,
                    void *,
                    size_t,
                    fs_read_cursor_t *);
    int64_t (*write)(void *,
                     const char *,
                     uint64_t,
                     const void *,
                     size_t);
    int (*sync)(void *);
    void (*release)(void *);
} fs_ops_t;

int vfs_init (void);
int vfs_mount (uint32_t volume,
               const fs_ops_t *ops,
               void *context,
               int readonly);
int vfs_unmount (uint32_t volume);
int vfs_bind_root (uint32_t volume);
uint64_t vfs_root_generation (void);
void vfs_admin_access (int enabled);
void vfs_disconnect (uint32_t volume);
int vfs_sync (void);
int vfs_sync_path (const char *path);
int vfs_volume (const char *canonical, uint32_t *volume);
int vfs_revision (const char *path, uint64_t *revision);
int vfs_resolve (const char *cwd,
                 const char *path,
                 char out[FS_MAX_PATH]);
int vfs_realpath (const char *canonical,
                  char out[FS_MAX_PATH]);
void fs_parent (const char *path,
                char parent[FS_MAX_PATH],
                const char **name);
int vfs_stat (const char *path, fs_info_t *info);
int vfs_readdir (const char *path,
                 uint64_t *cookie,
                 fs_info_t *info);
int vfs_create (const char *path, fs_type_t type);
int vfs_check_remove_tree (const char *path);
int vfs_remove (const char *path, fs_type_t type);
int vfs_rename (const char *from, const char *to);
int vfs_open (const char *path, unsigned flags);
int64_t vfs_read (int fd, void *buffer, size_t size);
int64_t vfs_read_at (int fd,
                     uint64_t offset,
                     void *buffer,
                     size_t size);
int64_t vfs_write (int fd, const void *buffer, size_t size);
int vfs_close (int fd);

#endif
