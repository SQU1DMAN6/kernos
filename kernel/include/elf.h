#ifndef KERNOS_ELF_H
#define KERNOS_ELF_H

#include <stdint.h>

int64_t elf_spawn_args (const char *path,
                        int argc,
                        char *const argv[]);
int64_t elf_spawn (const char *path);
int elf_run (const char *path,
             int argc,
             char *const argv[]);
int elf_run_storage_startup (void);

#endif
