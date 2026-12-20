// Таблица векторов EL1: 16 входов по 0x80, выравнивание 2 КиБ.
// Каждый вход сохраняет x0-x30, ELR, SPSR в кадр на стеке и зовёт
// aarch64_exception(frame, kind). kind = номер входа (0..15).

    .section .text.vectors, "ax"
    .balign 2048
    .global exception_vectors
exception_vectors:

.macro VENTRY kind
    .balign 0x80
    sub sp, sp, #(34 * 8)
    stp x0, x1, [sp, #(0 * 8)]
    mov x1, #\kind
    b exception_common
.endm

    VENTRY 0   // текущий EL, SP_EL0: sync
    VENTRY 1   //                    irq
    VENTRY 2   //                    fiq
    VENTRY 3   //                    serror
    VENTRY 4   // текущий EL, SP_ELx: sync
    VENTRY 5   //                    irq
    VENTRY 6   //                    fiq
    VENTRY 7   //                    serror
    VENTRY 8   // нижний EL, aarch64: sync
    VENTRY 9   //                    irq
    VENTRY 10  //                    fiq
    VENTRY 11  //                    serror
    VENTRY 12  // нижний EL, aarch32: sync
    VENTRY 13  //                    irq
    VENTRY 14  //                    fiq
    VENTRY 15  //                    serror

    .text
exception_common:
    // x0/x1 уже лежат в кадре (x1 там старый, а в регистре сейчас kind)
    stp x2, x3, [sp, #(2 * 8)]
    stp x4, x5, [sp, #(4 * 8)]
    stp x6, x7, [sp, #(6 * 8)]
    stp x8, x9, [sp, #(8 * 8)]
    stp x10, x11, [sp, #(10 * 8)]
    stp x12, x13, [sp, #(12 * 8)]
    stp x14, x15, [sp, #(14 * 8)]
    stp x16, x17, [sp, #(16 * 8)]
    stp x18, x19, [sp, #(18 * 8)]
    stp x20, x21, [sp, #(20 * 8)]
    stp x22, x23, [sp, #(22 * 8)]
    stp x24, x25, [sp, #(24 * 8)]
    stp x26, x27, [sp, #(26 * 8)]
    stp x28, x29, [sp, #(28 * 8)]
    mrs x2, elr_el1
    mrs x3, spsr_el1
    stp x30, x2, [sp, #(30 * 8)]
    str x3, [sp, #(32 * 8)]

    mov x0, sp
    bl aarch64_exception

    ldr x3, [sp, #(32 * 8)]
    ldp x30, x2, [sp, #(30 * 8)]
    msr elr_el1, x2
    msr spsr_el1, x3
    ldp x28, x29, [sp, #(28 * 8)]
    ldp x26, x27, [sp, #(26 * 8)]
    ldp x24, x25, [sp, #(24 * 8)]
    ldp x22, x23, [sp, #(22 * 8)]
    ldp x20, x21, [sp, #(20 * 8)]
    ldp x18, x19, [sp, #(18 * 8)]
    ldp x16, x17, [sp, #(16 * 8)]
    ldp x14, x15, [sp, #(14 * 8)]
    ldp x12, x13, [sp, #(12 * 8)]
    ldp x10, x11, [sp, #(10 * 8)]
    ldp x8, x9, [sp, #(8 * 8)]
    ldp x6, x7, [sp, #(6 * 8)]
    ldp x4, x5, [sp, #(4 * 8)]
    ldp x2, x3, [sp, #(2 * 8)]
    ldp x0, x1, [sp, #(0 * 8)]
    add sp, sp, #(34 * 8)
    eret
