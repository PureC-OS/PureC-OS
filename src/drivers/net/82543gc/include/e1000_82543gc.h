#pragma once
#include <stdbool.h>
#ifdef CONFIG_E1000_82543GC
bool e1000_82543gc_init(void);
#else
static inline bool e1000_82543gc_init(void) { return false; }
#endif
