#include "../include/process.h"
#include "../include/clock.h"
#include "../include/elf.h"
#include "../include/io.h"
#include "../include/keyboard.h"
#include "../include/pmm.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/string.h"
#include "../include/terminal.h"
#include "../include/timer.h"
#include "../include/user_memory.h"
#include "io.h"
#include "surface.h"
#include "surface_session.h"

#define KERNEL_STACK_PAGES 8
#define PROCESS_INPUT_SIZE 128
#define PROCESS_EVENT_SIZE 64
#define PROCESS_LIMIT 16
#define USER_ALLOCATIONS 64
#define USER_HEAP_BASE (VM_USER_BASE + (1ULL << 30))
#define CR0_TASK_SWITCHED (1UL << 3)

typedef enum
{
    UNUSED,
    RUNNABLE,
    EXITING,
    EXITED
} process_state_t;

typedef struct
{
    uint64_t pid, parent;
    vm_space_t space;
    uint64_t kernel_stack;
    interrupt_frame_t frame;
    _Alignas(16) uint8_t fp[512];
    process_state_t state;
    process_result_t result;
    user_io_t io;
    process_surfaces_t surfaces;
    char cwd[FS_MAX_PATH];
    uint8_t input[PROCESS_INPUT_SIZE];
    unsigned input_head, input_tail;
    user_event_t events[PROCESS_EVENT_SIZE];
    unsigned event_head, event_tail;
    int reset_input;
    uint64_t idle_until;
    struct
    {
        uintptr_t address;
        size_t pages;
    } allocations[USER_ALLOCATIONS];
} process_t;

static process_t processes[PROCESS_LIMIT];
static process_t *current, *foreground, *input_owner;
static process_t *forward_target;
static int routed_input;
static uint64_t next_pid = 1;
static unsigned next_slot;
static _Alignas(16) uint8_t initial_fp[512];
static int fp_ready;
static void queue_event (process_t *task,
                         const user_event_t *event);

extern void
arch_enter_user (const interrupt_frame_t *frame);
extern _Noreturn void arch_leave_user (void);
extern const uint8_t user_probe_start[], user_probe_end[];
extern const uint64_t user_probe_entries[5];

static void init_fp (
    void
)
{
    if (fp_ready)
    {
        return;
    }
    uintptr_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0; mov %%cr4, %1"
                     : "=r"(cr0), "=r"(cr4));
    cr0 =
        (cr0 | (1UL << 5) | 2) & ~(CR0_TASK_SWITCHED | 4UL);
    cr4 = (cr4 | (1UL << 9) | (1UL << 10)) & ~(1UL << 18);
    __asm__ volatile(
        "mov %0, %%cr0; mov %1, %%cr4" ::"r"(cr0), "r"(cr4)
        : "memory"
    );
    // Restore an entirely zeroed register file with the
    // architectural x87 and SSE reset control words.
    initial_fp[0] = 0x7F;
    initial_fp[1] = 0x03;
    initial_fp[24] = 0x80;
    initial_fp[25] = 0x1F;
    fp_ready = 1;
}

static int submit (
    vm_space_t *space,
    uintptr_t entry,
    uintptr_t stack,
    process_t **result
)
{
    if (!vm_nx_supported())
    {
        return K_UNSUPPORTED;
    }
    if ((stack & 15) ||
        !vm_user_translate(space, entry, VM_USER_EXEC) ||
        !vm_user_translate(space, stack - 1, VM_USER_WRITE))
    {
        return K_INVALID;
    }
    for (unsigned i = 0; i < PROCESS_LIMIT; i++)
    {
        process_t *task = &processes[i];
        if (task->state != UNUSED)
        {
            continue;
        }
        uint64_t kernel_stack =
            pmm_alloc(KERNEL_STACK_PAGES,
                      BOOT_IDENTITY_LIMIT);
        if (!kernel_stack)
        {
            return K_NOMEM;
        }
        memset(task, 0, sizeof(*task));
        task->pid = next_pid++;
        task->parent = current ? current->pid : 0;
        task->kernel_stack = kernel_stack;
        task->space = *space;
        space->root = 0;
        task->frame = (interrupt_frame_t){.rip = entry,
                                          .rsp = stack,
                                          .cs = 0x33,
                                          .ss = 0x2b,
                                          .rflags = 0x202};
        sys_pwd(task->cwd, sizeof(task->cwd));
        init_fp();
        memcpy(task->fp, initial_fp, sizeof(task->fp));
        task->state = RUNNABLE;
        *result = task;
        return 0;
    }
    return K_NOSPACE;
}

int64_t process_spawn (
    vm_space_t *space, uintptr_t entry, uintptr_t stack
)
{
    if (!timer_preemptive())
    {
        return K_UNSUPPORTED;
    }
    process_t *task;
    int status = submit(space, entry, stack, &task);
    return status < 0 ? status : (int64_t)task->pid;
}

static void reap (
    process_t *task
)
{
    if (task == foreground)
    {
        routed_input = 0;
        forward_target = 0;
    }
    if (forward_target == task)
    {
        forward_target = 0;
    }
    if (input_owner == task)
    {
        input_owner = task == foreground ? 0 : foreground;
        process_input_event(&(user_event_t){
            .type = INPUT_RESET});
    }
    user_io_close(&task->io);
    surface_close(&task->surfaces, &task->space);
    vm_space_destroy(&task->space);
    pmm_free(task->kernel_stack, KERNEL_STACK_PAGES);
    for (unsigned i = 0; i < PROCESS_LIMIT; i++)
    {
        process_t *child = &processes[i];
        if (child->state != UNUSED &&
            child->parent == task->pid)
        {
            child->parent = 0;
            if (child->state == EXITED)
            {
                child->state = UNUSED;
            }
            else
            {
                child->state = EXITING;
            }
        }
    }
    task->state = task == foreground || task->parent
                      ? EXITED
                      : UNUSED;
}

int process_pump (
    void
)
{
    for (unsigned i = 0; i < PROCESS_LIMIT; i++)
    {
        unsigned slot = (next_slot + i) % PROCESS_LIMIT;
        process_t *task = &processes[slot];
        if (task->state == EXITING)
        {
            reap(task);
        }
        if (task->state != RUNNABLE)
        {
            continue;
        }
        if (task->idle_until &&
            clock_ms() < task->idle_until)
        {
            continue;
        }
        task->idle_until = 0;
        next_slot = (slot + 1) % PROCESS_LIMIT;
        uintptr_t flags = interrupts_save();
        current = task;
        sys_use_cwd(task->cwd);
        idt_set_kernel_stack(task->kernel_stack +
                             KERNEL_STACK_PAGES *
                                 PAGE_SIZE);
        vm_space_activate(&task->space);
        __asm__ volatile("fxrstor64 %0" ::"m"(task->fp)
                         : "memory");
        arch_enter_user(&task->frame);
        __asm__ volatile("fxsave64 %0"
                         : "=m"(task->fp)::"memory");
        vm_space_activate(0);
        idt_set_kernel_stack(0);
        sys_use_cwd(0);
        current = 0;
        if (task->state == EXITING)
        {
            reap(task);
        }
        interrupts_restore(flags);
        return 1;
    }
    return 0;
}

void process_release_routed_input (
    void
)
{
    if (routed_input)
    {
        const user_event_t reset = {.type = INPUT_RESET};
        queue_event(forward_target, &reset);
        forward_target = 0;
        routed_input = 0;
    }
}

void process_preempt (
    const interrupt_frame_t *frame
)
{
    if (current && (frame->cs & 3) == 3)
    {
        current->frame = *frame;
        arch_leave_user();
    }
}

int process_enter (
    vm_space_t *space,
    uintptr_t entry,
    uintptr_t stack,
    process_result_t *result
)
{
    if (foreground || current)
    {
        return K_BUSY;
    }
    int status = submit(space, entry, stack, &foreground);
    if (status < 0)
    {
        return status;
    }
    input_owner = foreground;
    while (foreground->state != EXITED)
    {
        int dispatched = process_pump();
        uint64_t tick = timer_ticks;
        keyboard_poll_sources();
        keyboard_process();
        render_terminal();
        if (timer_preemptive() && !dispatched &&
            foreground->state != EXITED)
        {
            // The scheduler timer also wakes this loop for
            // polled devices.
            uint64_t flags = interrupts_save();
            if (tick == timer_ticks && !keyboard_pending())
            {
                __asm__ volatile("sti; hlt" ::: "memory");
            }
            interrupts_restore(flags);
        }
    }
    *result = foreground->result;
    foreground->state = UNUSED;
    foreground = input_owner = 0;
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
    if (!user_buffer(&current->space, address, size, 0))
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
    process_t *task = foreground;
    if (!task)
    {
        return 0;
    }
    if ((key >= 32 && key < 127) || key == '\n' ||
        key == '\t' || key == '\b')
    {
        unsigned head = task->input_head;
        if (head - task->input_tail < PROCESS_INPUT_SIZE)
        {
            task->input[head % PROCESS_INPUT_SIZE] = key;
            task->input_head++;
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
            &current->space, address, size, VM_USER_WRITE
        ))
    {
        return K_RANGE;
    }
    if (!size)
    {
        return 0;
    }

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

static void queue_event (
    process_t *task, const user_event_t *event
)
{
    if (!task || task->state != RUNNABLE)
    {
        return;
    }
    task->idle_until = 0;
    if (event->type == INPUT_RESET ||
        task->event_head - task->event_tail ==
            PROCESS_EVENT_SIZE)
    {
        task->event_tail = task->event_head;
        task->reset_input = 1;
    }
    if (event->type != INPUT_RESET)
    {
        task->events[task->event_head++ %
                     PROCESS_EVENT_SIZE] = *event;
    }
}

void process_input_event (
    const user_event_t *event
)
{
    uint64_t flags = interrupts_save();
    queue_event(input_owner, event);
    if (routed_input && event->type == INPUT_RESET)
    {
        queue_event(forward_target, event);
    }
    interrupts_restore(flags);
}

static process_t *live_child (
    uint64_t pid
)
{
    for (unsigned i = 0; i < PROCESS_LIMIT; i++)
    {
        process_t *task = &processes[i];
        if (task->state == RUNNABLE && task->pid == pid &&
            task->parent == current->pid)
        {
            return task;
        }
    }
    return 0;
}

static int focus_child (
    uint64_t pid
)
{
    if (current != foreground)
    {
        return K_BUSY;
    }
    process_t *task =
        pid == current->pid ? current : live_child(pid);
    if (!task)
    {
        return K_NOENT;
    }
    const user_event_t reset = {.type = INPUT_RESET};
    if (routed_input)
    {
        if (!surface_session_owner(&current->surfaces))
        {
            return K_BUSY;
        }
        process_t *target = task == current ? 0 : task;
        if (target != forward_target)
        {
            queue_event(forward_target, &reset);
            forward_target = target;
            queue_event(forward_target, &reset);
        }
    }
    else if (task != input_owner)
    {
        queue_event(input_owner, &reset);
        input_owner = task;
        queue_event(task, &reset);
    }
    return 0;
}

static int route_input (
    void
)
{
    if (current != foreground ||
        !surface_session_owner(&current->surfaces))
    {
        return K_BUSY;
    }
    if (!routed_input)
    {
        focus_child(current->pid);
        routed_input = 1;
    }
    return 0;
}

static int forward_event (
    const user_event_t *event
)
{
    if (!routed_input || current != foreground ||
        !surface_session_owner(&current->surfaces))
    {
        return K_BUSY;
    }
    if (!forward_target ||
        forward_target->state != RUNNABLE)
    {
        return K_NOENT;
    }
    if (event->type == INPUT_KEY)
    {
        if (event->code > 0x17F || (event->code & 0x80) ||
            event->flags > (INPUT_PRESS | INPUT_REPEAT) ||
            event->flags == INPUT_REPEAT ||
            (event->modifiers & ~15U) || event->x ||
            event->y || event->wheel || event->buttons)
        {
            return K_INVALID;
        }
    }
    else if (event->type != INPUT_POINTER ||
             event->buttons > 7 || event->code ||
             event->modifiers || event->flags)
    {
        return K_INVALID;
    }
    queue_event(forward_target, event);
    return 0;
}

static int terminate_child (
    uint64_t pid
)
{
    process_t *task = live_child(pid);
    if (!task)
    {
        return K_NOENT;
    }
    task->result.status = 143;
    task->state = EXITING;
    return 0;
}

static int next_event (
    user_event_t *event
)
{
    if (current->reset_input)
    {
        current->reset_input = 0;
        *event = (user_event_t){.type = INPUT_RESET};
    }
    else if (current->event_head != current->event_tail)
    {
        *event = current->events[current->event_tail++ %
                                 PROCESS_EVENT_SIZE];
    }
    else
    {
        return K_AGAIN;
    }
    return 0;
}

static int collect_child (
    uint64_t pid, user_exit_t *result
)
{
    for (unsigned i = 0; i < PROCESS_LIMIT; i++)
    {
        process_t *task = &processes[i];
        if (task->state != UNUSED && task->pid == pid &&
            task->parent == current->pid)
        {
            if (task->state != EXITED)
            {
                return K_AGAIN;
            }
            *result = task->result;
            task->state = UNUSED;
            return 0;
        }
    }
    return K_NOENT;
}

static int64_t spawn (
    uintptr_t address
)
{
    char path[FS_MAX_PATH];
    int status =
        user_copy_path(&current->space, address, path);
    return status < 0 ? status : elf_spawn(path);
}

static int64_t read_event (
    uintptr_t address, size_t size
)
{
    user_event_t event;
    if (size != sizeof(event) ||
        !user_buffer(
            &current->space, address, size, VM_USER_WRITE
        ))
    {
        return K_RANGE;
    }
    int status = next_event(&event);
    if (!status)
    {
        memcpy((void *)address, &event, sizeof(event));
    }
    return status;
}

static int64_t wait_child (
    uint64_t pid, uintptr_t address, size_t size
)
{
    user_exit_t result;
    if (size != sizeof(result) ||
        !user_buffer(
            &current->space, address, size, VM_USER_WRITE
        ))
    {
        return K_RANGE;
    }
    int status = collect_child(pid, &result);
    if (!status)
    {
        memcpy((void *)address, &result, sizeof(result));
    }
    return status;
}

static int64_t spawn_arguments (
    const process_arguments_t *request
)
{
    if (request->reserved ||
        request->count > PROCESS_ARGUMENT_LIMIT)
    {
        return K_INVALID;
    }
    char strings[PROCESS_ARGUMENT_LIMIT + 1][FS_MAX_PATH];
    char *args[PROCESS_ARGUMENT_LIMIT + 1];
    int status = user_copy_path(&current->space,
                                request->path,
                                strings[0]);
    for (unsigned i = 0; !status && i < request->count; i++)
    {
        status = user_copy_path(&current->space,
                                request->arguments[i],
                                strings[i + 1]);
    }
    if (status < 0)
    {
        return status;
    }
    for (unsigned i = 0; i <= request->count; i++)
    {
        args[i] = strings[i];
    }
    return elf_spawn_args(args[0],
                          request->count + 1,
                          args);
}

static int64_t memory_call (
    interrupt_frame_t *frame
)
{
    user_memory_request_t request;
    int status = user_request(&current->space,
                              frame->rsi,
                              frame->rdx,
                              &request,
                              sizeof(request),
                              USER_MEMORY_VERSION,
                              0);
    if (status < 0)
    {
        return status;
    }
    if (frame->rdi == USER_MEMORY_FREE)
    {
        for (unsigned i = 0; i < USER_ALLOCATIONS; i++)
        {
            if (current->allocations[i].pages &&
                current->allocations[i].address ==
                    request.value)
            {
                size_t pages =
                    current->allocations[i].pages;
                while (pages)
                {
                    vm_user_unmap(&current->space,
                                  request.value +
                                      --pages * PAGE_SIZE);
                }
                current->allocations[i].pages = 0;
                return 0;
            }
        }
        return K_INVALID;
    }
    if (frame->rdi != USER_MEMORY_ALLOCATE ||
        !request.value || request.value > USER_MEMORY_LIMIT)
    {
        return K_INVALID;
    }
    size_t pages = (request.value - 1) / PAGE_SIZE + 1;
    if (pmm_available_pages() < pages + pages / 512 + 2048)
    {
        return K_NOMEM;
    }
    unsigned slot = USER_ALLOCATIONS;
    for (unsigned i = 0; i < USER_ALLOCATIONS; i++)
    {
        if (!current->allocations[i].pages)
        {
            slot = i;
            break;
        }
    }
    if (slot == USER_ALLOCATIONS)
    {
        return K_NOSPACE;
    }
    uintptr_t at = USER_HEAP_BASE;
    uintptr_t span = pages * PAGE_SIZE;
    const uintptr_t end =
        USER_HEAP_BASE + USER_MEMORY_LIMIT;
    while (at <= end - span)
    {
        uintptr_t next = at;
        for (unsigned i = 0; i < USER_ALLOCATIONS; i++)
        {
            uintptr_t first =
                current->allocations[i].address;
            size_t bytes =
                current->allocations[i].pages * PAGE_SIZE;
            if (bytes && first < at + span &&
                at < first + bytes && first + bytes > next)
            {
                next = first + bytes;
            }
        }
        if (next == at)
        {
            break;
        }
        at = next;
    }
    if (at > end - span)
    {
        return K_NOMEM;
    }
    size_t mapped = 0;
    while (mapped < pages &&
           vm_user_alloc_data(&current->space,
                              at + mapped * PAGE_SIZE))
    {
        mapped++;
    }
    if (mapped != pages)
    {
        while (mapped)
        {
            vm_user_unmap(&current->space,
                          at + --mapped * PAGE_SIZE);
        }
        return K_NOMEM;
    }
    current->allocations[slot].address = at;
    current->allocations[slot].pages = pages;
    return at;
}

static int64_t process_v1_call (
    interrupt_frame_t *frame
)
{
    union
    {
        user_request_header_t header;
        process_spawn_request_t spawn;
        process_arguments_t arguments;
        process_wait_request_t wait;
        process_event_request_t event;
        process_focus_request_t focus;
    } request;
    size_t expected;
    unsigned permissions = 0;
    switch (frame->rdi)
    {
    case PROCESS_SPAWN:
        expected = sizeof(request.spawn);
        break;
    case PROCESS_SPAWN_ARGS:
        expected = sizeof(request.arguments);
        break;
    case PROCESS_WAIT:
        expected = sizeof(request.wait);
        permissions = VM_USER_WRITE;
        break;
    case PROCESS_YIELD:
    case PROCESS_ROUTE_INPUT:
    case PROCESS_IDLE:
        expected = sizeof(request.header);
        break;
    case PROCESS_EVENT:
        expected = sizeof(request.event);
        permissions = VM_USER_WRITE;
        break;
    case PROCESS_FORWARD_EVENT:
        expected = sizeof(request.event);
        break;
    case PROCESS_FOCUS:
    case PROCESS_TERMINATE:
        expected = sizeof(request.focus);
        break;
    default:
        return K_INVALID;
    }
    int status = user_request(&current->space,
                              frame->rsi,
                              frame->rdx,
                              &request,
                              expected,
                              PROCESS_API_VERSION,
                              permissions);
    if (status < 0)
    {
        return status;
    }
    switch (frame->rdi)
    {
    case PROCESS_SPAWN:
        return spawn(request.spawn.path);
    case PROCESS_SPAWN_ARGS:
        return spawn_arguments(&request.arguments);
    case PROCESS_WAIT:
        status = collect_child(request.wait.pid,
                               &request.wait.result);
        if (!status)
        {
            memcpy((void *)frame->rsi,
                   &request.wait,
                   sizeof(request.wait));
        }
        return status;
    case PROCESS_IDLE:
        if (timer_preemptive() && !current->reset_input &&
            current->event_head == current->event_tail)
        {
            current->idle_until = clock_ms() + 10;
        }
        frame->rax = 0;
        process_preempt(frame);
        return 0;
    case PROCESS_YIELD:
        frame->rax = 0;
        process_preempt(frame);
        return 0;
    case PROCESS_EVENT:
        status = next_event(&request.event.event);
        if (!status)
        {
            memcpy((void *)frame->rsi,
                   &request.event,
                   sizeof(request.event));
        }
        else if (status == K_AGAIN && !timer_preemptive())
        {
            frame->rax = K_AGAIN;
            process_preempt(frame);
        }
        return status;
    case PROCESS_FOCUS:
        return focus_child(request.focus.pid);
    case PROCESS_ROUTE_INPUT:
        return route_input();
    case PROCESS_FORWARD_EVENT:
        return forward_event(&request.event.event);
    case PROCESS_TERMINATE:
        return terminate_child(request.focus.pid);
    default:
        return K_INVALID;
    }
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
            if (!timer_preemptive())
            {
                process_preempt(frame);
            }
            return 1;
        case USER_EXIT:
            current->state = EXITING;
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
        case USER_SPAWN:
            frame->rax = spawn(frame->rdi);
            return 1;
        case USER_WAIT:
            frame->rax = wait_child(frame->rdi,
                                    frame->rsi,
                                    frame->rdx);
            return 1;
        case USER_YIELD:
            frame->rax = 0;
            process_preempt(frame);
            return 1;
        case USER_FILE_V1:
            frame->rax = user_file_v1(&current->space,
                                      frame->rdi,
                                      frame->rsi,
                                      frame->rdx);
            return 1;
        case USER_MEMORY_V1:
            frame->rax = memory_call(frame);
            return 1;
        case USER_PROCESS_V1:
            frame->rax = process_v1_call(frame);
            return 1;
        case USER_GRAPHICS_V1:
        {
            const surface_caller_t caller = {
                .surfaces = &current->surfaces,
                .space = &current->space,
                .pid = current->pid,
                .parent = current->parent,
                .foreground = current == foreground};
            frame->rax = surface_v1_call(
                &caller, frame->rdi, frame->rsi, frame->rdx
            );
            return 1;
        }
        case USER_SURFACE:
            frame->rax = surface_call(&current->surfaces,
                                      &current->space,
                                      current == foreground,
                                      frame->rdi,
                                      frame->rsi,
                                      frame->rdx);
            return 1;
        case USER_FOCUS:
            frame->rax = focus_child(frame->rdi);
            return 1;
        case USER_EVENT:
            frame->rax = read_event(frame->rsi, frame->rdx);
            if (frame->rax == (uint64_t)K_AGAIN &&
                !timer_preemptive())
            {
                process_preempt(frame);
            }
            return 1;
        default:
            if (frame->rax >= USER_TERMINAL_ALTERNATE &&
                frame->rax <= USER_TERMINAL_KEY &&
                current != foreground)
            {
                frame->rax = K_BUSY;
                return 1;
            }
            frame->rax = user_io_call(&current->io,
                                      &current->space,
                                      frame->rax,
                                      frame->rdi,
                                      frame->rsi,
                                      frame->rdx);
            if (frame->rax == (uint64_t)K_AGAIN &&
                !timer_preemptive())
            {
                process_preempt(frame);
            }
            return 1;
        }
    }
    if (frame->vector >= 32 || frame->vector == 2 ||
        frame->vector == 8 || frame->vector == 18)
    {
        return 0;
    }
    current->state = EXITING;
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
