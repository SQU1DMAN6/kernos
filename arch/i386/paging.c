#include "../../include/paging.h"
#include <cpuid.h>

#define PAGE_SIZE (1U << 21)
#define PAGE_COUNT 512U
#define WINDOW_BASE (PAGE_SIZE * PAGE_COUNT)

#define PAGE_PRESENT (1U << 0)
#define PAGE_WRITABLE (1U << 1)
#define PAGE_WRITE_THROUGH (1U << 3)
#define PAGE_CACHE_DISABLE (1U << 4)
#define PAGE_LARGE (1U << 7)

#define CR4_PAE (1U << 5)
#define CR0_PAGING (1U << 31)
#define CPUID_PAE (1U << 6)

static uint64_t pdpt[4] __attribute__((aligned(32)));
static uint64_t identity_pages[PAGE_COUNT]
    __attribute__((aligned(4096)));
static uint64_t framebuffer_pages[PAGE_COUNT]
    __attribute__((aligned(4096)));

volatile uint8_t *map_high_framebuffer (
    uint64_t address, uint64_t size
)
{
    uint32_t eax, ebx, ecx, edx;

    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) ||
        !(edx & CPUID_PAE))
    {
        return 0;
    }

    unsigned int physical_bits = 36;
    if (__get_cpuid(0x80000008, &eax, &ebx, &ecx, &edx))
    {
        physical_bits = eax & 0xFF;
    }

    uint32_t offset = address & (PAGE_SIZE - 1U);
    if (physical_bits < 36 || physical_bits > 52 ||
        size == 0 || size > WINDOW_BASE - offset ||
        address >= (1ULL << physical_bits) ||
        size > (1ULL << physical_bits) - address)
    {
        return 0;
    }

    // Keep the kernel, its stack and the paging structures
    // identity mapped. The Multiboot tags have been
    // consumed.
    for (uint32_t i = 0; i < PAGE_COUNT; i++)
    {
        identity_pages[i] = (i * PAGE_SIZE) | PAGE_LARGE |
                            PAGE_WRITABLE | PAGE_PRESENT;
    }

    uint64_t page = address - offset;
    uint32_t count =
        (offset + (uint32_t)size + PAGE_SIZE - 1U) /
        PAGE_SIZE;
    for (uint32_t i = 0; i < count; i++, page += PAGE_SIZE)
    {
        framebuffer_pages[i] = page | PAGE_LARGE |
                               PAGE_CACHE_DISABLE |
                               PAGE_WRITE_THROUGH |
                               PAGE_WRITABLE | PAGE_PRESENT;
    }

    pdpt[0] = (uintptr_t)identity_pages | PAGE_PRESENT;
    pdpt[1] = (uintptr_t)framebuffer_pages | PAGE_PRESENT;

    // GRUB's 32-bit Multiboot entry has paging disabled.
    // Set PAE before loading the physical address of the
    // PDPT.
    uint32_t cr0, cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile("mov %0, %%cr4"
                     :
                     : "r"(cr4 | CR4_PAE));
    __asm__ volatile("mov %0, %%cr3"
                     :
                     : "r"(pdpt)
                     : "memory");
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %0, %%cr0"
                     :
                     : "r"(cr0 | CR0_PAGING)
                     : "memory");

    return (volatile uint8_t *)(WINDOW_BASE + offset);
}
