; ARE YOU READY?
; WELCOME TO THE JUNGLE, PUNK

bits 32

%define CODE64 0x08
%define DATA64 0x10
%define USER_DATA 0x2b
%define USER_CODE 0x33

section .multiboot alloc align=8
header_start:
    dd 0xE85250D6

    ; i386 Multiboot2 handover
    dd 0

    dd header_end - header_start
    dd -(0xE85250D6 + (header_end - header_start))

    ; Framebuffer request
    dw 5, 0
    dd 20, 0, 0, 0
    align 8, db 0

    dw 0, 0
    dd 8
header_end:

section .text
global _start
extern kmain

_start:
    cli
    cld
    mov esi, eax
    mov edi, ebx

    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb .halt
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 29 ; Long mode thingy
    jz .halt

    ; GRUB provides flat protected-mode segments and a zeroed BSS. Beautiful.
    lgdt [gdt_pointer32]
    mov dword [boot_pml4], boot_pdpt + 3

    xor ecx, ecx
    mov eax, boot_pd + 3
.pdpt:
    mov [boot_pdpt + ecx * 8], eax
    add eax, 4096
    inc ecx
    cmp ecx, 4
    jb .pdpt

    xor ecx, ecx
    mov eax, 0x83 ; Ahem what?
.identity:
    mov [boot_pd + ecx * 8], eax
    add eax, 0x200000
    inc ecx
    cmp ecx, 2048
    jb .identity

    ; Keep page zero unmapped in the first identity directory.
    mov dword [boot_pd], boot_pt + 3
    mov ecx, 1
    mov eax, 0x1003
.first_table:
    mov [boot_pt + ecx * 8], eax
    add eax, 4096
    inc ecx
    cmp ecx, 512
    jb .first_table

    mov eax, cr4
    ; Four-level paging and supervisor-only FS/GS base access.
    and eax, ~((1 << 12) | (1 << 16))

    ; PAE so you can get bigger address space meaning more physical memory
    or eax, 1 << 5

    mov cr4, eax
    mov eax, boot_pml4
    mov cr3, eax
    mov ecx, 0xC0000080 ; IA32_EFER
    rdmsr
    or eax, 1 << 8 ; LME
    wrmsr
    mov eax, cr0
    or eax, (1 << 31) | (1 << 16) ; PG and WP
    mov cr0, eax
    jmp CODE64:long_entry

.halt:
    hlt
    jmp .halt

bits 64

long_entry:
    mov ax, DATA64
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    lea rsp, [rel stack_top]
    xor ebp, ebp
    xchg edi, esi ; SysV arguments: magic and info
    call kmain
    cli
.halt:
    hlt
    jmp .halt

; SysV kernel arguments: user RIP and RSP. The caller
; has disabled interrupts before changing stacks.
global arch_enter_user
arch_enter_user:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [rel user_return_stack], rsp

    push qword USER_DATA
    push rsi
    push qword 0x202
    push qword USER_CODE
    push rdi
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor ebp, ebp
    xor esi, esi
    xor edi, edi
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq

; Called on the process stack with interrupts disabled.
; Continue the original kernel call with its own stack.
global arch_leave_user
arch_leave_user:
    mov rsp, [rel user_return_stack]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

extern interrupt_dispatch

%macro interrupt_stub 1
interrupt_%1:
%if %1 != 8 && %1 != 10 && %1 != 11 && %1 != 12 && %1 != 13 && %1 != 14 && %1 != 17 && %1 != 21 && %1 != 29 && %1 != 30
    push qword 0
%endif
    push qword %1
    jmp interrupt_common
%endmacro

%assign vector 0
%rep 256
    interrupt_stub vector
%assign vector vector + 1
%endrep

interrupt_common:
    cld
    push rax
    push rbx
    push rcx
    push rdx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp
    mov rbx, rsp
    and rsp, -16
    call interrupt_dispatch
    mov rsp, rbx
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq

; Position-independent snippets copied to a private text
; page by the protection self-test.
global user_probe_start, user_probe_end, user_probe_entries
user_probe_start:
.ok:
    mov eax, 4
    int 0x80
    test rax, rax
    jz .failed
    mov edi, 23
    mov eax, 3
    int 0x80
.failed:
    ud2
.supervisor:
    mov eax, 0x100000
    mov al, [rax]
    ud2
.readonly:
    mov rax, (1 << 39) + 0x201000
    mov byte [rax], 0
    ud2
.noexecute:
    mov rax, (1 << 39) + 0x201000
    jmp rax
.guard:
    mov rax, (2 << 39) - 0x11000
    mov byte [rax], 0
    ud2
user_probe_end:

section .rodata
align 8
user_probe_entries:
    dq user_probe_start.ok - user_probe_start
    dq user_probe_start.supervisor - user_probe_start
    dq user_probe_start.readonly - user_probe_start
    dq user_probe_start.noexecute - user_probe_start
    dq user_probe_start.guard - user_probe_start

global interrupt_stubs
align 8
interrupt_stubs:
%assign vector 0
%rep 256
    dq interrupt_%+vector
%assign vector vector + 1
%endrep

gdt_pointer32:
    dw gdt_end - gdt - 1
    dd gdt

section .data
global gdt
align 16
gdt:
    dq 0
    dq 0x00209B0000000000 ; Ring 0, 64-bit code, accessed
    dq 0x0000930000000000 ; Ring 0, writable data, accessed
    dq 0, 0               ; 64-bit TSS descriptor
    dq 0x0000F30000000000 ; Ring 3, writable data, accessed
    dq 0x0020FB0000000000 ; Ring 3, 64-bit code, accessed
gdt_end:

section .bss align=4096
global boot_pml4
global boot_pd
global stack_top
boot_pml4: resq 512
boot_pdpt: resq 512
boot_pd:   resq 2048
boot_pt:   resq 512
alignb 16
stack_bottom: resb 32768
stack_top:
user_return_stack: resq 1

section .note.GNU-stack noalloc noexec nowrite progbits
