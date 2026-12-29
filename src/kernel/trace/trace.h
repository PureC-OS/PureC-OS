#pragma once
#include <stdint.h>
#include <uapi/kernel/trace.h>

struct trace_record;
struct process;
struct syscall_regs;

int32_t trace_attach(uint32_t pid, uint32_t flags);
int32_t trace_read(int32_t id, struct trace_record *out, uint32_t max, uint32_t timeout_ms);
int32_t trace_control(int32_t id, uint32_t op, uint64_t arg);
void trace_fork(struct process *parent, struct process *child);
void trace_process_exit(struct process *process, int32_t status, int32_t signal);
uint64_t trace_syscall_enter(struct process *p, uint64_t nr, const uint64_t args[6]);
void trace_syscall_exit(struct process *p, uint64_t nr, const uint64_t args[6], int64_t ret, uint64_t start);
