#include "include/aarch64.h"

/* Generic timer, виртуальный (CNTV_*): доступен из EL1 всегда, PPI 27. */

static uint64_t freq;
static uint64_t reload;
static volatile uint64_t ticks;

void timer_init(uint32_t hz)
{
    freq = SYSREG_READ(cntfrq_el0);
    reload = freq / hz;
    SYSREG_WRITE(cntv_tval_el0, reload);
    SYSREG_WRITE(cntv_ctl_el0, 1); /* ENABLE=1, IMASK=0 */
    isb();
    gic_enable_ppi(TIMER_VIRT_PPI);
    kprintf("timer: CNTFRQ_EL0=%lu Hz, tick %u Hz\n", freq, hz);
}

void timer_irq(void)
{
    SYSREG_WRITE(cntv_tval_el0, reload);
    isb();
    ticks++;
}

uint64_t timer_ticks(void)
{
    return ticks;
}

uint64_t timer_frequency(void)
{
    return freq;
}
