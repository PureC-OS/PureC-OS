#pragma once
#include <stdint.h>

#define KITIMER_REAL 0
#define KITIMER_VIRTUAL 1
#define KITIMER_PROF 2

struct process;

struct kernel_timeval {
  int64_t seconds;
  int64_t microseconds;
};

struct kernel_itimerval {
  struct kernel_timeval interval;
  struct kernel_timeval value;
};

int32_t itimer_set(int32_t which, const struct kernel_itimerval *value,
                   struct kernel_itimerval *old);
int32_t itimer_get(int32_t which, struct kernel_itimerval *out);
void itimer_release(struct process *process);
