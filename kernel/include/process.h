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

int64_t process_spawn_elf (vm_space_t *space,
                           uintptr_t entry,
                           uintptr_t stack,
                           const char *canonical);
int process_admin_validate (uint64_t requester,
                            unsigned action,
                            uint64_t target);
const char *process_admin_name (uint64_t pid);
int process_admin_terminate (uint64_t target);
void process_admin_complete (uint64_t requester,
                             uint64_t request,
                             int result);
void process_admin_reset_input (void);

int process_pump (void);
void process_preempt (const interrupt_frame_t *frame);
int process_enter (vm_space_t *space,
                   uintptr_t entry,
                   uintptr_t stack,
                   process_result_t *result);
int process_enter_storage (vm_space_t *space,
                           uintptr_t entry,
                           uintptr_t stack,
                           process_result_t *result);
int process_enter_elf (vm_space_t *space,
                       uintptr_t entry,
                       uintptr_t stack,
                       process_result_t *result,
                       const char *canonical);
int process_interrupt (interrupt_frame_t *frame,
                       uint64_t fault_address);
int process_selftest (void);
int process_input_key (unsigned key);
void process_release_routed_input (void);
void process_input_event (const user_event_t *event);

#endif
