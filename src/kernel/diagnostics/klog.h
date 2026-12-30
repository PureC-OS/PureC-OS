// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Старый путь к логу. Живёт только ради модуля acpi: он в своём репозитории и
 * подключает "kernel/diagnostics/klog.h". Путь ниже относительный, потому что
 * папку include/ его сборка не видит. Переедет он, и этот файл нахуй.
 */
#pragma once
#include "../../../include/kernel/klog.h"
