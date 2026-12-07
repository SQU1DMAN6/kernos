#include "../../include/paging.h"
#include "../../include/pmm.h"
#include <cpuid.h>

#define PAGE_PRESENT 1ULL
#define PAGE_WRITABLE 2ULL
#define PAGE_DEVICE 0x18ULL
#define PAGE_LARGE 0x80ULL
#define PAGE_PAT 0x80ULL
#define LARGE_PAGE_PAT 0x1000ULL
#define LARGE_PAGE_SIZE (512 * PAGE_SIZE)
#define PAGE_ADDRESS 0x000FFFFFFFFFF000ULL
#define PAGE_NX (1ULL << 63)
#define IA32_PAT 0x277
#define PAT_WRITE_COMBINING 1ULL
#define CR0_CACHE_DISABLE (1ULL << 30)
#define CR0_NOT_WRITE_THROUGH (1ULL << 29)
#define MAPPING_BASE 0xFFFF800000000000ULL
#define MAPPING_LIMIT 0xFFFFC00000000000ULL

extern uint64_t boot_pml4[512];
extern uint64_t boot_pd[2048];
static uintptr_t next_mapping = MAPPING_BASE;
static uint64_t address_limit;
static uint64_t data_flags;
static uint64_t framebuffer_flags;

static void flush_translations (
    void
)
{
    uintptr_t root;
    __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3"
                     : "=&r"(root)::"memory");
}

static void enable_framebuffer_pat (
    void
)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr"
                     : "=a"(low), "=d"(high)
                     : "c"(IA32_PAT));

    // Leave the RAM and device entries used by the boot
    // tables alone. Entry seven is unused until the
    // framebuffer mapping is built.
    uint32_t updated =
        (high & 0x00FFFFFFU) | (PAT_WRITE_COMBINING << 24);
    if (updated != high)
    {
        // Only the boot processor is running and interrupts
        // are still disabled.
        uintptr_t cr0;
        __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
        uintptr_t uncached = (cr0 | CR0_CACHE_DISABLE) &
                             ~CR0_NOT_WRITE_THROUGH;
        __asm__ volatile(
            "mov %0, %%cr0; wbinvd" ::"r"(uncached)
            : "memory"
        );
        flush_translations();
        __asm__ volatile("wrmsr; wbinvd" ::"a"(low),
                         "d"(updated),
                         "c"(IA32_PAT)
                         : "memory");
        flush_translations();
        __asm__ volatile("mov %0, %%cr0" ::"r"(cr0)
                         : "memory");
    }
    framebuffer_flags = PAGE_PAT | PAGE_DEVICE;
}

void paging_init (
    void
)
{
    unsigned eax, ebx, ecx, edx;
    unsigned bits = 36;
    if (__get_cpuid(0x80000008, &eax, &ebx, &ecx, &edx))
    {
        unsigned width = eax & 0xFF;
        if (width >= 32 && width <= 52)
        {
            bits = width;
        }
    }
    address_limit = 1ULL << bits;
    if (__get_cpuid(0x80000001, &eax, &ebx, &ecx, &edx) &&
        (edx & (1U << 20)))
    {
        uint32_t low, high;
        __asm__ volatile("rdmsr"
                         : "=a"(low), "=d"(high)
                         : "c"(0xC0000080));
        low |= 1U << 11;
        __asm__ volatile("wrmsr" ::"a"(low),
                         "d"(high),
                         "c"(0xC0000080)
                         : "memory");
        data_flags = PAGE_NX;
    }
    if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) &&
        (edx & (1U << 16)))
    {
        enable_framebuffer_pat();
    }
}

uint64_t physical_address_limit (
    void
)
{
    return address_limit;
}

static uint64_t *leaf_for (
    uintptr_t virtual, int create
)
{
    uint64_t *table = boot_pml4;
    for (unsigned shift = 39; shift > 12; shift -= 9)
    {
        uint64_t *entry = &table[(virtual >> shift) & 511];
        if (!(*entry & PAGE_PRESENT))
        {
            if (!create)
            {
                return 0;
            }
            uint64_t physical =
                pmm_alloc(1, BOOT_IDENTITY_LIMIT);
            if (!physical)
            {
                return 0;
            }
            uint64_t *fresh = (void *)(uintptr_t)physical;
            for (size_t i = 0; i < 512; i++)
            {
                fresh[i] = 0;
            }
            *entry =
                physical | PAGE_WRITABLE | PAGE_PRESENT;
        }
        table = (void *)(uintptr_t)(*entry & PAGE_ADDRESS);
    }
    return &table[(virtual >> 12) & 511];
}

static void *map_physical (
    uint64_t physical, size_t size, uint64_t cache_flags
)
{
    if (!size || physical >= address_limit ||
        size > address_limit - physical)
    {
        return 0;
    }

    uint64_t offset = physical & (PAGE_SIZE - 1);
    uint64_t range =
        (offset + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (range > MAPPING_LIMIT - next_mapping)
    {
        return 0;
    }

    uint64_t flags = PAGE_PRESENT | PAGE_WRITABLE |
                     data_flags | cache_flags;

    uintptr_t start = next_mapping;
    uint64_t page = physical - offset;
    uintptr_t current = start;
    for (; current < start + range;
         current += PAGE_SIZE, page += PAGE_SIZE)
    {
        uint64_t *entry = leaf_for(current, 1);
        if (!entry)
        {
            // The range has not been published. Retain
            // empty tables for a retry.
            while (current > start)
            {
                current -= PAGE_SIZE;
                *leaf_for(current, 0) = 0;
            }
            return 0;
        }
        *entry = page | flags;
    }

    next_mapping = current;
    return (void *)(start + offset);
}

void *vm_map_physical (
    uint64_t physical, size_t size, vm_memory_type_t type
)
{
    return map_physical(
        physical, size, type == VM_DEVICE ? PAGE_DEVICE : 0
    );
}

static int split_identity_page (
    uint64_t *entry
)
{
    if (!(*entry & PAGE_LARGE))
    {
        return 1;
    }

    uint64_t physical = pmm_alloc(1, BOOT_IDENTITY_LIMIT);
    if (!physical)
    {
        return 0;
    }

    uint64_t base =
        *entry & PAGE_ADDRESS & ~(LARGE_PAGE_SIZE - 1);
    uint64_t flags = *entry & ~(PAGE_ADDRESS | PAGE_LARGE);
    if (*entry & LARGE_PAGE_PAT)
    {
        flags |= PAGE_PAT;
    }
    uint64_t *table = (void *)(uintptr_t)physical;
    for (unsigned i = 0; i < 512; i++)
    {
        table[i] = (base + i * PAGE_SIZE) | flags;
    }
    *entry = physical | PAGE_PRESENT | PAGE_WRITABLE;
    return 1;
}

void *vm_map_framebuffer (
    uint64_t physical, size_t size, int *write_combining
)
{
    *write_combining = 0;
    if (!size || physical < PAGE_SIZE ||
        physical >= address_limit ||
        size > address_limit - physical)
    {
        return 0;
    }

    uint64_t end = physical + size;
    if (end > BOOT_IDENTITY_LIMIT)
    {
        // A crossing range retains a single memory type in
        // the low alias and in the high mapping.
        uint64_t flags = physical >= BOOT_IDENTITY_LIMIT
                             ? framebuffer_flags
                             : 0;
        uint64_t cache = flags ? flags : PAGE_DEVICE;
        if (physical < BOOT_IDENTITY_LIMIT)
        {
            cache = 0;
        }
        void *address = map_physical(physical, size, cache);
        *write_combining = address && flags;
        return address;
    }

    if (framebuffer_flags)
    {
        unsigned first = physical / LARGE_PAGE_SIZE;
        unsigned last = (end - 1) / LARGE_PAGE_SIZE;
        for (unsigned i = first; i <= last; i++)
        {
            if (!split_identity_page(&boot_pd[i]))
            {
                flush_translations();
                return (void *)(uintptr_t)physical;
            }
        }

        // Retype the existing identity pages in place.
        // Keeping a second alias with the old type is
        // unsafe.
        __asm__ volatile("wbinvd" ::: "memory");
        for (uint64_t page = physical & ~(PAGE_SIZE - 1);
             page < end;
             page += PAGE_SIZE)
        {
            uint64_t *entry = leaf_for(page, 0);
            *entry = (*entry & ~(PAGE_DEVICE | PAGE_PAT)) |
                     framebuffer_flags;
        }
        flush_translations();
        *write_combining = 1;
    }

    return (void *)(uintptr_t)physical;
}

int vm_unmap (
    void *pointer, size_t size
)
{
    uintptr_t address = (uintptr_t)pointer;
    if (!size || address < MAPPING_BASE ||
        address >= next_mapping ||
        size > next_mapping - address)
    {
        return 0;
    }

    uintptr_t start = address & ~(PAGE_SIZE - 1);
    uintptr_t end =
        (address + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    for (uintptr_t page = start; page < end;
         page += PAGE_SIZE)
    {
        uint64_t *entry = leaf_for(page, 0);
        if (!entry || !(*entry & PAGE_PRESENT))
        {
            return 0;
        }
    }
    for (uintptr_t page = start; page < end;
         page += PAGE_SIZE)
    {
        *leaf_for(page, 0) = 0;
        __asm__ volatile("invlpg (%0)" ::"r"(page)
                         : "memory");
    }
    if (end == next_mapping)
    {
        next_mapping = start;
    }
    return 1;
}
