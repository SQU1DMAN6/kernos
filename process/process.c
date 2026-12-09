#include "../include/process.h"
#include "../include/keyboard.h"
#include "../include/pmm.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/terminal.h"
#include "io.h"

#define KERNEL_STACK_PAGES 4
#define PROCESS_INPUT_SIZE 128
#define CR0_TASK_SWITCHED (1UL << 3)

typedef struct
{
    uint64_t pid;
    const vm_space_t *space;
    uint64_t kernel_stack;
    uintptr_t entry, stack;
    process_result_t result;
    user_io_t io;
    uint8_t input[PROCESS_INPUT_SIZE];
    unsigned input_head, input_tail;
} process_t;

static process_t *current;
static uint64_t next_pid = 1;

extern void arch_enter_user (uintptr_t entry,
                             uintptr_t stack);
extern _Noreturn void arch_leave_user (void);
extern const uint8_t user_probe_start[], user_probe_end[];
extern const uint64_t user_probe_entries[5];

int process_enter (
    vm_space_t *space,
    uintptr_t entry,
    uintptr_t stack,
    process_result_t *result
)
{
    if (!vm_nx_supported())
    {
        return K_UNSUPPORTED;
    }
    if (current)
    {
        return K_BUSY;
    }
    if ((stack & 15) ||
        !vm_user_translate(space, entry, VM_USER_EXEC) ||
        !vm_user_translate(space, stack - 1, VM_USER_WRITE))
    {
        return K_INVALID;
    }

    uint64_t kernel_stack =
        pmm_alloc(KERNEL_STACK_PAGES, BOOT_IDENTITY_LIMIT);
    if (!kernel_stack)
    {
        return K_NOMEM;
    }
    process_t process = {.pid = next_pid++,
                         .space = space,
                         .kernel_stack = kernel_stack,
                         .entry = entry,
                         .stack = stack};
    uintptr_t flags, cr0;
    __asm__ volatile("pushfq; pop %0; cli; mov %%cr0, %1"
                     : "=r"(flags), "=r"(cr0)::"memory");
    uintptr_t restricted = cr0 | CR0_TASK_SWITCHED;
    // The initial ABI uses general-purpose registers.
    // User attempts to touch extended state trap.
    __asm__ volatile("mov %0, %%cr0" ::"r"(restricted)
                     : "memory");
    current = &process;
    idt_set_kernel_stack(process.kernel_stack +
                         KERNEL_STACK_PAGES * PAGE_SIZE);
    vm_space_activate(space);
    arch_enter_user(process.entry, process.stack);
    vm_space_activate(0);
    user_io_close(&process.io);
    idt_set_kernel_stack(0);
    current = 0;
    __asm__ volatile("mov %0, %%cr0" ::"r"(cr0) : "memory");
    pmm_free(process.kernel_stack, KERNEL_STACK_PAGES);
    *result = process.result;
    __asm__ volatile("push %0; popfq" ::"r"(flags)
                     : "memory");
    return 0;
}

static int64_t console_write (
    uint64_t fd, uintptr_t address, uint64_t size
)
{
    if (fd != 1 && fd != 2)
    {
        return K_INVALID;
    }
    if (!user_buffer(current->space, address, size, 0))
    {
        return K_RANGE;
    }

    // Limit work in the interrupt gate. A caller may retry
    // a short write.
    if (size > PAGE_SIZE)
    {
        size = PAGE_SIZE;
    }
    char buffer[128];
    for (size_t used = 0; used < size;)
    {
        size_t chunk = size - used;
        if (chunk > sizeof(buffer))
        {
            chunk = sizeof(buffer);
        }
        memcpy(buffer,
               (const void *)(address + used),
               chunk);
        terminal_write(buffer, chunk);
        used += chunk;
    }
    return size;
}

int process_input_key (
    unsigned key
)
{
    if (!current)
    {
        return 0;
    }
    if ((key >= 32 && key < 127) || key == '\n' ||
        key == '\t' || key == '\b')
    {
        unsigned head = current->input_head;
        if (head - current->input_tail < PROCESS_INPUT_SIZE)
        {
            current->input[head % PROCESS_INPUT_SIZE] = key;
            current->input_head++;
        }
    }
    return 1;
}

static int64_t console_read (
    uint64_t fd, uintptr_t address, uint64_t size
)
{
    if (fd)
    {
        return K_INVALID;
    }
    if (!user_buffer(
            current->space, address, size, VM_USER_WRITE
        ))
    {
        return K_RANGE;
    }
    if (!size)
    {
        return 0;
    }

    // The normal keyboard decoder routes all foreground
    // events to this process until its syscall returns.
    render_terminal();
    keyboard_poll_sources();
    keyboard_process();
    uint8_t buffer[PROCESS_INPUT_SIZE];
    size_t count =
        current->input_head - current->input_tail;
    if (count > size)
    {
        count = size;
    }
    if (!count)
    {
        return K_AGAIN;
    }
    for (size_t i = 0; i < count; i++)
    {
        buffer[i] = current->input[current->input_tail++ %
                                   PROCESS_INPUT_SIZE];
    }
    memcpy((void *)address, buffer, count);
    return count;
}

int process_interrupt (
    interrupt_frame_t *frame, uint64_t fault_address
)
{
    if (!current)
    {
        return 0;
    }
    if (frame->vector == USER_SYSCALL_VECTOR)
    {
        switch (frame->rax)
        {
        case USER_WRITE:
            frame->rax = console_write(frame->rdi,
                                       frame->rsi,
                                       frame->rdx);
            return 1;
        case USER_READ:
            frame->rax = console_read(frame->rdi,
                                      frame->rsi,
                                      frame->rdx);
            return 1;
        case USER_EXIT:
            current->result.status = (int32_t)frame->rdi;
            serial_write_string("[ PROCESS ] Exit PID ");
            serial_write_hex64(current->pid);
            serial_write_string(" status ");
            serial_write_hex32(current->result.status);
            serial_write_char('\n');
            arch_leave_user();
        case USER_GETPID:
            frame->rax = current->pid;
            return 1;
        default:
            frame->rax = user_io_call(&current->io,
                                      current->space,
                                      frame->rax,
                                      frame->rdi,
                                      frame->rsi,
                                      frame->rdx);
            return 1;
        }
    }
    if (frame->vector >= 32 || frame->vector == 2 ||
        frame->vector == 8 || frame->vector == 18)
    {
        return 0;
    }
    current->result =
        (process_result_t){.faulted = 1,
                           .vector = frame->vector,
                           .error = frame->error,
                           .rip = frame->rip,
                           .address = fault_address};
    serial_write_string("[ USER FAULT ] PID ");
    serial_write_hex64(current->pid);
    serial_write_string(" vector ");
    serial_write_hex32(frame->vector);
    serial_write_string(" error ");
    serial_write_hex64(frame->error);
    serial_write_string(" RIP ");
    serial_write_hex64(frame->rip);
    if (frame->vector == 14)
    {
        serial_write_string(" CR2 ");
        serial_write_hex64(fault_address);
    }
    serial_write_char('\n');
    arch_leave_user();
}

int process_selftest (
    void
)
{
    const uintptr_t data = VM_USER_IMAGE + PAGE_SIZE;
    const uintptr_t stack =
        VM_USER_LIMIT - VM_USER_STACK_SIZE;
    const uintptr_t addresses[] = {
        0, 0x100000, data, data, stack - PAGE_SIZE};
    // Present, write, user and instruction-fetch error
    // bits.
    const uint64_t errors[] = {0, 5, 7, 21, 6};
    uint64_t before = pmm_available_pages();
    for (unsigned i = 0;
         i < sizeof(addresses) / sizeof(*addresses);
         i++)
    {
        vm_space_t space = {0};
        int passed =
            vm_space_create(&space) &&
            vm_user_alloc(&space,
                          VM_USER_IMAGE,
                          VM_USER_EXEC) &&
            vm_user_alloc(&space, data, 0) &&
            vm_user_alloc(&space,
                          VM_USER_LIMIT - PAGE_SIZE,
                          VM_USER_WRITE);
        if (passed)
        {
            memcpy(
                vm_user_translate(&space, VM_USER_IMAGE, 0),
                user_probe_start,
                (uintptr_t)user_probe_end -
                    (uintptr_t)user_probe_start
            );
            process_result_t result;
            passed =
                process_enter(&space,
                              VM_USER_IMAGE +
                                  user_probe_entries[i],
                              VM_USER_LIMIT,
                              &result) == 0;
            if (passed)
            {
                passed =
                    i ? result.vector == 14 &&
                            (result.error & 31) ==
                                errors[i] &&
                            result.address == addresses[i]
                      : !result.vector &&
                            result.status == 23;
            }
        }
        if (space.root)
        {
            passed = vm_space_destroy(&space) && passed;
        }
        if (!passed || pmm_available_pages() != before)
        {
            return 0;
        }
    }
    serial_write_string(
        "[ TEST ] Ring 3 protection and return passed\n"
    );
    return 1;
}
