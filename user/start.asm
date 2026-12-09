bits 64
global _start
extern main

section .text
_start:
    mov rdi, [rsp]
    lea rsi, [rsp + 8]
    call main
    mov edi, eax
    mov eax, 3
    int 0x80
    ud2

section .note.GNU-stack noalloc noexec nowrite progbits
