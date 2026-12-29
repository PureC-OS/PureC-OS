#pragma once

#define KCONFIG_FILLER_1 0,
#define KCONFIG_SECOND(first, second, ...) second
#define KCONFIG_SET(value) KCONFIG_SET_PASTE(value)
#define KCONFIG_SET_PASTE(value) KCONFIG_SET_PICK(KCONFIG_FILLER_##value)
#define KCONFIG_SET_PICK(filler) KCONFIG_SECOND(filler 1, 0, 0)

#define IS_BUILTIN(option) KCONFIG_SET(option)
#define IS_MODULE(option) KCONFIG_SET(option##_MODULE)
#define IS_ENABLED(option) (IS_BUILTIN(option) || IS_MODULE(option))
