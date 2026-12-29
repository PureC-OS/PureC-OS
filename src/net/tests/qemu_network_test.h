#pragma once

#include <stdbool.h>

#ifdef CONFIG_NET_QEMU_TEST
bool qemu_network_test_requested(void);
void qemu_network_test_thread(void *argument);
#else
static inline bool qemu_network_test_requested(void) { return false; }
static inline void qemu_network_test_thread(void *argument) {}
#endif
