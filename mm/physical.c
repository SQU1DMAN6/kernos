#include "../include/paging.h"
#include "../include/pmm.h"

#define MAX_RANGES 256
#define AVAILABLE 1

typedef struct
{
    uint64_t start;
    uint64_t end;
} range_t;

typedef struct
{
    range_t ranges[MAX_RANGES];
    size_t count;
} range_list_t;

struct memory_map
{
    mb_tag_t header;
    uint32_t entry_size;
    uint32_t entry_version;
};

struct map_entry
{
    uint64_t address;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
};

struct module_tag
{
    mb_tag_t header;
    uint32_t start;
    uint32_t end;
};

extern char __kernel_start[], __kernel_end[];
static range_list_t available;
static range_list_t managed;

static int insert (
    range_list_t *list, size_t at, range_t range
)
{
    if (list->count == MAX_RANGES)
        return 0;

    for (size_t i = list->count; i > at; i--)
        list->ranges[i] = list->ranges[i - 1];
    list->ranges[at] = range;
    list->count++;
    return 1;
}

static void erase (
    range_list_t *list, size_t at
)
{
    for (size_t i = at + 1; i < list->count; i++)
        list->ranges[i - 1] = list->ranges[i];
    list->count--;
}

static int add_range (
    range_list_t *list, range_t range
)
{
    size_t i = 0;
    while (i < list->count &&
           list->ranges[i].end < range.start)
        i++;
    while (i < list->count &&
           list->ranges[i].start <= range.end)
    {
        range_t existing = list->ranges[i];
        if (existing.start < range.start)
            range.start = existing.start;
        if (existing.end > range.end)
            range.end = existing.end;
        erase(list, i);
    }
    return insert(list, i, range);
}

static int reserve (
    uint64_t start, uint64_t end
)
{
    uint64_t limit = physical_address_limit();
    if (start >= end || start >= limit)
        return 1;
    if (end > limit)
        end = limit;
    start &= ~(PAGE_SIZE - 1);
    end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    for (size_t i = 0; i < available.count;)
    {
        range_t *range = &available.ranges[i];
        if (range->start >= end)
            break;
        if (range->end <= start)
        {
            i++;
            continue;
        }
        if (start > range->start && end < range->end)
        {
            if (available.count == MAX_RANGES)
                return 0;
            range_t suffix = {end, range->end};
            range->end = start;
            return insert(&available, i + 1, suffix);
        }
        if (start <= range->start && end >= range->end)
        {
            erase(&available, i);
            continue;
        }
        if (start <= range->start)
            range->start = end;
        else
            range->end = start;
        i++;
    }
    return 1;
}

int pmm_init (
    const boot_info_t *boot,
    uint64_t device_base,
    uint64_t device_size
)
{
    const struct memory_map *map =
        (const void *)boot_find(boot, MB_MEMORY_MAP);
    if (!map || map->header.size < sizeof(*map) ||
        map->entry_version ||
        map->entry_size < sizeof(struct map_entry) ||
        (map->header.size - sizeof(*map)) % map->entry_size)
        return 0;

    uint64_t limit = physical_address_limit();
    available.count = 0;
    for (unsigned pass = 0; pass < 2; pass++)
    {
        for (size_t offset = sizeof(*map);
             offset < map->header.size;
             offset += map->entry_size)
        {
            const struct map_entry *entry =
                (const void *)((const uint8_t *)map +
                               offset);
            if (!entry->length || entry->address >= limit)
                continue;
            uint64_t end =
                entry->address +
                (entry->length < limit - entry->address
                     ? entry->length
                     : limit - entry->address);
            if (entry->type == AVAILABLE && pass == 0)
            {
                uint64_t start =
                    (entry->address + PAGE_SIZE - 1) &
                    ~(PAGE_SIZE - 1);
                end &= ~(PAGE_SIZE - 1);
                if (start < end &&
                    !add_range(&available,
                               (range_t){start, end}))
                    return 0;
            }
            if (entry->type != AVAILABLE && pass == 1 &&
                !reserve(entry->address, end))
                return 0;
        }
    }

    if (!reserve(0, 0x100000) ||
        !reserve((uintptr_t)__kernel_start,
                 (uintptr_t)__kernel_end) ||
        !reserve(boot->address,
                 boot->address + boot->size) ||
        (device_size &&
         (device_size > UINT64_MAX - device_base ||
          !reserve(device_base,
                   device_base + device_size))))
        return 0;

    for (const mb_tag_t *tag = boot_next(boot, 0); tag;
         tag = boot_next(boot, tag))
    {
        if (tag->type != MB_MODULE)
            continue;
        const struct module_tag *module = (const void *)tag;
        if (tag->size < sizeof(*module) ||
            module->end < module->start ||
            !reserve(module->start, module->end))
            return 0;
    }
    managed = available;
    return managed.count != 0;
}

uint64_t pmm_alloc (
    size_t pages, uint64_t limit
)
{
    if (!pages || pages > UINT64_MAX / PAGE_SIZE)
        return 0;
    uint64_t size = pages * PAGE_SIZE;
    limit &= ~(PAGE_SIZE - 1);

    // Prefer high memory for unrestricted allocations,
    // preserving low pages for objects addressed through
    // the bootstrap identity map.
    for (size_t i = available.count; i > 0; i--)
    {
        range_t *range = &available.ranges[i - 1];
        uint64_t end =
            range->end < limit ? range->end : limit;
        if (end <= range->start ||
            end - range->start < size)
            continue;
        uint64_t address = end - size;
        if (!reserve(address, end))
            return 0;
        return address;
    }
    return 0;
}

int pmm_free (
    uint64_t address, size_t pages
)
{
    if (!pages || (address & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - address) / PAGE_SIZE)
        return 0;
    uint64_t end = address + pages * PAGE_SIZE;

    for (size_t i = 0; i < managed.count; i++)
    {
        range_t range = managed.ranges[i];
        if (address < range.start || end > range.end)
            continue;
        for (size_t j = 0; j < available.count; j++)
        {
            range_t free = available.ranges[j];
            if (address < free.end && end > free.start)
                return 0;
        }
        return add_range(&available,
                         (range_t){address, end});
    }
    return 0;
}

uint64_t pmm_available_pages (
    void
)
{
    uint64_t pages = 0;
    for (size_t i = 0; i < available.count; i++)
        pages += (available.ranges[i].end -
                  available.ranges[i].start) /
                 PAGE_SIZE;
    return pages;
}
