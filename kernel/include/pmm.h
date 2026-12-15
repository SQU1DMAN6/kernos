#ifndef PMM_H
#define PMM_H

#include "boot.h"

int pmm_init (const boot_info_t *boot,
              uint64_t device_base,
              uint64_t device_size);
uint64_t pmm_alloc (size_t pages, uint64_t limit);
int pmm_free (uint64_t address, size_t pages);
uint64_t
pmm_release_runtime_module (const boot_module_t *module);
uint64_t pmm_total_pages (void);
uint64_t pmm_available_pages (void);

#endif
