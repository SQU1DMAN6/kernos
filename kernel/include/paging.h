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

// Slot 1 is private. The boot identity and device slots
// are supervisor-only and shared.
#define VM_USER_BASE (1ULL << 39)
#define VM_USER_LIMIT (2ULL << 39)
#define VM_USER_IMAGE (VM_USER_BASE + 0x200000ULL)
#define VM_USER_STACK_SIZE (16 * PAGE_SIZE)

typedef struct
{
    uint64_t *root;
    uint64_t owned_pages;
} vm_space_t;

enum
{
    VM_USER_WRITE = 1,
    VM_USER_EXEC = 2
};

int vm_nx_supported (void);
int vm_space_create (vm_space_t *space);
int vm_space_destroy (vm_space_t *space);
void vm_space_activate (const vm_space_t *space);
// The address space owns frames created by this function.
int vm_user_alloc (vm_space_t *space,
                   uintptr_t address,
                   unsigned flags);
// The caller keeps ownership of the backing frame.
int vm_user_alloc_data (vm_space_t *space,
                        uintptr_t address);
int vm_user_map_readonly (vm_space_t *space,
                          uintptr_t address,
                          uint64_t physical);
int vm_user_protect (vm_space_t *space,
                     uintptr_t address,
                     unsigned flags);
int vm_user_unmap (vm_space_t *space, uintptr_t address);
void *vm_user_translate (const vm_space_t *space,
                         uintptr_t address,
                         unsigned flags);

#endif
