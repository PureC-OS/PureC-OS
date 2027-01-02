#pragma once
#include "pm_abi.h"

#define PM_SUBSYSTEMS(X) \
  X(KERNEL, 0x01)        \
  X(ARCH, 0x02)          \
  X(BOOT, 0x03)          \
  X(MM, 0x04)            \
  X(SCHED, 0x05)         \
  X(SYNC, 0x06)          \
  X(SMP, 0x07)           \
  X(PROC, 0x08)          \
  X(VFS, 0x09)           \
  X(MODULE, 0x0A)        \
  X(DRIVER, 0x0B)

enum pm_subsystem
{
#define PM_SS_ENUM(name, value) PM_SS_##name = value,
  PM_SUBSYSTEMS(PM_SS_ENUM)
#undef PM_SS_ENUM
};

#define PM_BUGCHECKS(X)                                \
  X(KERNEL, MANUALLY_INITIATED, 0x0001)                \
  X(KERNEL, NESTED_BUGCHECK, 0x0002)                   \
  X(ARCH, UNHANDLED_TRAP, 0x0001)                      \
  X(ARCH, NO_SSE, 0x0002)                              \
  X(BOOT, MEMMAP_MISSING, 0x0001)                      \
  X(BOOT, HHDM_MISSING, 0x0002)                        \
  X(BOOT, KERNEL_ADDRESS_MISSING, 0x0003)              \
  X(BOOT, FRAMEBUFFER_INIT_FAILED, 0x0004)             \
  X(BOOT, KERNEL_MAIN_RETURNED, 0x0005)                \
  X(MM, NO_USABLE_RAM, 0x0001)                         \
  X(MM, PMM_INIT_FAILED, 0x0002)                       \
  X(MM, HEAP_INIT_FAILED, 0x0003)                      \
  X(MM, MEMORY_CORRUPTED, 0x0004)                      \
  X(SCHED, NULL_NEXT_THREAD, 0x0001)                   \
  X(SCHED, BAD_SWITCH_STACK, 0x0002)                   \
  X(SCHED, BAD_SWITCH_RETURN, 0x0003)                  \
  X(SCHED, UNBALANCED_PREEMPT, 0x0004)                 \
  X(SCHED, IDLE_EXITED, 0x0005)                        \
  X(SCHED, DEAD_THREAD_RESUMED, 0x0006)                \
  X(SCHED, NO_PERCPU_AREA, 0x0007)                     \
  X(SYNC, MUTEX_BAD_OWNER, 0x0001)                     \
  X(SYNC, SPINLOCK_RECURSION, 0x0002)                  \
  X(SYNC, SPINLOCK_TIMEOUT, 0x0003)                    \
  X(SMP, TLB_IPI_SEND_FAILED, 0x0001)                  \
  X(SMP, TLB_ACK_TIMEOUT, 0x0002)                      \
  X(PROC, INIT_EXITED, 0x0001)                         \
  X(PROC, INIT_START_FAILED, 0x0002)                   \
  X(VFS, INITRAMFS_MOUNT_FAILED, 0x0001)

enum pm_bugcheck_code
{
#define PM_BC_ENUM(ss, name, reason) BUGCHECK_##ss##_##name = PM_CODE(PM_SS_##ss, reason),
  PM_BUGCHECKS(PM_BC_ENUM)
#undef PM_BC_ENUM
};

const char *bugcheck_code_name(uint32_t code);
const char *bugcheck_subsystem_name(uint32_t code);
