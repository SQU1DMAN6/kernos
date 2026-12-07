#ifndef PAGING_H
#define PAGING_H

#include <stddef.h>
#include <stdint.h>

#define PAGE_SIZE 4096ULL
#define BOOT_IDENTITY_LIMIT (1ULL << 32)

typedef enum
{
    VM_RAM,
    VM_DEVICE
} vm_memory_type_t;

void paging_init (void);
uint64_t physical_address_limit (void);
void *vm_map_physical (uint64_t physical,
                       size_t size,
                       vm_memory_type_t type);
void *vm_map_framebuffer (uint64_t physical,
                          size_t size,
                          int *write_combining);
int vm_unmap (void *pointer, size_t size);

#endif
