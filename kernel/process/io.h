#ifndef KERNOS_PROCESS_IO_H
#define KERNOS_PROCESS_IO_H

#include "../include/file_ops.h"
#include "../include/paging.h"
#include "../include/vfs.h"

typedef struct
{
    int files[8]; // Kernel descriptors plus one.
    int alternate;
    file_stage_t stage;
} user_io_t;

int user_copy_path (const vm_space_t *space,
                    uintptr_t address,
                    char path[FS_MAX_PATH]);
int user_buffer (const vm_space_t *space,
                 uintptr_t address,
                 size_t size,
                 unsigned flags);
int user_request (const vm_space_t *space,
                  uintptr_t address,
                  size_t size,
                  void *request,
                  size_t expected,
                  unsigned version,
                  unsigned permissions);
int64_t user_io_call (user_io_t *io,
                      const vm_space_t *space,
                      uint64_t call,
                      uintptr_t a,
                      uintptr_t b,
                      uintptr_t c);
int64_t user_file_v1 (user_io_t *io,
                      const vm_space_t *space,
                      uint64_t operation,
                      uintptr_t address,
                      size_t size);
void user_io_close (user_io_t *io);

#endif
