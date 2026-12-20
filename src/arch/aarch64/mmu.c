#include "include/aarch64.h"

/* Ранний MMU: живём на таблицах, которые построил Limine (TTBR1, гранула 4K,
 * 4 уровня), и только докидываем свои страницы под MMIO в окно
 * MMIO_WINDOW. Таблицы под новые уровни берём из маленького пула в .bss —
 * PMM на aarch64 ещё нет, это временно, пока не поднимем нормальный vmm. */

#define PAGE_SIZE 4096ull
#define DESC_VALID (1ull << 0)
#define DESC_TABLE (1ull << 1) /* на L0-L2: таблица, на L3: страница */
#define DESC_AF (1ull << 10)
#define DESC_PXN (1ull << 53)
#define DESC_UXN (1ull << 54)
#define DESC_ADDR_MASK 0x0000fffffffff000ull
#define ATTR_INDX(i) ((uint64_t)(i) << 2)
#define DESC_SH_INNER (3ull << 8)

#define MMIO_WINDOW_BASE 0xfffffe0000000000ull
#define MMIO_WINDOW_SIZE 0x0000000008000000ull

#define EARLY_TABLES 8

static uint64_t early_tables[EARLY_TABLES][512] __attribute__((aligned(4096)));
static unsigned early_tables_used;
static uintptr_t mmio_next = MMIO_WINDOW_BASE;
static unsigned device_attr_index;
static unsigned normal_attr_index;
static uint64_t mmu_tcr, mmu_mair;
static bool mmu_ready;

uint64_t kernel_virt_to_phys(const void *virt)
{
    return (uint64_t)(uintptr_t)virt - boot_info.kernel_virt_base + boot_info.kernel_phys_base;
}

static uint64_t *table_virt(uint64_t desc)
{
    return (uint64_t *)(uintptr_t)((desc & DESC_ADDR_MASK) + boot_info.hhdm_offset);
}

static uint64_t *alloc_table(void)
{
    if (early_tables_used >= EARLY_TABLES)
        return NULL;
    uint64_t *t = early_tables[early_tables_used++];
    for (int i = 0; i < 512; i++)
        t[i] = 0;
    return t;
}

bool mmu_init(void)
{
    uint64_t tcr = SYSREG_READ(tcr_el1);
    uint64_t tg1 = (tcr >> 30) & 3;
    uint64_t t1sz = (tcr >> 16) & 63;
    if (tg1 != 2 || t1sz != 16) {
        kprintf("mmu: unsupported TCR_EL1=%016lx (TG1=%lu T1SZ=%lu), need 4K/48-bit\n", tcr, tg1, t1sz);
        return false;
    }

    /* Любой нулевой байт MAIR — это Device-nGnRnE, его и берём под MMIO.
     * 0xff — обычная память Write-Back, под неё таблицы ACPI и прочее, где
     * бывают невыровненные поля (на Device-памяти это сразу исключение). */
    uint64_t mair = SYSREG_READ(mair_el1);
    bool have_device = false, have_normal = false;
    for (unsigned i = 0; i < 8; i++) {
        uint8_t attr = (uint8_t)(mair >> (i * 8));
        if (!have_device && (attr == 0x00 || attr == 0x04)) {
            device_attr_index = i;
            have_device = true;
        }
        if (!have_normal && attr == 0xff) {
            normal_attr_index = i;
            have_normal = true;
        }
    }
    mmu_tcr = tcr;
    mmu_mair = mair;
    mmu_ready = have_device && have_normal;
    return mmu_ready;
}

void mmu_report(void)
{
    kprintf("mmu: TCR_EL1=%016lx MAIR_EL1=%016lx device attr %u, normal attr %u, early tables %u/%u\n",
            mmu_tcr, mmu_mair, device_attr_index, normal_attr_index, early_tables_used, EARLY_TABLES);
}

static bool map_page(uintptr_t va, uint64_t pa, uint64_t attrs)
{
    uint64_t *table = (uint64_t *)(uintptr_t)((SYSREG_READ(ttbr1_el1) & DESC_ADDR_MASK) + boot_info.hhdm_offset);
    for (int level = 0; level < 3; level++) {
        unsigned idx = (unsigned)((va >> (39 - level * 9)) & 511);
        uint64_t desc = table[idx];
        if (!(desc & DESC_VALID)) {
            uint64_t *next = alloc_table();
            if (!next) {
                kprintf("mmu: out of early page tables\n");
                return false;
            }
            table[idx] = kernel_virt_to_phys(next) | DESC_TABLE | DESC_VALID;
            dsb_ish();
            table = next;
            continue;
        }
        if (!(desc & DESC_TABLE)) {
            kprintf("mmu: block mapping in the way at level %d for %p\n", level, (void *)va);
            return false;
        }
        table = table_virt(desc);
    }
    unsigned idx = (unsigned)((va >> 12) & 511);
    if (table[idx] & DESC_VALID) {
        kprintf("mmu: %p is already mapped, not touching it\n", (void *)va);
        return false;
    }
    table[idx] = (pa & DESC_ADDR_MASK) | attrs | DESC_AF | DESC_TABLE | DESC_VALID;
    __asm__ volatile("dsb ishst\n tlbi vaae1is, %0\n dsb ish\n isb" ::"r"(va >> 12) : "memory");
    return true;
}

static uintptr_t map_range(uint64_t phys, size_t size, uint64_t attrs)
{
    if (!mmu_ready || size == 0)
        return 0;
    uint64_t start = phys & ~(PAGE_SIZE - 1);
    uint64_t end = (phys + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (mmio_next + (end - start) > MMIO_WINDOW_BASE + MMIO_WINDOW_SIZE) {
        kprintf("mmu: MMIO window full\n");
        return 0;
    }
    uintptr_t va = mmio_next;
    for (uint64_t pa = start; pa < end; pa += PAGE_SIZE) {
        if (!map_page(va + (pa - start), pa, attrs))
            return 0;
    }
    mmio_next += end - start;
    return va + (phys - start);
}

uintptr_t mmu_map_device(uint64_t phys, size_t size)
{
    return map_range(phys, size, ATTR_INDX(device_attr_index) | DESC_PXN | DESC_UXN);
}

uintptr_t mmu_map_memory(uint64_t phys, size_t size)
{
    return map_range(phys, size, ATTR_INDX(normal_attr_index) | DESC_SH_INNER | DESC_PXN | DESC_UXN);
}
