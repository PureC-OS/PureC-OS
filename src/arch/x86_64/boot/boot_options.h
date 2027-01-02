#pragma once
#include <stdbool.h>

bool boot_syscalls_cpu0(void);
bool boot_console_verbose(void);
bool boot_idle_halt(void);
bool boot_nohz_off(void);
bool boot_kcall_irqs_off(void);
const char *boot_cmdline(void);
