#include "../include/selftest.h"
#include "../include/memory.h"
#include "../include/paging.h"
#include "../include/pmm.h"
#include "../include/serial.h"

static int fragmented_pages (
    void
)
{
    static uint64_t pages[600];
    size_t count = 0;
    uint64_t before = pmm_available_pages();
    for (; count < sizeof(pages) / sizeof(*pages); count++)
    {
        pages[count] = pmm_alloc(1, BOOT_IDENTITY_LIMIT);
        if (!pages[count])
        {
            break;
        }
    }
    int passed =
        count == sizeof(pages) / sizeof(*pages) &&
        !pmm_alloc(before + 1, physical_address_limit()) &&
        !pmm_free(0, 1);
    for (size_t parity = 0; parity < 2; parity++)
    {
        for (size_t i = parity; i < count; i += 2)
        {
            passed = pmm_free(pages[i], 1) && passed;
        }
    }
    return passed && pmm_available_pages() == before;
}

static int independent_spaces (
    uint64_t kernel_physical
)
{
    vm_space_t first = {0}, second = {0};
    uint64_t before = pmm_available_pages();
    int passed = 0;
    if (vm_space_create(&first) &&
        vm_space_create(&second) &&
        vm_user_alloc(&first,
                      VM_USER_IMAGE,
                      VM_USER_WRITE) &&
        vm_user_alloc(&second,
                      VM_USER_IMAGE,
                      VM_USER_WRITE))
    {
        *(uint64_t *)vm_user_translate(&first,
                                       VM_USER_IMAGE,
                                       0) = 71;
        *(uint64_t *)vm_user_translate(&second,
                                       VM_USER_IMAGE,
                                       0) = 72;
        volatile uint64_t *user = (void *)VM_USER_IMAGE;
        vm_space_activate(&first);
        volatile uint64_t *kernel = vm_map_physical(
            kernel_physical, PAGE_SIZE, VM_RAM
        );
        passed =
            kernel && *user == 71 &&
            !vm_space_destroy(&first) &&
            vm_user_protect(&first, VM_USER_IMAGE, 0) &&
            !vm_user_translate(&first,
                               VM_USER_IMAGE,
                               VM_USER_WRITE) &&
            !vm_user_translate(&first,
                               (uintptr_t)kernel,
                               0);
        if (kernel)
        {
            *kernel = 73;
            vm_space_activate(&second);
            passed = *user == 72 && *kernel == 73 && passed;
            passed = vm_unmap((void *)kernel, PAGE_SIZE) &&
                     passed;
        }
        passed =
            vm_user_unmap(&second, VM_USER_IMAGE) && passed;
        passed =
            !vm_user_translate(&second, VM_USER_IMAGE, 0) &&
            passed;
        vm_space_activate(0);
    }
    if (first.root)
    {
        passed = vm_space_destroy(&first) && passed;
    }
    if (second.root)
    {
        passed = vm_space_destroy(&second) && passed;
    }
    return passed && pmm_available_pages() == before;
}

int kernel_selftest (
    void
)
{
    __asm__ volatile("int3");
    uint64_t physical =
        pmm_alloc(2, physical_address_limit());
    if (!physical)
    {
        return 0;
    }

    volatile uint64_t *memory =
        vm_map_physical(physical, 2 * PAGE_SIZE, VM_RAM);
    int mapped = 0;
    if (memory)
    {
        const size_t boundary = PAGE_SIZE / sizeof(*memory);
        memory[boundary - 1] = 0xA55AA55AA55AA55AULL;
        memory[boundary] = 0x5AA55AA55AA55AA5ULL;
        mapped =
            memory[boundary - 1] == 0xA55AA55AA55AA55AULL &&
            memory[boundary] == 0x5AA55AA55AA55AA5ULL;
        if (!vm_unmap((void *)memory, 2 * PAGE_SIZE))
        {
            return 0;
        }
    }

    int spaces = mapped && independent_spaces(physical);
    int released =
        pmm_free(physical, 2) && !pmm_free(physical, 2);
    size_t used = heap_used();
    void *first = kmalloc(17);
    void *second = kmalloc(33);
    int aligned =
        first && second &&
        (((uintptr_t)first | (uintptr_t)second) & 15) == 0;
    kfree(second);
    kfree(first);

    int passed = spaces && fragmented_pages() && released &&
                 aligned && heap_used() == used;
    if (passed)
    {
        serial_write_string(
            "[ TEST ] Independent address spaces and "
            "physical pages passed\n"
        );
    }
    serial_write_string(
        passed ? "[ TEST ] MMU and heap passed at "
               : "[ TEST ] MMU or heap failed at "
    );
    serial_write_hex64(physical);
    serial_write_char('\n');
    return passed;
}
