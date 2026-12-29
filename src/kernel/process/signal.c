#include <arch/arch.h>
#include <arch/x86_64/fpu/include/fpu.h>
#include "signal.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include "../../mm/vmm.h"
#include "../diagnostics/klog.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/signal.h>
#include <kernel/syscall/syscall.h>
#include "process.h"
#include "scheduler.h"
#include "../sync/waitqueue.h"

#define SIG_BIT(sig) (1ULL << ((sig) - 1))
#define SIG_PAUSE_RECHECK_MS 10
#define SIG_UNBLOCKABLE (SIG_BIT(SIGKILL) | SIG_BIT(SIGSTOP))
#define SIG_DEFAULT_IGNORED                                                    \
  (SIG_BIT(SIGCHLD) | SIG_BIT(SIGCONT) | SIG_BIT(SIGSTOP) | SIG_BIT(SIGTSTP) | \
   SIG_BIT(SIGTTIN) | SIG_BIT(SIGTTOU) | SIG_BIT(SIGWINCH))
#define USER_CODE_SELECTOR ARCH_USER_CS
#define USER_DATA_SELECTOR ARCH_USER_DS
#define USER_FLAGS_MASK 0x00000CD5ULL
#define USER_RED_ZONE 128ULL
#define USER_TOP_ADDRESS 0x0000800000000000ULL

struct process_signals {
  struct ksigaction actions[SIGNAL_COUNT + 1];
};

struct signal_frame {
  uint64_t return_address;
  uint64_t signo;
  uint64_t saved_mask;
  struct syscall_regs regs;
  uint8_t fpu[FPU_STATE_SIZE];
  struct ksiginfo info;
};

static struct wait_queue signal_waits = WAIT_QUEUE_INIT;
static uint64_t signal_posts;

static uint32_t fpu_mxcsr_mask(void) {
  static uint32_t cached;
  uint32_t mask = __atomic_load_n(&cached, __ATOMIC_RELAXED);
  if (mask)
    return mask;
  uint8_t image[FPU_STATE_SIZE] __attribute__((aligned(16)));
  fpu_thread_init(image);
  memcpy(&mask, image + 28, sizeof(mask));
  if (!mask)
    mask = 0xFFBFu;
  __atomic_store_n(&cached, mask, __ATOMIC_RELAXED);
  return mask;
}

static bool signal_valid(int32_t sig) { return sig >= 1 && sig <= SIGNAL_COUNT; }

static struct process_signals *signals_ensure(struct process *process) {
  if (process->signals)
    return process->signals;
  struct process_signals *created =
      (struct process_signals *)kzalloc(sizeof(struct process_signals));
  if (!created)
    return 0;
  memset(created, 0, sizeof(*created));
  process->signals = created;
  return created;
}

void signal_free(struct process *process) {
  if (process && process->signals) {
    kfree(process->signals);
    process->signals = 0;
  }
}

bool signal_clone(struct process *child, const struct process *parent) {
  child->sig_blocked = parent->sig_blocked;
  child->sig_pending = 0;
  if (!parent->signals)
    return true;
  struct process_signals *copy = signals_ensure(child);
  if (!copy)
    return false;
  memcpy(copy, parent->signals, sizeof(*copy));
  return true;
}

void signal_exec_reset(struct process *process) {
  if (!process->signals)
    return;
  for (int32_t sig = 1; sig <= SIGNAL_COUNT; sig++) {
    struct ksigaction *action = &process->signals->actions[sig];
    if (action->handler != SIGNAL_ACTION_IGNORE)
      memset(action, 0, sizeof(*action));
  }
}

static bool action_ignored(const struct process *process, int32_t sig) {
  if (process->signals) {
    uint64_t handler = process->signals->actions[sig].handler;
    if (handler == SIGNAL_ACTION_IGNORE)
      return true;
    if (handler != SIGNAL_ACTION_DEFAULT)
      return false;
  }
  return (SIG_DEFAULT_IGNORED & SIG_BIT(sig)) != 0;
}

static bool signal_discarded(const struct process *process, int32_t sig) {
  if (sig == SIGKILL ||
      (process->sig_blocked & ~SIG_UNBLOCKABLE & SIG_BIT(sig)))
    return false;
  return action_ignored(process, sig);
}

static void signal_post(struct process *process, int32_t sig) {
  __atomic_fetch_or(&process->sig_pending, SIG_BIT(sig), __ATOMIC_SEQ_CST);
  __atomic_fetch_add(&signal_posts, 1, __ATOMIC_SEQ_CST);
  wait_queue_wake_all(&signal_waits);
}

int32_t signal_send(uint32_t pid, int32_t sig) {
  if (sig < 0 || sig > SIGNAL_COUNT)
    return -KERR_INVAL;
  if (pid >= PROCESS_KTHREAD_PID_BASE)
    return -KERR_PERM;
  process_table_lock();
  struct process *target = process_lookup_by_pid(pid);
  if (!target || target->state == PROCESS_EXITED ||
      target->state == PROCESS_FREE) {
    process_table_unlock();
    return -KERR_SRCH;
  }
  struct process *caller = process_current();
  if (caller && caller->euid != 0 && caller->ruid != target->ruid &&
      caller->euid != target->ruid && caller->ruid != target->suid &&
      caller->euid != target->suid) {
    process_table_unlock();
    return -KERR_PERM;
  }
  if (sig && target->pid == 1) {
    uint64_t handler = target->signals ? target->signals->actions[sig].handler : SIGNAL_ACTION_DEFAULT;
    if (sig == SIGKILL || sig == SIGSTOP || handler == SIGNAL_ACTION_DEFAULT ||
        handler == SIGNAL_ACTION_IGNORE) {
      process_table_unlock();
      return -KERR_PERM;
    }
  }
  int32_t tid = target->thread_id;
  if (sig && !signal_discarded(target, sig))
    signal_post(target, sig);
  process_table_unlock();
  if (sig)
    scheduler_unblock(tid);
  return 0;
}

int32_t signal_send_kernel(uint32_t pid, int32_t sig) {
  if (sig <= 0 || sig > SIGNAL_COUNT)
    return -KERR_INVAL;
  process_table_lock();
  struct process *target = process_lookup_by_pid(pid);
  if (!target || target->state == PROCESS_EXITED ||
      target->state == PROCESS_FREE) {
    process_table_unlock();
    return -KERR_SRCH;
  }
  if ((SIG_BIT(sig) & SIG_DEFAULT_IGNORED) && signal_discarded(target, sig)) {
    process_table_unlock();
    return 0;
  }
  int32_t tid = target->thread_id;
  signal_post(target, sig);
  process_table_unlock();
  scheduler_unblock(tid);
  scheduler_wake_process_threads(target, -1);
  return 0;
}

void signal_send_locked(struct process *target, int32_t sig) {
  if (!target || !signal_valid(sig) || target->state == PROCESS_EXITED ||
      target->state == PROCESS_FREE)
    return;
  if (signal_discarded(target, sig))
    return;
  signal_post(target, sig);
  scheduler_unblock(target->thread_id);
}

bool signal_children_discarded(const struct process *parent) {
  if (!parent || !parent->signals)
    return false;
  const struct ksigaction *action = &parent->signals->actions[SIGCHLD];
  return action->handler == SIGNAL_ACTION_IGNORE ||
         (action->flags & SIGNAL_FLAG_NOCLDWAIT) != 0;
}

void signal_notify_child_exit(struct process *parent) {
  if (!signal_discarded(parent, SIGCHLD))
    signal_post(parent, SIGCHLD);
}

void signal_raise_current(int32_t sig) {
  struct process *process = process_current();
  if (!process || !signal_valid(sig))
    return;
  if (!signal_discarded(process, sig))
    signal_post(process, sig);
}

int32_t signal_take(uint64_t mask) {
  struct process *process = process_current();
  if (!process)
    return 0;
  mask &= ~SIG_UNBLOCKABLE;
  for (int32_t sig = 1; sig <= SIGNAL_COUNT; sig++) {
    if (!(mask & SIG_BIT(sig)))
      continue;
    uint64_t before = __atomic_fetch_and(&process->sig_pending, ~SIG_BIT(sig),
                                         __ATOMIC_SEQ_CST);
    if (before & SIG_BIT(sig))
      return sig;
  }
  return 0;
}

bool signal_ready(uint64_t mask) {
  struct process *process = process_current();
  return process && (__atomic_load_n(&process->sig_pending, __ATOMIC_SEQ_CST) &
                     mask & ~SIG_UNBLOCKABLE);
}

uint64_t signal_generation(void) {
  return __atomic_load_n(&signal_posts, __ATOMIC_SEQ_CST);
}

struct wait_queue *signal_wait_queue(void) { return &signal_waits; }

static uint64_t deliverable(const struct process *process) {
  uint64_t pending = __atomic_load_n(&process->sig_pending, __ATOMIC_SEQ_CST);
  return pending & (~process->sig_blocked | SIG_UNBLOCKABLE);
}

bool signal_pending_current(void) {
  struct process *process = process_current();
  if (!process)
    return false;
  if (__atomic_load_n(&process->exit_group, __ATOMIC_ACQUIRE))
    return true;
  uint64_t ready = deliverable(process);
  if (!ready)
    return false;
  for (int32_t sig = 1; sig <= SIGNAL_COUNT; sig++) {
    if ((ready & SIG_BIT(sig)) && !(action_ignored(process, sig) &&
                                    sig != SIGKILL))
      return true;
  }
  return false;
}

static bool frame_writable(uint64_t address, uint64_t size) {
  if (address >= USER_TOP_ADDRESS || size > USER_TOP_ADDRESS - address)
    return false;
  for (uint64_t page = address & ~4095ULL; page < address + size;
       page += 4096)
    if (!process_handle_stack_fault(page))
      (void)process_handle_lazy_fault(page, 6);
  return process_user_buffer((const void *)(uintptr_t)address, size, true);
}

static void deliver_handler(struct process *process, struct syscall_regs *regs,
                            int32_t sig, const struct ksigaction *action,
                            const struct ksiginfo *info) {
  uint64_t frame_size = (sizeof(struct signal_frame) + 15) & ~15ULL;
  uint64_t top = (regs->rsp - USER_RED_ZONE) & ~15ULL;
  struct thread *thread = scheduler_current_thread();
  if ((action->flags & SIGNAL_FLAG_ONSTACK) && thread && thread->altstack_size) {
    uint64_t low = thread->altstack_sp;
    uint64_t high = low + thread->altstack_size;
    if (!(regs->rsp > low && regs->rsp <= high))
      top = high & ~15ULL;
  }
  uint64_t sp = top - frame_size - 8;
  if (!frame_writable(sp, sizeof(struct signal_frame)) ||
      action->restorer >= USER_TOP_ADDRESS || !action->restorer) {
    process_exit_signal(SIGSEGV);
  }
  struct signal_frame *frame = (struct signal_frame *)(uintptr_t)sp;
  frame->return_address = action->restorer;
  frame->signo = (uint64_t)sig;
  frame->saved_mask = process->sig_blocked;
  frame->regs = *regs;
  uint8_t fpu_image[FPU_STATE_SIZE] __attribute__((aligned(16)));
  fpu_save(fpu_image);
  memcpy(frame->fpu, fpu_image, sizeof(fpu_image));
  frame->info = *info;
  process->sig_blocked |= action->mask;
  if (!(action->flags & SIGNAL_FLAG_NODEFER))
    process->sig_blocked |= SIG_BIT(sig);
  process->sig_blocked &= ~SIG_UNBLOCKABLE;
  if (action->flags & SIGNAL_FLAG_RESETHAND && process->signals)
    memset(&process->signals->actions[sig], 0, sizeof(struct ksigaction));
  regs->rip = action->handler;
  regs->rsp = sp;
  regs->rdi = (uint64_t)sig;
  regs->rsi = (uint64_t)(uintptr_t)&frame->info;
  regs->rdx = 0;
  regs->rax = 0;
}

void signal_deliver(struct syscall_regs *regs) {
  struct process *process = process_current();
  if (!process || !regs)
    return;
  for (;;) {
    uint64_t ready = deliverable(process);
    if (!ready)
      return;
    int32_t sig = 0;
    for (int32_t candidate = 1; candidate <= SIGNAL_COUNT; candidate++) {
      if (ready & SIG_BIT(candidate)) {
        sig = candidate;
        break;
      }
    }
    if (!sig)
      return;
    __atomic_fetch_and(&process->sig_pending, ~SIG_BIT(sig), __ATOMIC_SEQ_CST);
    if (sig == SIGKILL)
      process_exit_signal(SIGKILL);
    struct ksigaction action = {0};
    if (process->signals)
      action = process->signals->actions[sig];
    if (action.handler == SIGNAL_ACTION_IGNORE)
      continue;
    if (action.handler == SIGNAL_ACTION_DEFAULT) {
      if (SIG_DEFAULT_IGNORED & SIG_BIT(sig))
        continue;
      process_exit_signal(sig);
    }
    if (action.handler >= USER_TOP_ADDRESS)
      process_exit_signal(SIGSEGV);
    struct ksiginfo info = {.signo = sig};
    deliver_handler(process, regs, sig, &action, &info);
    return;
  }
}

void signal_fault(int32_t sig, struct syscall_regs *regs, int32_t code,
                  uint64_t address) {
  struct process *process = process_current();
  klogf(KLOG_WARN, "fault: pid=%d signal=%d rip=%llx rsp=%llx cr2=%llx",
        process ? (int)process->pid : -1, (int)sig,
        (unsigned long long)regs->rip, (unsigned long long)regs->rsp,
        (unsigned long long)address);
  if (process) {
    klogf(KLOG_WARN, "fault: rdi=%llx rsi=%llx rax=%llx rbp=%llx",
          (unsigned long long)regs->rdi, (unsigned long long)regs->rsi,
          (unsigned long long)regs->rax, (unsigned long long)regs->rbp);
    uint64_t words[64];
    uint64_t rsp_aligned = regs->rsp & ~7ULL;
    if (rsp_aligned < USER_TOP_ADDRESS - sizeof(words) &&
        process_user_buffer((const void *)(uintptr_t)rsp_aligned,
                            sizeof(words), false)) {
      memcpy(words, (const void *)(uintptr_t)rsp_aligned, sizeof(words));
      int shown = 0;
      for (int i = 0; i < 64 && shown < 10; i++) {
        if (words[i] >= 0x400000ULL && words[i] < process->heap_base) {
          klogf(KLOG_WARN, "fault: stack+%d = %llx", i * 8,
                (unsigned long long)words[i]);
          shown++;
        }
      }
    }
  }
  if (!process || !signal_valid(sig))
    process_exit_signal(sig > 0 ? sig : SIGSEGV);
  bool handled = process->signals &&
                 process->signals->actions[sig].handler > SIGNAL_ACTION_IGNORE &&
                 !(process->sig_blocked & SIG_BIT(sig));
  if (!handled)
    process_exit_signal(sig);
  struct ksigaction action = process->signals->actions[sig];
  if (action.handler >= USER_TOP_ADDRESS)
    process_exit_signal(SIGSEGV);
  struct ksiginfo info = {.signo = sig, .code = code, .address = address};
  deliver_handler(process, regs, sig, &action, &info);
}

int64_t signal_return(struct syscall_regs *regs) {
  struct process *process = process_current();
  if (!process)
    return -KERR_INVAL;
  uint64_t base = regs->rsp - 8;
  if (base >= USER_TOP_ADDRESS ||
      !process_user_buffer((const void *)(uintptr_t)base,
                           sizeof(struct signal_frame), false))
    process_exit_signal(SIGSEGV);
  struct signal_frame frame = *(const struct signal_frame *)(uintptr_t)base;
  if (frame.regs.rip >= USER_TOP_ADDRESS || frame.regs.rsp >= USER_TOP_ADDRESS)
    process_exit_signal(SIGSEGV);
  process->sig_blocked = frame.saved_mask & ~SIG_UNBLOCKABLE;
  uint8_t fpu_image[FPU_STATE_SIZE] __attribute__((aligned(16)));
  memcpy(fpu_image, frame.fpu, sizeof(fpu_image));
  uint32_t mxcsr;
  memcpy(&mxcsr, fpu_image + 24, sizeof(mxcsr));
  mxcsr &= fpu_mxcsr_mask();
  memcpy(fpu_image + 24, &mxcsr, sizeof(mxcsr));
  fpu_restore(fpu_image);
  *regs = frame.regs;
  regs->cs = USER_CODE_SELECTOR;
  regs->ss = USER_DATA_SELECTOR;
  regs->rflags = (frame.regs.rflags & USER_FLAGS_MASK) | 0x202ULL;
  return (int64_t)frame.regs.rax;
}

int32_t signal_action_set(int32_t sig, const struct ksigaction *action,
                          struct ksigaction *previous) {
  struct process *process = process_current();
  if (!process || !signal_valid(sig))
    return -KERR_INVAL;
  if (action && (sig == SIGKILL || sig == SIGSTOP))
    return -KERR_INVAL;
  struct process_signals *table = signals_ensure(process);
  if (!table)
    return -KERR_NOMEM;
  if (previous)
    *previous = table->actions[sig];
  if (action) {
    table->actions[sig] = *action;
    if (action->handler == SIGNAL_ACTION_IGNORE)
      __atomic_fetch_and(&process->sig_pending, ~SIG_BIT(sig),
                         __ATOMIC_SEQ_CST);
  }
  return 0;
}

int32_t signal_mask_change(int32_t how, const uint64_t *set,
                           uint64_t *previous) {
  struct process *process = process_current();
  if (!process)
    return -KERR_INVAL;
  if (previous)
    *previous = process->sig_blocked;
  if (!set)
    return 0;
  uint64_t value = *set & ~SIG_UNBLOCKABLE;
  switch (how) {
  case SIGNAL_BLOCK:
    process->sig_blocked |= value;
    break;
  case SIGNAL_UNBLOCK:
    process->sig_blocked &= ~value;
    break;
  case SIGNAL_SETMASK:
    process->sig_blocked = value;
    break;
  default:
    return -KERR_INVAL;
  }
  return 0;
}

int32_t signal_pending_get(uint64_t *out) {
  struct process *process = process_current();
  if (!process || !out)
    return -KERR_INVAL;
  *out = process->sig_pending & process->sig_blocked;
  return 0;
}

int32_t signal_pause(void) {
  for (;;) {
    struct wait_entry entry;
    wait_entry_init(&entry);
    if (signal_pending_current())
      return -KERR_INTR;
    (void)wait_entry_block(&entry, wait_deadline(SIG_PAUSE_RECHECK_MS));
  }
}

int32_t signal_altstack(const struct kernel_stack *stack, struct kernel_stack *old,
                        uint64_t rsp) {
  struct thread *thread = scheduler_current_thread();
  if (!thread)
    return -KERR_INVAL;
  bool on_stack = thread->altstack_size && rsp > thread->altstack_sp &&
                  rsp <= thread->altstack_sp + thread->altstack_size;
  if (old) {
    old->sp = thread->altstack_sp;
    old->size = thread->altstack_size;
    old->reserved = 0;
    old->flags = (thread->altstack_size ? 0 : KSS_DISABLE) |
                 (on_stack ? KSS_ONSTACK : 0);
  }
  if (!stack)
    return 0;
  if (on_stack)
    return -KERR_PERM;
  if (stack->flags & ~KSS_DISABLE)
    return -KERR_INVAL;
  if (stack->flags & KSS_DISABLE) {
    thread->altstack_sp = 0;
    thread->altstack_size = 0;
    return 0;
  }
  if (stack->size < KMINSIGSTKSZ)
    return -KERR_NOMEM;
  if (stack->sp >= USER_TOP_ADDRESS || stack->size > USER_TOP_ADDRESS - stack->sp)
    return -KERR_FAULT;
  thread->altstack_sp = stack->sp;
  thread->altstack_size = stack->size;
  return 0;
}
