#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SYSREG_READ(name) ({ uint64_t _v; __asm__ volatile("mrs %0, " #name : "=r"(_v)); _v; })
#define SYSREG_WRITE(name, v) __asm__ volatile("msr " #name ", %0" :: "r"((uint64_t)(v)) : "memory")

static inline void isb(void) { __asm__ volatile("isb" ::: "memory"); }
static inline void dsb_sy(void) { __asm__ volatile("dsb sy" ::: "memory"); }
static inline void dsb_ish(void) { __asm__ volatile("dsb ish" ::: "memory"); }
static inline void wfi(void) { __asm__ volatile("wfi"); }
static inline void irq_enable(void) { __asm__ volatile("msr daifclr, #2" ::: "memory"); }
static inline void irq_disable(void) { __asm__ volatile("msr daifset, #2" ::: "memory"); }

static inline void mmio_write32(uintptr_t addr, uint32_t v)
{
    *(volatile uint32_t *)addr = v;
}

static inline uint32_t mmio_read32(uintptr_t addr)
{
    return *(volatile uint32_t *)addr;
}

static inline void mmio_write64(uintptr_t addr, uint64_t v)
{
    *(volatile uint64_t *)addr = v;
}

static inline void mmio_write8(uintptr_t addr, uint8_t v)
{
    *(volatile uint8_t *)addr = v;
}

__attribute__((noreturn)) static inline void halt_forever(void)
{
    irq_disable();
    for (;;)
        wfi();
}

/* Что Limine рассказал о машине — заполняет boot.c */
struct aarch64_boot_info {
    uint64_t hhdm_offset;
    uint64_t kernel_phys_base;
    uint64_t kernel_virt_base;
    void *dtb;
};

extern struct aarch64_boot_info boot_info;

/* console.c */
void console_init(uintptr_t uart_virt);
void kputc(char c);
void kputs(const char *s);
void kprintf(const char *fmt, ...);

/* fbcon.c */
void fbcon_init(void *address, uint64_t width, uint64_t height, uint64_t pitch, uint16_t bpp);
void fbcon_putc(char c);

/* mmu.c */
bool mmu_init(void);
uintptr_t mmu_map_device(uint64_t phys, size_t size);
uintptr_t mmu_map_memory(uint64_t phys, size_t size);
void mmu_report(void);
uint64_t kernel_virt_to_phys(const void *virt);

/* exceptions.c */
void exceptions_init(void);

/* acpi.c: что нашли в таблицах ACPI (0 — не нашли) */
struct aarch64_platform {
    uint64_t uart_phys;
    uint8_t uart_type;        /* SPCR interface type: 0x03 PL011, 0x0e SBSA generic */
    uint64_t gicd_phys;
    uint8_t gic_version;
    uint64_t gicr_phys;       /* регион редистрибьюторов (MADT GICR) */
    uint64_t gicr_length;
    uint32_t cpu_count;       /* включённые GICC в MADT */
    uint32_t timer_virt_gsiv; /* GTDT, виртуальный таймер EL1 */
    uint16_t arm_boot_flags;  /* FADT: bit0 PSCI, bit1 PSCI через HVC */
    bool from_acpi;
};

extern struct aarch64_platform platform;
bool acpi_init(uint64_t rsdp_phys);
/* MPIDR i-го включённого CPU из MADT (без своих массивов — идём по таблице) */
bool acpi_cpu_mpidr(uint32_t index, uint64_t *mpidr);
void acpi_report(void);

/* gic.c */
bool gic_init(uint64_t gicd_phys, uint64_t gicr_phys, uint64_t gicr_length);
void gic_enable_ppi(uint32_t intid);
uint32_t gic_ack(void);
void gic_eoi(uint32_t intid);

/* timer.c */
void timer_init(uint32_t hz, uint32_t intid);
void timer_irq(void);
uint64_t timer_ticks(void);
uint64_t timer_frequency(void);

#define TIMER_VIRT_PPI 27u /* по умолчанию, если GTDT не сказал другого */
uint32_t timer_intid(void);
