#include "../include/ramfs.h"
#include "../include/memory.h"
#include "../include/paging.h"
#include "../include/pmm.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/vfs.h"

typedef struct node
{
    fs_info_t info;
    uint64_t *frames;
    size_t pages, capacity;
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

static void release_data (
    node_t *n
)
{
    while (n->pages)
    {
        pmm_free(n->frames[--n->pages], 1);
    }
    kfree(n->frames);
    n->frames = 0;
    n->capacity = n->info.size = 0;
}

static size_t frame_capacity (
    size_t pages
)
{
    size_t capacity = 1;
    while (capacity < pages)
    {
        capacity *= 2;
    }
    return capacity;
}

size_t ramfs_data_cost (
    size_t bytes
)
{
    return bytes ? heap_allocation_cost(
                       frame_capacity(
                           (bytes - 1) / PAGE_SIZE + 1
                       ) *
                       sizeof(uint64_t)
                   )
                 : 0;
}

static int reserve_data (
    node_t *n, size_t pages
)
{
    if (pages <= n->pages)
    {
        return 0;
    }
    if (pmm_available_pages() < pages - n->pages + 32)
    {
        return K_NOMEM;
    }
    uint64_t *frames = n->frames;
    size_t capacity = n->capacity;
    if (pages > capacity)
    {
        capacity = frame_capacity(pages);
        frames = kmalloc(capacity * sizeof(*frames));
        if (!frames)
        {
            return K_NOMEM;
        }
        if (n->pages)
        {
            memcpy(frames,
                   n->frames,
                   n->pages * sizeof(*frames));
        }
    }
    size_t i = n->pages;
    while (i < pages)
    {
        uint64_t frame =
            pmm_alloc(1, physical_address_limit());
        if (!frame)
        {
            while (i > n->pages)
            {
                pmm_free(frames[--i], 1);
            }
            if (frames != n->frames)
            {
                kfree(frames);
            }
            return K_NOMEM;
        }
        frames[i++] = frame;
    }
    if (frames != n->frames)
    {
        kfree(n->frames);
    }
    n->frames = frames;
    n->pages = pages;
    n->capacity = capacity;
    return 0;
}

static int transfer (
    node_t *n,
    size_t offset,
    void *buf,
    size_t size,
    int write
)
{
    uint8_t *bytes = buf;
    while (size)
    {
        size_t start = offset % PAGE_SIZE;
        size_t chunk = PAGE_SIZE - start;
        if (chunk > size)
        {
            chunk = size;
        }
        uint64_t physical = n->frames[offset / PAGE_SIZE];
        int high = physical >= BOOT_IDENTITY_LIMIT;
        uint8_t *page = high ? vm_map_physical(physical,
                                               PAGE_SIZE,
                                               VM_RAM)
                             : (void *)(uintptr_t)physical;
        if (!page)
        {
            return K_NOMEM;
        }
        if (write)
        {
            memcpy(page + start, bytes, chunk);
        }
        else
        {
            memcpy(bytes, page + start, chunk);
        }
        if (high)
        {
            vm_unmap(page, PAGE_SIZE);
        }
        bytes += chunk;
        offset += chunk;
        size -= chunk;
    }
    return 0;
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
    release_data(n);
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
    release_data(n);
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
    status = transfer(n, offset, buf, size, 0);
    return status < 0 ? status : (int64_t)size;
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
    size_t previous = n->pages;
    status = reserve_data(n, (end - 1) / PAGE_SIZE + 1);
    if (!status)
    {
        // Prepare the high-frame scratch mapping before
        // updating any file contents.
        for (size_t i = offset / PAGE_SIZE; i < n->pages;
             i++)
        {
            if (n->frames[i] >= BOOT_IDENTITY_LIMIT)
            {
                void *page = vm_map_physical(n->frames[i],
                                             PAGE_SIZE,
                                             VM_RAM);
                if (!page)
                {
                    status = K_NOMEM;
                }
                else
                {
                    vm_unmap(page, PAGE_SIZE);
                }
                break;
            }
        }
    }
    if (!status)
    {
        status = transfer(n, offset, (void *)buf, size, 1);
    }
    if (status < 0)
    {
        while (n->pages > previous)
        {
            pmm_free(n->frames[--n->pages], 1);
        }
        return status;
    }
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
        release_data(node);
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
