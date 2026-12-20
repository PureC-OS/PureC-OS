// Limine заходит в EL1 со стеком на SP_EL0 (EL1t). А исключения в EL1h
// берут SP_EL1, где мусор, — первый же brk/irq улетает в никуда. Поэтому
// сразу переключаемся на SP_EL1 и свой стек ядра.

    .section .bss
    .balign 16
boot_stack:
    .space 65536
boot_stack_top:

    .text
    .global _start
_start:
    msr spsel, #1
    adrp x0, boot_stack_top
    add x0, x0, :lo12:boot_stack_top
    mov sp, x0
    mov x29, xzr
    mov x30, xzr
    bl aarch64_entry
1:  wfi
    b 1b
