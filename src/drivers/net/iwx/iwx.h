#pragma once

#include <stdbool.h>

#ifdef CONFIG_IWX
bool iwx_start(void);
#else
static inline bool iwx_start(void) { return false; }
#endif
