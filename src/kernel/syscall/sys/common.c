#include <kernel/process/process.h>
#include <kernel/syscall/syscall.h>
#include <kernel/process/scheduler.h>
#include <kernel/sync/sleeplock.h>
#include "common.h"

static struct sleeplock filesystem_syscall_busy = SLEEPLOCK_INIT;

bool privileged(uint32_t capability)
{
  return process_current_uid() == 0 || process_has_capability(capability);
}

bool wifi_allowed(void)
{
  return privileged(PROCESS_CAP_NET_ADMIN);
}

bool readable(const void *buffer, uint64_t size)
{
  return process_user_buffer(buffer, size, false);
}

bool writable(void *buffer, uint64_t size)
{
  return process_user_buffer(buffer, size, true);
}

bool readable_string(const char *text)
{
  return process_user_string(text, 4096);
}
void filesystem_syscall_lock(void)
{
  sleeplock_lock(&filesystem_syscall_busy);
}

void filesystem_syscall_unlock(void)
{
  sleeplock_unlock(&filesystem_syscall_busy);
}

bool filesystem_syscall_acquire(void)
{
  if (install_job.state == 1 &&
      scheduler_current_tid() != __atomic_load_n(&install_worker_tid, __ATOMIC_ACQUIRE))
    return false;
  filesystem_syscall_lock();
  return true;
}
