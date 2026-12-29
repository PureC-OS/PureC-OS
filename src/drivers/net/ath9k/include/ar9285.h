#pragma once

#include <stdbool.h>

#ifdef CONFIG_ATH9K
bool ar9285_init(void);
bool ar9285_present(void);
#else
static inline bool ar9285_init(void) { return false; }
static inline bool ar9285_present(void) { return false; }
#endif
