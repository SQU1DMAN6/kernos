#ifndef KERNOS_PROCESS_H
#define KERNOS_PROCESS_H

#include "idt.h"
#include "paging.h"
#include "user_services.h"

#define USER_SYSCALL_VECTOR 0x80

enum
{
    USER_WRITE = 1,
    USER_READ,
    USER_EXIT,
    USER_GETPID
};

typedef user_exit_t process_result_t;

int64_t process_spawn (vm_space_t *space,
                       uintptr_t entry,
                       uintptr_t stack);
int process_pump (void);
void process_preempt (const interrupt_frame_t *frame);
int process_enter (vm_space_t *space,
                   uintptr_t entry,
                   uintptr_t stack,
                   process_result_t *result);
int process_interrupt (interrupt_frame_t *frame,
                       uint64_t fault_address);
int process_selftest (void);
int process_input_key (unsigned key);
void process_release_routed_input (void);
void process_input_event (const user_event_t *event);

#endif
