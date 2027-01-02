// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <kernel/klog.h>
#include <kernel/process/scheduler.h>
#include <mm/oom.h>
#include <mm/pmm.h>
#include <mm/swap.h>
#include <mm/vmm.h>

#define KSWAPD_PERIOD_MS 200U
#define KSWAPD_IDLE_MS 1000U
#define KSWAPD_BATCH 32U

static void balance(uint64_t low, uint64_t high) {
  uint64_t free_pages = pmm_available_bytes() / PMM_PAGE_SIZE;
  if (free_pages >= low)
    return;
  while (free_pages < high && vmm_swap_reclaim(KSWAPD_BATCH)) {
    scheduler_sleep(1);
    free_pages = pmm_available_bytes() / PMM_PAGE_SIZE;
  }
}

static void kswapd(void *argument) {
  (void)argument;
  swap_probe();
  uint64_t reserve = oom_kernel_reserve_pages();
  uint64_t low = reserve * 4 < 2048 ? 2048 : reserve * 4;
  uint64_t high = reserve * 8 < low * 2 ? low * 2 : reserve * 8;
  for (;;) {
    bool enabled = swap_enabled();
    scheduler_sleep(enabled ? KSWAPD_PERIOD_MS : KSWAPD_IDLE_MS);
    if (enabled)
      balance(low, high);
  }
}

void swap_daemon_start(void) {
  int tid = scheduler_create_thread(kswapd, 0, "kswapd", 3, -1);
  if (tid < 0) {
    klog(KLOG_WARN, "swap: failed to start kswapd");
    return;
  }
  scheduler_set_qos(tid, SCHED_QOS_BACKGROUND);
}
