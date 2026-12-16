#ifndef KERNOS_PROCESS_TTY_H
#define KERNOS_PROCESS_TTY_H

#include "../include/paging.h"

typedef struct tty tty_t;

tty_t *tty_prepare_child (uint64_t owner, uint64_t handle);
void tty_attach (tty_t *tty, uint64_t child);
void tty_task_exit (uint64_t pid);
int64_t tty_call (const vm_space_t *space,
                  uint64_t pid,
                  tty_t *attached,
                  uint64_t op,
                  uintptr_t address,
                  size_t size);
int64_t tty_legacy (tty_t *tty,
                    const vm_space_t *space,
                    uint64_t call,
                    uintptr_t a,
                    uintptr_t b,
                    uintptr_t c);
int64_t
tty_write (tty_t *tty, const void *bytes, size_t count);
int64_t tty_read (tty_t *tty, void *bytes, size_t count);

#endif
