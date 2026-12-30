#pragma once
#include <stdbool.h>
#include <stdint.h>

struct syscall_regs {
  uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx,
      rax;
  uint64_t vector, err;
  uint64_t rip, cs, rflags, rsp, ss;
};

void syscall_init(void);
bool syscall_root_retry(void);
int64_t syscall_handler(struct syscall_regs *regs);
int64_t do_syscall_64(struct syscall_regs *regs);
long x64_sys_call(const struct syscall_regs *regs, uint64_t nr);
struct syscall_regs *syscall_current_regs(void);
int64_t syscall_kernel_invoke(uint64_t n, uint64_t a1, uint64_t a2,
                              uint64_t a3, uint64_t a4, uint64_t a5);
int syscall_entry_c(struct syscall_regs *regs);
void install_report_ui_crash(int32_t status);
void filesystem_syscall_lock(void);
bool filesystem_syscall_acquire(void);
bool install_job_running(void);
void filesystem_syscall_unlock(void);
