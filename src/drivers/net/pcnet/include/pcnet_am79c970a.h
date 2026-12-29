#pragma once
#include <stdbool.h>
#ifdef CONFIG_PCNET
bool pcnet_am79c970a_init(void);
#else
static inline bool pcnet_am79c970a_init(void) { return false; }
#endif
