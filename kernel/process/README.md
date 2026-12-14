# Kernos 0.9.1 process foundation

Kernos dispatches one userspace task at a time on the boot CPU. A task owns its ELF address space, supervisor stack, saved interrupt frame, x87 and SSE state, working directory, file handles and event queue. The existing ELF validation and load path serves both the foreground shell and the asynchronous spawn call. A CLI `run` waits for its task while the scheduler dispatches other runnable tasks and polls devices between dispatches.

The local APIC timer preempts Ring 3 on each tick. Timer setup uses the firmware's APIC mode, observes an interrupt before enabling concurrent launches and falls back to PIT/PIC. Kernel filesystem operations stay serialised. The scheduler returns to the bootstrap stack and page tables before closing handles or freeing pages. Child exits leave a small result record for the parent. Parent teardown clears collected results and schedules the remaining children for cleanup.

The kernel supports 16 simultaneous task records. Foreground programs retain the console interface and can delegate graphical input to a direct child. TTY input remains with the foreground task. A keyboard or pointer queue overflow emits `INPUT_RESET`. Clients clear held keys and buttons on reset. Boot-protocol USB mice and PS/2 auxiliary mice provide relative motion and buttons. The USB report path also accepts a wheel byte when present.

## Additive syscall interface

Calls use `int $0x80`, with the number in RAX and arguments in RDI, RSI and RDX. Existing calls 1–14 retain their numbers and layouts.

| Number | Operation | Arguments and result |
| --- | --- | --- |
| 15 | Spawn | RDI points to a NUL-terminated path. Returns a positive child PID or a negative Kernos status. The child receives its path as argv[0] and inherits the working directory. |
| 16 | Wait | RDI is a direct-child PID, RSI is a writable `user_exit_t`, RDX is its size. Returns 0 and consumes the exit result, or `K_AGAIN` while the child runs. |
| 17 | Yield | Takes no arguments. Returns 0 after the task is scheduled again. |
| 18 | Read input event | RSI points to a writable `user_event_t`, RDX is its size. Returns 0 for an event or `K_AGAIN` for an empty queue. |
| 19 | Focus input | RDI is the foreground PID or one of its direct children. The foreground task can transfer its raw input ownership. |

Key codes encode Set 1 positions with bit 8 set for extended keys. `INPUT_PRESS` marks key-down and `INPUT_REPEAT` marks repeated key-down. Pointer coordinates are signed relative deltas with positive Y down, and buttons are a bitmask in left, right, middle order. The raw event queue is separate from the legacy console buffer.

## Graphical terminal sessions

The next session interface will give each graphical terminal an independent read/write stream pair and a resize event. The terminal owns its character grid, scrollback and presentation. Its shell and foreground child share one session and inherit its working directory and executable search path. The existing kernel console still serves the standalone CLI during this milestone.
