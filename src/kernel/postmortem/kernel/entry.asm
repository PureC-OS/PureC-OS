bits 64

section .text.entry
global kebugcheck_init
extern kebugcheck_main

kebugcheck_init:
    cli
    mov rax, cr4
    mov rcx, rax
    and rcx, ~0x80
    mov cr4, rcx
    mov cr3, rsi
    mov cr4, rax
    mov rsp, rdx
    mov rax, .identity
    jmp rax
.identity:
    lgdt [rel gdt_ptr]
    push 0x08
    lea rax, [rel .reload]
    push rax
    retfq
.reload:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    lidt [rel idt_null]
    xor ebp, ebp
    call kebugcheck_main
.dead:
    cli
    hlt
    jmp .dead

section .rodata
align 16
gdt:
    dq 0
    dq 0x00AF9A000000FFFF
    dq 0x00CF92000000FFFF
gdt_end:
gdt_ptr:
    dw gdt_end - gdt - 1
    dq gdt
idt_null:
    dw 0
    dq 0
