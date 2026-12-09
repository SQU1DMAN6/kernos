#include "../include/memory.h"
#include "../include/paging.h"
#include "../include/pmm.h"
#include <stdint.h>

#define KERNEL_HEAP_SIZE (1024 * 1024)
#define HEAP_ALIGNMENT 16

typedef struct heap_block
{
    size_t size;
    struct heap_block *next;
    int free;
} __attribute__((aligned(HEAP_ALIGNMENT))) heap_block_t;

static heap_block_t *heap_head;

int heap_init (
    void
)
{
    uint64_t address =
        pmm_alloc(KERNEL_HEAP_SIZE / PAGE_SIZE,
                  BOOT_IDENTITY_LIMIT);
    if (!address)
        return 0;
    heap_head = (heap_block_t *)(uintptr_t)address;
    *heap_head = (heap_block_t){
        .size = KERNEL_HEAP_SIZE - sizeof(*heap_head),
        .free = 1,
    };
    return 1;
}

void *kmalloc (
    size_t size
)
{
    if (!size ||
        size > KERNEL_HEAP_SIZE - sizeof(heap_block_t))
        return 0;
    size = (size + HEAP_ALIGNMENT - 1) &
           ~(size_t)(HEAP_ALIGNMENT - 1);

    for (heap_block_t *block = heap_head; block;
         block = block->next)
    {
        if (!block->free || block->size < size)
            continue;

        if (block->size >=
            size + sizeof(*block) + HEAP_ALIGNMENT)
        {
            heap_block_t *next =
                (void *)((uint8_t *)(block + 1) + size);
            *next = (heap_block_t){
                .size = block->size - size - sizeof(*block),
                .next = block->next,
                .free = 1,
            };
            block->size = size;
            block->next = next;
        }
        block->free = 0;
        return block + 1;
    }
    return 0;
}

void kfree (
    void *ptr
)
{
    if (!ptr)
        return;

    heap_block_t *block = (heap_block_t *)ptr - 1;
    block->free = 1;

    for (heap_block_t *current = heap_head;
         current && current->next;)
    {
        if (current->free && current->next->free)
        {
            current->size +=
                sizeof(*current) + current->next->size;
            current->next = current->next->next;
        }
        else
            current = current->next;
    }
}

size_t heap_total (
    void
)
{
    return KERNEL_HEAP_SIZE;
}

size_t heap_used (
    void
)
{
    size_t used = 0;
    for (heap_block_t *block = heap_head; block;
         block = block->next)
    {
        if (!block->free)
            used += block->size;
    }
    return used;
}

size_t heap_free (
    void
)
{
    size_t free = 0;
    for (heap_block_t *block = heap_head; block;
         block = block->next)
    {
        if (block->free)
            free += block->size;
    }
    return free;
}

size_t heap_allocation_cost (
    size_t size
)
{
    if (!size ||
        size > KERNEL_HEAP_SIZE - sizeof(heap_block_t))
    {
        return 0;
    }
    return ((size + HEAP_ALIGNMENT - 1) &
            ~(size_t)(HEAP_ALIGNMENT - 1)) +
           sizeof(heap_block_t);
}

size_t heap_largest_free (
    void
)
{
    size_t largest = 0;
    for (heap_block_t *block = heap_head; block;
         block = block->next)
    {
        if (block->free && block->size > largest)
        {
            largest = block->size;
        }
    }
    return largest;
}
