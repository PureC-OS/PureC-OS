#include "sysrq.h"
#include "bugcheck.h"
#include "../../fs/vfs/fs_types.h"
#include "../process/process.h"

#ifndef BUGCHECK_SYSRQ
#define BUGCHECK_SYSRQ 1
#endif

static void sysrq_null_deref(void)
{
  volatile uint64_t *p = (volatile uint64_t *)(uintptr_t)0x10;
  *p = 0xDEADBEEF;
}

static __attribute__((noreturn)) void sysrq_double_fault(void)
{
  __asm__ volatile("mov $0x1000, %%rsp\n\tpush %%rax" ::: "memory");
  __builtin_unreachable();
}

int32_t sysrq_trigger(const char *data, uint32_t length)
{
  if (!BUGCHECK_SYSRQ)
    return FS_ERROR_UNSUPPORTED;
  if (process_current_uid() != 0)
    return FS_ERROR_DENIED;
  for (uint32_t i = 0; i < length; i++)
  {
    switch (data[i])
    {
    case 'c':
      BUGCHECK_EX(BUGCHECK_KERNEL_MANUALLY_INITIATED, process_current_pid(), 'c', 0, 0,
                  "manually initiated via /proc/sysrq-trigger");
    case 'n':
      sysrq_null_deref();
      break;
    case 'd':
      sysrq_double_fault();
    default:
      break;
    }
  }
  return (int32_t)length;
}
