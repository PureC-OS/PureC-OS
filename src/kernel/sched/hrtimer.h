#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <lib/rbtree.h>

struct hrtimer {
  struct rb_node node;
  uint64_t expires;
  void (*fn)(struct hrtimer *timer);
  uint64_t arg;
  uint64_t arg2;
  int16_t cpu;
  bool queued;
};
