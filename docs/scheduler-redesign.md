# Scheduler and process model redesign

This document records the requirements and the staged plan for replacing the
old scheduler (`src/kernel/process/scheduler.c`, now replaced by `src/kernel/sched/`) and the
process model (`src/kernel/process/process.c`). The work is done in stages; the system must
boot and keep running the existing scenarios (terminal, Vim, TinyCC,
Make, the self-hosted kernel build) after every stage.

## Why

Three kernel panics in a row (`unbalanced preempt enable` twice and
`mutex: invalid owner`) came from one class of defect: per-CPU state was read
with interrupts enabled, so a thread could migrate to another CPU between
finding "its" CPU and using the result. Per-CPU data reached through `%gs`
removes that class by construction.

## Requirements

- Linux-like observable model: load average (1/5/15 min), uptime, task counts
  (running, sleeping, stopped, zombie, threads) and per-task CPU and memory
  usage, in the form shown by `top`, `htop` and `btop`.
- POSIX process model: `fork`, `execve`, `wait*`, process groups, sessions,
  controlling terminal, job control (`SIGTSTP`, `SIGCONT`, `SIGTTIN`,
  `SIGTTOU`, `SIGCHLD`), background processes, sub-processes, `nice` and
  `setpriority`.
- A task is the unit of scheduling. A process is a group of tasks sharing an
  address space and a descriptor table. Kernel threads are tasks without a
  user address space.
- PID 1 (`init`) is protected. It cannot be killed by signals from user space.
  Only the kernel ends it, as a controlled shutdown, as today. It gets the
  highest scheduling class.
- Sockets and a reworked system call layer are part of the later stages.
- Nothing that works today may break. The public kernel interfaces
  (`scheduler.h`, `process.h`) and the system call ABI stay stable until a
  stage explicitly replaces them with a documented compatible version.

## Stages

1. Per-CPU area through `%gs` with correct `swapgs` handling (`percpu.md`).
   `current` thread is published there and read with one instruction.
2. Per-CPU preemption count and the remaining per-CPU scheduler state moved
   into the per-CPU area. Debug checks: blocking while preemption is disabled,
   spinlock owner tracking.
3. Wait queues replacing the polling loops built on `scheduler_sleep(1)`
   (tty, pipe, `poll`, mutex, `waitpid`).
4. Split `struct thread` into task and process. Parent/child links, zombies,
   re-parenting to `init`, `SIGCHLD`.
5. Process groups, sessions, controlling terminal, job control, `nice` and
   scheduling classes. Load average and task accounting for monitors.
6. Per-CPU run queues with load balancing (done, see below).
7. System call layer rework and sockets.

## Scheduler in `src/kernel/sched` (implemented)

The old single-lock scheduler is gone. The public interface is still
`src/kernel/process/scheduler.h`; the implementation lives in `src/kernel/sched/`:

- `core.c`: `__schedule`, wake-up, context-switch tail (`sched_finish_switch`),
  sleep/block, per-CPU init and start, idle loop, CPU tick accounting.
- `fair.c`: EEVDF-like policy. Each CPU keeps its ready threads in an rbtree
  (`src/lib/rbtree.h`) ordered by virtual deadline; the tree also tracks the
  minimum virtual runtime. Weights come from the QoS class (idle 256,
  background 512, utility 768, default 1024, user-initiated 1536,
  user-interactive 2048); the base slice is `SCHEDULER_SLICE_MS` (3 ms) scaled
  by weight.
- `timer.c`: TSC-based `sched_clock_ns()` and per-CPU hrtimers (tick and
  balance timers) driven by the local APIC timer.
- `balance.c`: placement and load balancing.
- `thread.c`: thread creation, lookup by tid and reaping.

Every CPU owns a run queue (`struct rq`, `sched_rqs[]`) with its own spinlock.
The running thread is not in the tree.

- Placement (`sched_select_cpu`): among started CPUs the thread may run on, the
  least loaded one wins; the CPU the thread last ran on is kept unless it is
  loaded by at least one thread weight more than the best choice. Pinned
  threads stay on their CPU.
- Idle pull and periodic pull (`sched_pull_one`): an idle CPU takes one thread
  from the busiest queue. A busy CPU does the same from a balance hrtimer every
  `SCHED_BALANCE_NS` (64 ms, shifted by 1 ms per CPU), and only when the source
  load exceeds its own by at least two thread weights.
- `virtual_runtime` is kept relative to the queue minimum while a thread blocks
  or moves between queues.
- A thread placed on another CPU makes the placing CPU send a reschedule IPI to
  that CPU only.
- With the kernel command line option `syscalls=cpu0` (`sched_cpu0_funnel`),
  user threads are marked `kernel_only` and their system calls run on CPU 0.
  Without it system calls run on the CPU the thread is on.

## Verification

There are no host tests in the tree (`tests/` was removed). Logic is checked by
building the kernel and running it in a VM or on hardware. A panic goes through
the post-mortem code in `src/kernel/postmortem` (`ke_bugcheck`, stop codes, mini
dump kernel; the dump is readable from `/proc/crashdump`).
