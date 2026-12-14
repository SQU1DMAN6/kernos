#include "../include/ramfs.h"
#include "../include/memory.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/vfs.h"

typedef struct node
{
    fs_info_t info;
    uint8_t *data;
    size_t capacity;
    struct node *parent, *children, *next;
} node_t;

static node_t root = {.info = {.type = FS_DIRECTORY}};

static node_t *child (
    node_t *dir, const char *name, size_t length
)
{
    for (node_t *n = dir->children; n; n = n->next)
        if ((size_t)strlen(n->info.name) == length &&
            strncmp(n->info.name, name, length))
            return n;
    return 0;
}

static int lookup (
    const char *path, node_t **result
)
{
    node_t *n = &root;
    while (*path)
    {
        const char *start = ++path;
        while (*path && *path != '/')
            path++;
        if (n->info.type != FS_DIRECTORY)
            return K_NOTDIR;
        if (path == start)
            break;
        n = child(n, start, path - start);
        if (!n)
            return K_NOENT;
    }
    *result = n;
    return 0;
}

static int parent_for (
    const char *path, node_t **parent, const char **name
)
{
    char base[FS_MAX_PATH];
    fs_parent(path, base, name);
    int status = lookup(base, parent);
    if (status < 0)
        return status;
    return (*parent)->info.type == FS_DIRECTORY ? 0
                                                : K_NOTDIR;
}

static int ram_stat (
    void *ctx, const char *path, fs_info_t *info
)
{
    (void)ctx;
    node_t *n;
    int status = lookup(path, &n);
    if (!status)
        *info = n->info;
    return status;
}

static int ram_readdir (
    void *ctx,
    const char *path,
    uint64_t *cookie,
    fs_info_t *info
)
{
    (void)ctx;
    node_t *dir;
    int status = lookup(path, &dir);
    if (status < 0)
        return status;
    if (dir->info.type != FS_DIRECTORY)
        return K_NOTDIR;
    node_t *n = dir->children;
    for (uint64_t i = 0; n && i < *cookie; i++)
        n = n->next;
    if (!n)
        return 0;
    *info = n->info;
    ++*cookie;
    return 1;
}

static int ram_create (
    void *ctx, const char *path, fs_type_t type
)
{
    (void)ctx;
    node_t *parent;
    const char *name;
    int status = parent_for(path, &parent, &name);
    if (status < 0)
        return status;
    if (child(parent, name, strlen(name)))
        return K_EXISTS;
    node_t *n = kmalloc(sizeof(*n));
    if (!n)
        return K_NOMEM;
    *n = (node_t){.info.type = type,
                  .parent = parent,
                  .next = parent->children};
    strcpy(n->info.name, name);
    parent->children = n;
    return 0;
}

static void unlink_node (
    node_t *n
)
{
    node_t **link = &n->parent->children;
    while (*link != n)
        link = &(*link)->next;
    *link = n->next;
}

static int ram_remove (
    void *ctx, const char *path, fs_type_t type
)
{
    (void)ctx;
    node_t *n;
    int status = lookup(path, &n);
    if (status < 0)
        return status;
    if (n->info.type != type)
        return type == FS_FILE ? K_ISDIR : K_NOTDIR;
    if (n->children)
        return K_NOTEMPTY;
    unlink_node(n);
    kfree(n->data);
    kfree(n);
    return 0;
}

static int ram_rename (
    void *ctx, const char *from, const char *to
)
{
    (void)ctx;
    node_t *n, *parent;
    const char *name;
    int status = lookup(from, &n);
    if (status < 0)
        return status;
    status = parent_for(to, &parent, &name);
    if (status < 0)
        return status;
    node_t *existing = child(parent, name, strlen(name));
    if (existing)
        return existing == n ? 0 : K_EXISTS;
    for (node_t *p = parent; p; p = p->parent)
        if (p == n)
            return K_INVALID;
    unlink_node(n);
    n->next = parent->children;
    n->parent = parent;
    strcpy(n->info.name, name);
    parent->children = n;
    return 0;
}

static int ram_truncate (
    void *ctx, const char *path
)
{
    (void)ctx;
    node_t *n;
    int status = lookup(path, &n);
    if (status < 0)
        return status;
    kfree(n->data);
    n->data = 0;
    n->capacity = n->info.size = 0;
    return 0;
}

static int64_t ram_read (
    void *ctx,
    const char *path,
    uint64_t offset,
    void *buf,
    size_t size,
    fs_read_cursor_t *cursor
)
{
    (void)ctx;
    (void)cursor;
    node_t *n;
    int status = lookup(path, &n);
    if (status < 0)
        return status;
    if (offset >= n->info.size || !size)
        return 0;
    if (size > n->info.size - offset)
        size = n->info.size - offset;
    memcpy(buf, n->data + offset, size);
    return size;
}

static int64_t ram_write (
    void *ctx,
    const char *path,
    uint64_t offset,
    const void *buf,
    size_t size
)
{
    (void)ctx;
    node_t *n;
    int status = lookup(path, &n);
    if (status < 0)
        return status;
    if (offset > n->info.size || size > SIZE_MAX - offset)
        return K_RANGE;
    if (!size)
        return 0;
    size_t end = offset + size;
    if (end > n->capacity)
    {
        uint8_t *data = kmalloc(end);
        if (!data)
            return K_NOMEM;
        if (n->info.size)
            memcpy(data, n->data, n->info.size);
        kfree(n->data);
        n->data = data;
        n->capacity = end;
    }
    memcpy(n->data + offset, buf, size);
    if (end > n->info.size)
        n->info.size = end;
    return size;
}

int ramfs_init (
    void
)
{
    static const fs_ops_t ops = {ram_stat,
                                 ram_readdir,
                                 ram_create,
                                 ram_remove,
                                 ram_rename,
                                 ram_truncate,
                                 ram_read,
                                 ram_write,
                                 0,
                                 0};
    return vfs_mount(VFS_RAM, &ops, 0, 0);
}

size_t ramfs_node_cost (
    void
)
{
    return heap_allocation_cost(sizeof(node_t));
}

static void discard_nodes (
    node_t *node
)
{
    while (node)
    {
        node_t *next = node->next;
        discard_nodes(node->children);
        kfree(node->data);
        kfree(node);
        node = next;
    }
}

void ramfs_discard_boot_files (
    void
)
{
    discard_nodes(root.children);
    root.children = 0;
}
