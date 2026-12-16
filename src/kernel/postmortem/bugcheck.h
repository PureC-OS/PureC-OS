#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "bugcheck_codes.h"

struct bugcheck_site
{
  const char *file;
  const char *func;
  int line;
};

__attribute__((noreturn)) void ke_bugcheck_ex(const struct bugcheck_site *site,
                                              uint32_t code, uint64_t p1,
                                              uint64_t p2, uint64_t p3,
                                              uint64_t p4, const char *fmt, ...);

__attribute__((noreturn)) void ke_bugcheck_trap(const struct bugcheck_site *site,
                                                const struct pm_regs_x86_64 *regs);

bool ke_bugcheck_active(void);
void ke_bugcheck_park_cpu(const struct pm_regs_x86_64 *regs);

#define BUGCHECK_SITE (&(const struct bugcheck_site){__FILE__, __func__, __LINE__})

#define BUGCHECK_EX(code, p1, p2, p3, p4, ...)                                   \
  ke_bugcheck_ex(BUGCHECK_SITE, (code), (uint64_t)(p1), (uint64_t)(p2),          \
                 (uint64_t)(p3), (uint64_t)(p4), __VA_ARGS__)

#define BUGCHECK(code, ...) BUGCHECK_EX(code, 0, 0, 0, 0, __VA_ARGS__)

#define BUGCHECK_ON(cond, code, ...)    \
  do                                    \
  {                                     \
    if (__builtin_expect(!!(cond), 0))  \
      BUGCHECK(code, __VA_ARGS__);      \
  } while (0)
