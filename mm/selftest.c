#include "../include/selftest.h"
#include "../include/memory.h"
#include "../include/paging.h"
#include "../include/pmm.h"
#include "../include/serial.h"

int kernel_selftest (
    void
)
{
    __asm__ volatile("int3");
    uint64_t physical =
        pmm_alloc(2, physical_address_limit());
    if (!physical)
        return 0;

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
            return 0;
    }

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

    int passed = mapped && released && aligned &&
                 heap_used() == used;
    serial_write_string(
        passed ? "[ TEST ] MMU and heap passed at "
               : "[ TEST ] MMU or heap failed at "
    );
    serial_write_hex64(physical);
    serial_write_char('\n');
    return passed;
}
