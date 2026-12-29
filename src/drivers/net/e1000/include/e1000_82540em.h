#pragma once

#include <stdbool.h>

#ifdef CONFIG_E1000
bool e1000_82540em_init(void);
#else
static inline bool e1000_82540em_init(void) { return false; }
#endif
