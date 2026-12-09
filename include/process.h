#ifndef KERNOS_PROCESS_H
#define KERNOS_PROCESS_H

#include "idt.h"
#include "paging.h"

#define USER_SYSCALL_VECTOR 0x80

enum
{
    USER_WRITE = 1,
    USER_READ,
    USER_EXIT,
    USER_GETPID
};

typedef struct
{
    uint64_t vector, error, rip, address;
    int status, faulted;
} process_result_t;

int process_enter (vm_space_t *space,
                   uintptr_t entry,
                   uintptr_t stack,
                   process_result_t *result);
int process_interrupt (interrupt_frame_t *frame,
                       uint64_t fault_address);
int process_selftest (void);
int process_input_key (unsigned key);

#endif
