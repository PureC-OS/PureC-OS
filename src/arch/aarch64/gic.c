#include "include/aarch64.h"

/* GICv3: дистрибьютор (GICD) общий, редистрибьютор (GICR) у каждого ядра свой,
 * а интерфейс CPU — системные регистры ICC_*. Пока только CPU0 и только PPI. */

#define GICD_CTLR 0x0000
#define GICD_TYPER 0x0004
#define GICD_CTLR_RWP (1u << 31)
#define GICD_CTLR_ARE (1u << 4)
#define GICD_CTLR_G1A (1u << 1)
#define GICD_CTLR_G1 (1u << 0)

#define GICR_TYPER 0x0008
#define GICR_TYPER_VLPIS (1ull << 1)
#define GICR_TYPER_LAST (1ull << 4)
#define GICR_WAKER 0x0014
#define GICR_WAKER_PROCESSOR_SLEEP (1u << 1)
#define GICR_WAKER_CHILDREN_ASLEEP (1u << 2)
#define GICR_SGI_BASE 0x10000
#define GICR_IGROUPR0 0x0080
#define GICR_ISENABLER0 0x0100
#define GICR_IPRIORITYR 0x0400

#define ICC_SRE_EL1 S3_0_C12_C12_5
#define ICC_PMR_EL1 S3_0_C4_C6_0
#define ICC_BPR1_EL1 S3_0_C12_C12_3
#define ICC_IGRPEN1_EL1 S3_0_C12_C12_7
#define ICC_IAR1_EL1 S3_0_C12_C12_0
#define ICC_EOIR1_EL1 S3_0_C12_C12_1

#define READ_ICC(reg) SYSREG_READ(reg)
#define WRITE_ICC(reg, v) SYSREG_WRITE(reg, v)

static uintptr_t gicd;
static uintptr_t gicr;

static bool spin_until_clear(uintptr_t reg, uint32_t mask)
{
    for (uint32_t i = 0; i < 10000000u; i++) {
        if (!(mmio_read32(reg) & mask))
            return true;
    }
    return false;
}

/* В регионе редистрибьюторы идут подряд: 128 КиБ (RD + SGI), или 256 КиБ,
 * если есть VLPI. Весь регион (на 10 CPU это 15 МиБ) не мапим — смотрим
 * кадры по одному, пока GICR_TYPER[63:32] не совпадёт с аффинити из MPIDR. */
static uintptr_t find_redistributor(uint64_t region_phys, uint64_t length, uint64_t *frame_phys)
{
    uint64_t mpidr = SYSREG_READ(mpidr_el1);
    uint32_t aff = (uint32_t)((mpidr & 0xffffff) | ((mpidr >> 8) & 0xff000000u));
    for (uint64_t off = 0; off + 0x20000 <= length;) {
        uintptr_t frame = mmu_map_device(region_phys + off, 0x20000);
        if (!frame)
            return 0;
        uint64_t typer = (uint64_t)mmio_read32(frame + GICR_TYPER) |
                         ((uint64_t)mmio_read32(frame + GICR_TYPER + 4) << 32);
        if ((uint32_t)(typer >> 32) == aff) {
            *frame_phys = region_phys + off;
            return frame;
        }
        if (typer & GICR_TYPER_LAST)
            break;
        off += (typer & GICR_TYPER_VLPIS) ? 0x40000 : 0x20000;
    }
    return 0;
}

bool gic_init(uint64_t gicd_phys, uint64_t gicr_phys, uint64_t gicr_length)
{
    if (!gicr_length)
        gicr_length = 0x20000; /* GICR из GICC: один кадр на CPU */
    gicd = mmu_map_device(gicd_phys, 0x10000);
    if (!gicd) {
        kputs("gic: cannot map GICD\n");
        return false;
    }
    uint64_t frame_phys = 0;
    gicr = find_redistributor(gicr_phys, gicr_length, &frame_phys);
    if (!gicr) {
        kprintf("gic: no redistributor for MPIDR %016lx in %016lx+%lx\n", SYSREG_READ(mpidr_el1), gicr_phys,
                gicr_length);
        return false;
    }

    mmio_write32(gicd + GICD_CTLR, 0);
    spin_until_clear(gicd + GICD_CTLR, GICD_CTLR_RWP);
    mmio_write32(gicd + GICD_CTLR, GICD_CTLR_ARE | GICD_CTLR_G1A | GICD_CTLR_G1);
    spin_until_clear(gicd + GICD_CTLR, GICD_CTLR_RWP);

    uint32_t waker = mmio_read32(gicr + GICR_WAKER);
    mmio_write32(gicr + GICR_WAKER, waker & ~GICR_WAKER_PROCESSOR_SLEEP);
    if (!spin_until_clear(gicr + GICR_WAKER, GICR_WAKER_CHILDREN_ASLEEP)) {
        kputs("gic: redistributor did not wake up\n");
        return false;
    }

    /* Все SGI/PPI — группа 1 (non-secure), пока все выключены. */
    mmio_write32(gicr + GICR_SGI_BASE + GICR_IGROUPR0, 0xffffffffu);

    WRITE_ICC(ICC_SRE_EL1, READ_ICC(ICC_SRE_EL1) | 1);
    isb();
    WRITE_ICC(ICC_PMR_EL1, 0xff);
    WRITE_ICC(ICC_BPR1_EL1, 0);
    WRITE_ICC(ICC_IGRPEN1_EL1, 1);
    isb();

    kprintf("gic: GICv3 GICD=%016lx GICR region %016lx+%lx, this CPU's frame %016lx, GICD_TYPER=%08x\n",
            gicd_phys, gicr_phys, gicr_length, frame_phys, mmio_read32(gicd + GICD_TYPER));
    return true;
}

void gic_enable_ppi(uint32_t intid)
{
    if (intid >= 32)
        return;
    mmio_write8(gicr + GICR_SGI_BASE + GICR_IPRIORITYR + intid, 0x80);
    mmio_write32(gicr + GICR_SGI_BASE + GICR_ISENABLER0, 1u << intid);
    dsb_sy();
}

uint32_t gic_ack(void)
{
    uint32_t intid = (uint32_t)READ_ICC(ICC_IAR1_EL1) & 0xffffffu;
    __asm__ volatile("dsb sy" ::: "memory");
    return intid;
}

void gic_eoi(uint32_t intid)
{
    WRITE_ICC(ICC_EOIR1_EL1, intid);
    isb();
}
