// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 */
#include <drivers/interrupts/timer.h>
#include <kernel/klog.h>
#include <kernel/process/scheduler.h>
#include <kernel/sync/spinlock.h>
#include <net/inet.h>
#include <net/loopback.h>
#include <net/net.h>
#include <net/netdevice.h>
#include <net/socket.h>
#include <net/wifi/wifi.h>

#define NET_POLL_BUDGET 64U
#define NET_POLL_INTERVAL_MS 1U

void net_proc_init(void);

static bool ready;
static spinlock_t periodic_lock = SPINLOCK_INIT;
static struct net_periodic *periodic_head;

uint64_t net_now_ms(void) { return timer_ticks(); }

void net_wake_service(void) {}

void net_register_periodic(struct net_periodic *periodic) {
  periodic->due_ms = timer_ticks() + periodic->period_ms;
  uint64_t flags = spin_lock_irqsave(&periodic_lock);
  periodic->next = periodic_head;
  __atomic_store_n(&periodic_head, periodic, __ATOMIC_RELEASE);
  spin_unlock_irqrestore(&periodic_lock, flags);
}

void net_run_periodic(uint64_t now) {
  for (struct net_periodic *p = __atomic_load_n(&periodic_head, __ATOMIC_ACQUIRE);
       p; p = p->next) {
    if (now < p->due_ms)
      continue;
    p->due_ms = now + p->period_ms;
    p->run(now);
  }
}

static void wifi_periodic_run(uint64_t now) { wifi_poll(now); }

static struct net_periodic wifi_periodic = {.name = "wifi", .run = wifi_periodic_run,
                                            .period_ms = 10};

bool net_service_init(void) {
  net_proc_init();
  sock_init();
  wifi_system_init();
  net_register_periodic(&wifi_periodic);
  if (!inet_init()) {
    klog(KLOG_ERROR, "net: IPv4 initialization failed");
    ready = false;
    return false;
  }
  return true;
}

bool net_service_start(void) {
  ready = net_device_first() != 0;
  (void)loopback_init();
  if (!ready)
    klog(KLOG_WARN, "net: no supported network adapter found");
  inet_start();
  return ready;
}

bool net_service_is_ready(void) { return ready; }

void net_service_thread(void *argument) {
  (void)argument;
  for (;;) {
    net_device_poll_all(NET_POLL_BUDGET);
    uint32_t received = net_rx_action(UINT32_MAX);
    net_tx_action();
    net_run_periodic(timer_ticks());
    if (received >= NET_POLL_BUDGET)
      scheduler_yield();
    else
      scheduler_sleep(NET_POLL_INTERVAL_MS);
  }
}
