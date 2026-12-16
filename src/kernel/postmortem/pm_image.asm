bits 64

section .rodata
align 16
global pm_mini_image_start
global pm_mini_image_end
pm_mini_image_start:
    incbin "bugcheck.bin"
pm_mini_image_end:

section .text.pm_trampoline progbits alloc exec nowrite align=4096
global pm_trampoline
pm_trampoline:
    cli
    mov rax, cr4
    mov r8, rax
    and r8, ~0x80
    mov cr4, r8
    mov cr3, rsi
    mov cr4, rax
    mov rsp, rdx
    jmp rcx
align 4096, db 0xCC
