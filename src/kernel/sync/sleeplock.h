#pragma once
#include <stdbool.h>
#include "waitqueue.h"

struct sleeplock {
  struct wait_queue waiters;
  bool busy;
};

#define SLEEPLOCK_INIT {WAIT_QUEUE_INIT, false}

void sleeplock_lock(struct sleeplock *lock);
void sleeplock_unlock(struct sleeplock *lock);
