; QEMU fixture. Replace the firmware buffer with odd-pitch,
; unaligned RAM above 4 GiB and report explicit RGB masks.
bits 32
section .text
global test_graphics_framebuffer
extern _start

test_graphics_framebuffer:
    lea ecx, [ebx + 8]
.next:
    cmp dword [ecx], 0
    je _start
    cmp dword [ecx], 8
    je .framebuffer
    mov edx, [ecx + 4]
    add edx, 7
    and edx, -8
    add ecx, edx
    jmp .next

.framebuffer:
    mov dword [ecx + 8], 0x001FEE03
    mov dword [ecx + 12], 1
    mov edx, [ecx + 20]            ; Frame width
%if DEPTH = 15
    lea edx, [edx * 2 + 37]
    mov byte [ecx + 28], 15
    mov dword [ecx + 32], 0x0505050A ; R10:5 G5:5
    mov word [ecx + 36], 0x0500      ; B0:5
%elif DEPTH = 32
    lea edx, [edx * 4 + 37]
    mov byte [ecx + 28], 32
    mov dword [ecx + 32], 0x08080800 ; R0:8 G8:8
    mov word [ecx + 36], 0x0810      ; B16:8
%else
    %error "Unsupported test depth"
%endif
    mov dword [ecx + 16], edx
    jmp _start

section .note.GNU-stack noalloc noexec nowrite progbits
