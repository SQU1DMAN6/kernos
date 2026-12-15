#include "../include/paging.h"
#include "../include/pmm.h"
#include "../include/runtime.h"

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

extern char __kernel_start[], __kernel_end[];
static range_list_t available;
static range_list_t managed;
static uint8_t *allocated;
static uint64_t free_pages, managed_pages;
static const boot_module_t *runtime;
static range_t runtime_pages;

static int page_allocated (
    uint64_t index
)
{
    return (allocated[index / 8] >> (index % 8)) & 1;
}

static void set_allocated (
    uint64_t index, uint64_t pages, int in_use
)
{
    for (; pages; pages--, index++)
    {
        uint8_t mask = 1U << (index % 8);
        if (in_use)
        {
            allocated[index / 8] |= mask;
        }
        else
        {
            allocated[index / 8] &= ~mask;
        }
    }
}

static int insert (
    range_list_t *list, size_t at, range_t range
)
{
    if (list->count == MAX_RANGES)
    {
        return 0;
    }

    for (size_t i = list->count; i > at; i--)
    {
        list->ranges[i] = list->ranges[i - 1];
    }
    list->ranges[at] = range;
    list->count++;
    return 1;
}

static void erase (
    range_list_t *list, size_t at
)
{
    for (size_t i = at + 1; i < list->count; i++)
    {
        list->ranges[i - 1] = list->ranges[i];
    }
    list->count--;
}

static int add_range (
    range_list_t *list, range_t range
)
{
    size_t i = 0;
    while (i < list->count &&
           list->ranges[i].end < range.start)
    {
        i++;
    }
    while (i < list->count &&
           list->ranges[i].start <= range.end)
    {
        range_t existing = list->ranges[i];
        if (existing.start < range.start)
        {
            range.start = existing.start;
        }
        if (existing.end > range.end)
        {
            range.end = existing.end;
        }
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
    {
        return 1;
    }
    if (end > limit)
    {
        end = limit;
    }
    start &= ~(PAGE_SIZE - 1);
    end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    for (size_t i = 0; i < available.count;)
    {
        range_t *range = &available.ranges[i];
        if (range->start >= end)
        {
            break;
        }
        if (range->end <= start)
        {
            i++;
            continue;
        }
        if (start > range->start && end < range->end)
        {
            if (available.count == MAX_RANGES)
            {
                return 0;
            }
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
        {
            range->start = end;
        }
        else
        {
            range->end = start;
        }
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
    {
        return 0;
    }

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
            {
                continue;
            }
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
                {
                    return 0;
                }
            }
            if (entry->type != AVAILABLE && pass == 1 &&
                !reserve(entry->address, end))
            {
                return 0;
            }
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
    {
        return 0;
    }

    runtime = runtime_module(boot);
    if (runtime)
    {
        runtime_pages.start =
            ((uint64_t)runtime->start + PAGE_SIZE - 1) &
            ~(PAGE_SIZE - 1);
        runtime_pages.end = runtime->end & ~(PAGE_SIZE - 1);
        if (runtime_pages.start >= runtime_pages.end)
        {
            runtime_pages = (range_t){0};
        }
    }
    for (const mb_tag_t *tag = boot_next(boot, 0); tag;
         tag = boot_next(boot, tag))
    {
        if (tag->type != MB_MODULE)
        {
            continue;
        }
        const boot_module_t *module = (const void *)tag;
        if (tag->size < sizeof(*module) ||
            module->end < module->start)
        {
            return 0;
        }
        if (module == runtime && runtime_pages.end)
        {
            if (!reserve(module->start,
                         runtime_pages.start) ||
                !reserve(runtime_pages.end, module->end))
            {
                return 0;
            }
        }
        else if (!reserve(module->start, module->end))
        {
            return 0;
        }
    }
    if (runtime_pages.end)
    {
        int contained = 0;
        for (size_t i = 0; i < available.count; i++)
        {
            range_t range = available.ranges[i];
            if (range.start <= runtime_pages.start &&
                range.end >= runtime_pages.end)
            {
                contained = 1;
                break;
            }
        }
        if (!contained)
        {
            if (!reserve(runtime_pages.start,
                         runtime_pages.end))
            {
                return 0;
            }
            runtime_pages = (range_t){0};
        }
    }
    // Keep compact allocation bits for managed RAM only.
    uint64_t pages = 0;
    for (size_t i = 0; i < available.count; i++)
    {
        pages += (available.ranges[i].end -
                  available.ranges[i].start) /
                 PAGE_SIZE;
    }
    uint64_t bytes = (pages + 7) / 8;
    uint64_t bitmap_size =
        (bytes + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    for (size_t i = 0; i < available.count; i++)
    {
        range_t range = available.ranges[i];
        uint64_t end = range.end < BOOT_IDENTITY_LIMIT
                           ? range.end
                           : BOOT_IDENTITY_LIMIT;
        if (runtime_pages.end &&
            range.start < runtime_pages.end &&
            end > runtime_pages.start &&
            range.start + bitmap_size > runtime_pages.start)
        {
            range.start = runtime_pages.end;
        }
        if (end <= range.start ||
            end - range.start < bitmap_size)
        {
            continue;
        }
        if (!reserve(range.start,
                     range.start + bitmap_size))
        {
            return 0;
        }
        allocated = (void *)(uintptr_t)range.start;
        for (size_t j = 0; j < bytes; j++)
        {
            allocated[j] = 0;
        }
        managed = available;
        managed_pages = pages - bitmap_size / PAGE_SIZE;
        free_pages = managed_pages;
        if (runtime_pages.end)
        {
            uint64_t index = 0;
            for (size_t j = 0; j < managed.count; j++)
            {
                range_t owner = managed.ranges[j];
                if (owner.start <= runtime_pages.start &&
                    runtime_pages.end <= owner.end)
                {
                    size_t count = (runtime_pages.end -
                                    runtime_pages.start) /
                                   PAGE_SIZE;
                    set_allocated(index +
                                      (runtime_pages.start -
                                       owner.start) /
                                          PAGE_SIZE,
                                  count,
                                  1);
                    free_pages -= count;
                    break;
                }
                index +=
                    (owner.end - owner.start) / PAGE_SIZE;
            }
        }
        return free_pages != 0;
    }
    return 0;
}

uint64_t pmm_alloc (
    size_t pages, uint64_t limit
)
{
    if (!pages || pages > free_pages)
    {
        return 0;
    }
    limit &= ~(PAGE_SIZE - 1);

    // Prefer high memory for unrestricted allocations.
    uint64_t base = managed_pages;
    for (size_t i = managed.count; i > 0; i--)
    {
        range_t range = managed.ranges[i - 1];
        base -= (range.end - range.start) / PAGE_SIZE;
        uint64_t end =
            range.end < limit ? range.end : limit;
        if (end <= range.start)
        {
            continue;
        }
        size_t run = 0;
        uint64_t capacity = (end - range.start) / PAGE_SIZE;
        for (uint64_t j = capacity; j; j--)
        {
            if (j + run < pages)
            {
                break;
            }
            if (!run && j >= 8 && (base + j) % 8 == 0 &&
                allocated[(base + j) / 8 - 1] == 0xFF)
            {
                j -= 7;
                continue;
            }
            if (page_allocated(base + j - 1))
            {
                run = 0;
            }
            else if (++run == pages)
            {
                set_allocated(base + j - 1, pages, 1);
                free_pages -= pages;
                return range.start + (j - 1) * PAGE_SIZE;
            }
        }
    }
    return 0;
}

int pmm_free (
    uint64_t address, size_t pages
)
{
    if (!pages || (address & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - address) / PAGE_SIZE)
    {
        return 0;
    }
    uint64_t end = address + pages * PAGE_SIZE;
    uint64_t base = 0;
    for (size_t i = 0; i < managed.count; i++)
    {
        range_t range = managed.ranges[i];
        if (address >= range.start && end <= range.end)
        {
            uint64_t first =
                base + (address - range.start) / PAGE_SIZE;
            for (size_t j = 0; j < pages; j++)
            {
                if (!page_allocated(first + j))
                {
                    return 0;
                }
            }
            set_allocated(first, pages, 0);
            free_pages += pages;
            return 1;
        }
        base += (range.end - range.start) / PAGE_SIZE;
    }
    return 0;
}

uint64_t pmm_available_pages (
    void
)
{
    return free_pages;
}

uint64_t pmm_total_pages (
    void
)
{
    return managed_pages;
}

uint64_t pmm_release_runtime_module (
    const boot_module_t *module
)
{
    if (module != runtime || !runtime_pages.end)
    {
        return 0;
    }
    size_t count =
        (runtime_pages.end - runtime_pages.start) /
        PAGE_SIZE;
    if (!pmm_free(runtime_pages.start, count))
    {
        return 0;
    }
    runtime_pages = (range_t){0};
    return count;
}
