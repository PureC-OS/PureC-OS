#include "../include/gdt.h"
#include "../../../../kernel/smp/cpu.h"
#include "../../../../kernel/smp/percpu.h"
#include <stdint.h>

/* A legacy 8-byte segment descriptor used by the GDT. */
struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  limit_high_flags;
    uint8_t  base_high;
} __attribute__((packed));

/* Operand format consumed by the LGDT instruction. */
struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

/*
 * Long-mode Task State Segment.
 *
 * Hardware uses rsp0 when switching from user mode to kernel mode and the
 * IST fields when an interrupt is configured to use a dedicated stack.
 */
struct tss_entry {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

/* The 16-byte GDT descriptor that points to a 64-bit TSS. */
struct tss_descriptor {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_mid;
    uint8_t access;
    uint8_t limit_high_flags;
    uint8_t base_high;
    uint32_t base_upper;
    uint32_t reserved;
} __attribute__((packed));

/* Five normal segment descriptors followed by the two-slot TSS descriptor. */
struct gdt_table {
    struct gdt_entry entries[5];
    struct tss_descriptor tss;
} __attribute__((packed));

#define EMERGENCY_STACK_SIZE 16384 /* Size of each exception-specific stack. */

/* Per-CPU descriptor table, TSS, GDTR, and emergency interrupt stacks. */
struct cpu_gdt {
    struct gdt_table gdt;
    struct tss_entry tss;
    struct gdt_ptr gp;
    uint8_t double_fault_stack[EMERGENCY_STACK_SIZE] __attribute__((aligned(16)));
    uint8_t nmi_stack[EMERGENCY_STACK_SIZE] __attribute__((aligned(16)));
    uint8_t machine_check_stack[EMERGENCY_STACK_SIZE] __attribute__((aligned(16)));
};
/* Keep each CPU's data cache-line aligned to reduce false sharing. */
static struct cpu_gdt cpu_tables[CPU_MAX_COUNT] __attribute__((aligned(64)));

extern void gdt_flush(uint64_t);
extern void arch_syscall_entry(void);

bool gdt_init_cpu(uint32_t cpu_id, uint64_t stack_top) {
    /*
     * Build and load the descriptor tables for one CPU.
     * This function must be called once for each CPU on the CPU being
     * initialized, because LGDT and LTR affect only the current processor.
     */

    /* Reject CPU identifiers that cannot index the per-CPU table. */
    if(cpu_id >= CPU_MAX_COUNT) return false;
    struct cpu_gdt *cpu = &cpu_tables[cpu_id];
    struct gdt_table *gdt = &cpu->gdt;
    struct tss_entry *tss = &cpu->tss;

    /*
     * Install the flat kernel and user code/data segments. The null
     * descriptor is required by the x86 architecture and is never used.
     */
    gdt->entries[0] = (struct gdt_entry){0,0,0,0,0,0};
    gdt->entries[1] = (struct gdt_entry){0,0,0,0x9A,0xA0,0};
    gdt->entries[2] = (struct gdt_entry){0,0,0,0x92,0x00,0};
    gdt->entries[3] = (struct gdt_entry){0,0,0,0xF2,0x00,0};
    gdt->entries[4] = (struct gdt_entry){0,0,0,0xFA,0xA0,0};

    /* Clear the TSS before assigning its kernel and interrupt stacks. */
    *tss = (struct tss_entry){0};
    tss->rsp0=stack_top;

    /*
     * Give double-fault, NMI, and machine-check handlers private stacks.
     * The stack grows downward, so each pointer starts at the end of its
     * corresponding buffer.
     */
    tss->ist1=(uint64_t)(uintptr_t)&cpu->double_fault_stack[EMERGENCY_STACK_SIZE];
    tss->ist2=(uint64_t)(uintptr_t)&cpu->nmi_stack[EMERGENCY_STACK_SIZE];
    tss->ist3=(uint64_t)(uintptr_t)&cpu->machine_check_stack[EMERGENCY_STACK_SIZE];

    /* No I/O permission bitmap is present after the TSS itself. */
    tss->iomap_base=sizeof(*tss);

    /* Encode the TSS address and limit into the 16-byte GDT descriptor. */
    uint64_t tss_base=(uint64_t)(uintptr_t)tss;
    uint32_t tss_limit=sizeof(*tss)-1;
    gdt->tss.limit_low=(uint16_t)tss_limit;
    gdt->tss.base_low=(uint16_t)tss_base;
    gdt->tss.base_mid=(uint8_t)(tss_base>>16);
    gdt->tss.access=0x89;
    gdt->tss.limit_high_flags=(uint8_t)((tss_limit>>16)&0x0F);
    gdt->tss.base_high=(uint8_t)(tss_base>>24);
    gdt->tss.base_upper=(uint32_t)(tss_base>>32);
    gdt->tss.reserved=0;
    /* Prepare and load the descriptor-table register. */
    cpu->gp.limit = sizeof(*gdt) - 1;
    cpu->gp.base  = (uint64_t)gdt;
    gdt_flush((uint64_t)&cpu->gp);

    /* Select the TSS descriptor at GDT offset 0x28. */
    __asm__ volatile("mov $0x28, %%ax; ltr %%ax" ::: "rax", "memory");

    /* Set up the CPU-local storage used by the rest of the architecture. */
    if(!percpu_install(cpu_id)) return false;
    ARCH_PERCPU_STORE64(PERCPU_OFF_KSTACK_TOP, stack_top);

    /* Enable syscall support and configure the 64-bit syscall entry point. */
    arch_wrmsr(ARCH_MSR_EFER, arch_rdmsr(ARCH_MSR_EFER) | 1ULL);
    arch_wrmsr(ARCH_MSR_STAR, ((uint64_t)ARCH_KERNEL_DS << 48) | ((uint64_t)ARCH_KERNEL_CS << 32));
    arch_wrmsr(ARCH_MSR_LSTAR, (uint64_t)(uintptr_t)arch_syscall_entry);

    /* Clear selected RFLAGS bits when entering the kernel through SYSCALL. */
    arch_wrmsr(ARCH_MSR_SFMASK, 0x47700ULL);
    return true;
}

/* Initialize the bootstrap processor's descriptor tables. */
void gdt_init(void) {
    (void)gdt_init_cpu(0, 0);
}

/*
 * Identify the current CPU by matching the address returned by SGDT against
 * the statically allocated per-CPU GDTs.
 */
uint32_t gdt_current_cpu_id(void){
    struct gdt_ptr gp;
    __asm__ volatile("sgdt %0" : "=m"(gp));
    for(uint32_t id = 0; id < CPU_MAX_COUNT; id++){
        if(gp.base == (uint64_t)(uintptr_t)&cpu_tables[id].gdt)
            return id;
    }
    return UINT32_MAX;
}

/* Update both the TSS privilege-transition stack and its per-CPU mirror. */
void gdt_set_kernel_stack(uint64_t stack_top){
    uint32_t id = gdt_current_cpu_id();
    if(id < CPU_MAX_COUNT) cpu_tables[id].tss.rsp0=stack_top;
    ARCH_PERCPU_STORE64(PERCPU_OFF_KSTACK_TOP, stack_top);
}
