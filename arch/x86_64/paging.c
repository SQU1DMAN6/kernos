#include "../../include/paging.h"
#include "../../include/pmm.h"
#include <cpuid.h>

#define PAGE_PRESENT 1ULL
#define PAGE_WRITABLE 2ULL
#define PAGE_DEVICE 0x18ULL
#define PAGE_ADDRESS 0x000FFFFFFFFFF000ULL
#define PAGE_NX (1ULL << 63)
#define MAPPING_BASE 0xFFFF800000000000ULL
#define MAPPING_LIMIT 0xFFFFC00000000000ULL

extern uint64_t boot_pml4[512];
static uintptr_t next_mapping = MAPPING_BASE;
static uint64_t address_limit;
static uint64_t data_flags;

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
            bits = width;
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
                return 0;
            uint64_t physical =
                pmm_alloc(1, BOOT_IDENTITY_LIMIT);
            if (!physical)
                return 0;
            uint64_t *fresh = (void *)(uintptr_t)physical;
            for (size_t i = 0; i < 512; i++)
                fresh[i] = 0;
            *entry =
                physical | PAGE_WRITABLE | PAGE_PRESENT;
        }
        table = (void *)(uintptr_t)(*entry & PAGE_ADDRESS);
    }
    return &table[(virtual >> 12) & 511];
}

void *vm_map_physical (
    uint64_t physical, size_t size, vm_memory_type_t type
)
{
    if (!size || physical >= address_limit ||
        size > address_limit - physical)
        return 0;

    uint64_t offset = physical & (PAGE_SIZE - 1);
    uint64_t range =
        (offset + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (range > MAPPING_LIMIT - next_mapping)
        return 0;

    uint64_t flags =
        PAGE_PRESENT | PAGE_WRITABLE | data_flags;
    if (type == VM_DEVICE)
        flags |= PAGE_DEVICE;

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

int vm_unmap (
    void *pointer, size_t size
)
{
    uintptr_t address = (uintptr_t)pointer;
    if (!size || address < MAPPING_BASE ||
        address >= next_mapping ||
        size > next_mapping - address)
        return 0;

    uintptr_t start = address & ~(PAGE_SIZE - 1);
    uintptr_t end =
        (address + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    for (uintptr_t page = start; page < end;
         page += PAGE_SIZE)
    {
        uint64_t *entry = leaf_for(page, 0);
        if (!entry || !(*entry & PAGE_PRESENT))
            return 0;
    }
    for (uintptr_t page = start; page < end;
         page += PAGE_SIZE)
    {
        *leaf_for(page, 0) = 0;
        __asm__ volatile("invlpg (%0)" ::"r"(page)
                         : "memory");
    }
    if (end == next_mapping)
        next_mapping = start;
    return 1;
}
