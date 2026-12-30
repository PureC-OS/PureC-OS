#include <kernel/process/process.h>
#include <uapi/kernel/syscall_nr.h>
#include <kernel/syscall/syscall.h>
#include <kernel/syscall/syscall_table.h>
#include <drivers/serial/serial.h>

/* Print a 64-bit value in a fixed-width hexadecimal format for diagnostics. */
static void print_hex(uint64_t v)
{
  /* The lookup table avoids relying on formatted I/O in the kernel. */
  const char *h = "0123456789ABCDEF";
  char buf[17];
  buf[16] = 0;

  /* Fill the buffer from right to left, one hexadecimal digit at a time. */
  for (int i = 15; i >= 0; i--)
  {
    buf[i] = h[v & 0xF];
    v >>= 4;
  }

  /* Write the prefix and the complete, null-terminated value. */
  serial_write_string("0x");
  serial_write_string(buf);
}

/* Fallback register storage used when no process is currently active. */
static struct syscall_regs kernel_regs;

/*
 * Return the register frame associated with the current syscall.
 * Process-local storage is preferred; kernel storage provides a safe fallback
 * for callers running outside a process context.
 */
struct syscall_regs *syscall_current_regs(void)
{
  struct process *p = process_current();
  if (p && p->syscall_regs)
    return p->syscall_regs;
  return &kernel_regs;
}

/*
 * Validate a syscall number and dispatch it with the x86-64 syscall ABI
 * argument order: rdi, rsi, rdx, r10, r8, and r9.
 */
long x64_sys_call(const struct syscall_regs *regs, uint64_t nr)
{
  /* Reject numbers outside the table and empty table entries. */
  if (nr >= SYS_NR || !sys_call_table[nr])
  {
    serial_write_string("[SYSCALL] unknown n=");
    print_hex(nr);
    serial_write_string("\n");
    return -1;
  }
  return sys_call_table[nr](regs->rdi, regs->rsi, regs->rdx, regs->r10,
                            regs->r8, regs->r9);
}

/*
 * Enter the syscall dispatcher while making the current register frame
 * available to code that needs to inspect or update syscall state.
 */
int64_t do_syscall_64(struct syscall_regs *regs)
{
  struct process *p = process_current();
  struct syscall_regs *saved = 0;

  /* Save any previous frame so nested or repeated entry can restore it. */
  if (p)
  {
    saved = p->syscall_regs;
    p->syscall_regs = regs;
  }

  /* Dispatch using the syscall number stored in the saved RAX register. */
  int64_t ret = x64_sys_call(regs, regs->rax);

  /* Restore the process's previous frame after dispatch completes. */
  p = process_current();
  if (p)
    p->syscall_regs = saved;
  return ret;
}
