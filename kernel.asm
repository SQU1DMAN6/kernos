bits 32

CODE_SEG equ gdt_code - gdt_start
DATA_SEG equ gdt_data - gdt_start

section .multiboot
align 8

header_start:
    ; Multiboot2 header
    dd 0xE85250D6                ; Magic
    dd 0                         ; Architecture: i386
    dd header_end - header_start ; Header length
    dd 0x100000000 - (0xE85250D6 + 0 + (header_end - header_start))

    ; Framebuffer request tag
    dw 5    ; type = framebuffer request
    dw 0    ; required
    dd 20   ; size
    dd 0    ; let GRUB select the geometry
    dd 0
    dd 0

    align 8 ; Pad to the next 8-byte boundary

    ; End tag
    dw 0
    dw 0
    dd 8

header_end:

section .text
global _start
global keyboard_handler
global read_port
global write_port
global load_idt

extern kmain
extern keyboard_handler_main
extern timer_handler_main

gdt_start:
    dq 0

gdt_code:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 10011010b
    db 11001111b
    db 0x00

gdt_data:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 10010010b
    db 11001111b
    db 0x00

gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

read_port:
    mov edx, [esp + 4]
    in al, dx
    ret

write_port:
    mov edx, [esp + 4]
    mov al, [esp + 4 + 4]
    out dx, al
    ret

load_idt:
    mov edx, [esp + 4]
    lidt [edx]
    ret

global timer_handler
global spurious_irq7
global spurious_irq15

%macro handle_irq 1
    pushad
    mov ebx, esp
    and esp, -16
    cld
    call %1
    mov esp, ebx

    mov al, 0x20
    out 0x20, al

    popad
    iretd
%endmacro

timer_handler:
    handle_irq timer_handler_main
keyboard_handler:
    handle_irq keyboard_handler_main
spurious_irq7:
    iretd
spurious_irq15:
    push eax
    mov al, 0x20
    out 0x20, al
    pop eax
    iretd

_start:
    cli

    ; Preserve the Multiboot2 handover registers IMMEDIATELY.
    ; EAX = Multiboot2 magic
    ; EBX = Multiboot2 information structure pointer
    ;
    ; Do this before touching AX or making any function calls.
    mov esi, eax
    mov edi, ebx

    ; Load our GDT and reload segment registers.
    lgdt [gdt_descriptor]
    jmp CODE_SEG:.reload_segments

.reload_segments:
    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    cld

    ; Establish the kernel stack.
    mov esp, stack_space
    and esp, 0xFFFFFFF0

    ; Preserve 16-byte alignment before kmain().
    sub esp, 8

    ; Restore original Multiboot2 arguments.
    ; Push second argument first, then first argument.
    push edi
    push esi

    call kmain

halt:
    cli
    hlt
    jmp halt

section .bss
    align 16
    resb 8192 ; Reserve 8192 bytes of memory with no value

stack_space:

section .note.GNU-stack noalloc noexec nowrite progbits
