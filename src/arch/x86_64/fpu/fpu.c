#include <arch/arch.h>
#include "include/fpu.h"
#include "../../../kernel/diagnostics/klog.h"
#include "../../../kernel/postmortem/bugcheck.h"
#include "../../../lib/string.h"

#define FPU_CR0_EM (1ULL << 2)
#define FPU_CR0_TS (1ULL << 3)
#define FPU_CR0_NE (1ULL << 5)
#define FPU_CR4_OSFXSR (1ULL << 9)
#define FPU_CR4_OSXMMEXCPT (1ULL << 10)

static uint8_t fpu_template[FPU_STATE_SIZE] __attribute__((aligned(16)));
static bool fpu_ready = false;
static uint64_t read_cr0(void) {
    uint64_t value;
    __asm__ volatile("mov %%cr0, %0" : "=r"(value));
    return value;
}

static void write_cr0(uint64_t value) {
    __asm__ volatile("mov %0, %%cr0" ::"r"(value) : "memory");
}

static uint64_t read_cr4(void) {
    uint64_t value;
    __asm__ volatile("mov %%cr4, %0" : "=r"(value));
    return value;
}

static void write_cr4(uint64_t value) {
    __asm__ volatile("mov %0, %%cr4" ::"r"(value) : "memory");
}

bool fpu_init_cpu(void) {
    /*
     * Initialize the FPU for the current CPU.
     * This function should be called once per CPU.
     * @return true if the FPU is initialized successfully, false otherwise.
     */

    uint32_t eax, ebx, ecx, edx;
    arch_cpuid(1, 0, &eax, &ebx, &ecx, &edx);
    if (!(edx & (1U << 24)) || !(edx & (1U << 25))) return false;
    write_cr0((read_cr0() & ~(FPU_CR0_EM | FPU_CR0_TS)) | FPU_CR0_NE);
    write_cr4(read_cr4() | FPU_CR4_OSFXSR | FPU_CR4_OSXMMEXCPT);
    __asm__ volatile("fninit");
    const uint32_t mxcsr = 0x1F80;
    __asm__ volatile("ldmxcsr %0" :: "m"(mxcsr));
    return true;
}

void fpu_init(void) {
    /*
     * Initialize the FPU 
     * This function initializes the FPU for the current CPU.
     * It should be called once per CPU.
     */
    if (fpu_ready) return;
    if (!fpu_init_cpu()) BUGCHECK(BUGCHECK_ARCH_NO_SSE, "CPU lacks FXSR/SSE, cannot run SSE userspace");
    __asm__ volatile("fxsave %0" : "=m"(fpu_template) :: "memory");
    fpu_ready = true;
    klog(KLOG_OK, "fpu: FXSR/SSE enabled, per-thread eager switching");
}

bool fpu_available(void) {
    return fpu_ready;
}

void fpu_thread_init(void *area) {
    if (!area) return;
    if (!fpu_ready) {
        memset(area, 0, FPU_STATE_SIZE);
        return;
    }
    memcpy(area, fpu_template, FPU_STATE_SIZE);
}

void fpu_save(void *area) {
    /*
     * Save the FPU state to the provided area.
     * This function should be called when switching between threads.
     * @param area The area to save the FPU state to.
    */
    if (!area || !fpu_ready) return;
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t(*)[FPU_STATE_SIZE])area) :: "memory");
}

void fpu_restore(const void *area) {
    if (!area || !fpu_ready) return;
    __asm__ volatile("fxrstor %0" ::"m"(*(const uint8_t(*)[FPU_STATE_SIZE])area) : "memory");
}
