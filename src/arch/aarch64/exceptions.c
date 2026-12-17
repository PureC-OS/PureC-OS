#include "include/aarch64.h"

struct exception_frame {
    uint64_t x[31];
    uint64_t elr;
    uint64_t spsr;
    uint64_t pad;
};

_Static_assert(sizeof(struct exception_frame) == 34 * 8, "frame layout must match vectors.S");

extern char exception_vectors[];

static const char *const kind_names[16] = {
    "EL1t sync", "EL1t irq", "EL1t fiq", "EL1t serror",
    "EL1h sync", "EL1h irq", "EL1h fiq", "EL1h serror",
    "EL0/64 sync", "EL0/64 irq", "EL0/64 fiq", "EL0/64 serror",
    "EL0/32 sync", "EL0/32 irq", "EL0/32 fiq", "EL0/32 serror",
};

#define ESR_EC(esr) (((esr) >> 26) & 0x3f)
#define EC_BRK64 0x3c

void exceptions_init(void)
{
    SYSREG_WRITE(vbar_el1, (uint64_t)(uintptr_t)exception_vectors);
    isb();
}

static void handle_irq(void)
{
    uint32_t intid = gic_ack();
    if (intid >= 1020)
        return; /* спурион, никого не будим */
    if (intid == TIMER_VIRT_PPI)
        timer_irq();
    else
        kprintf("irq: unexpected INTID %u\n", intid);
    gic_eoi(intid);
}

void aarch64_exception(struct exception_frame *frame, uint64_t kind)
{
    if (kind == 1 || kind == 5) {
        handle_irq();
        return;
    }

    uint64_t esr = SYSREG_READ(esr_el1);
    uint64_t far = SYSREG_READ(far_el1);

    /* brk — проверочный: пишем и шагаем дальше, чтобы видеть, что eret живой. */
    if ((kind == 4 || kind == 0) && ESR_EC(esr) == EC_BRK64) {
        kprintf("exception: brk #%lu at %016lx, returning\n", esr & 0xffff, frame->elr);
        frame->elr += 4;
        return;
    }

    kprintf("\n*** aarch64 exception: %s\n", kind < 16 ? kind_names[kind] : "?");
    kprintf("ESR_EL1=%016lx (EC=0x%lx) FAR_EL1=%016lx\n", esr, ESR_EC(esr), far);
    kprintf("ELR_EL1=%016lx SPSR_EL1=%016lx\n", frame->elr, frame->spsr);
    for (int i = 0; i < 31; i += 2) {
        if (i + 1 < 31)
            kprintf("x%02d=%016lx x%02d=%016lx\n", i, frame->x[i], i + 1, frame->x[i + 1]);
        else
            kprintf("x%02d=%016lx\n", i, frame->x[i]);
    }
    kputs("System halted.\n");
    halt_forever();
}
