bits 64
section .rodata
global captured_syna_descriptor
global captured_syna_descriptor_end
captured_syna_descriptor:
    incbin "doc/archftrhardware/syna3132-report-descriptor.bin"
captured_syna_descriptor_end:
section .note.GNU-stack noalloc noexec nowrite progbits
