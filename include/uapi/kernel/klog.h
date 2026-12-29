// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Сохранить лог ядра в файл.
 */
#pragma once

struct save_klog_request {
  char device[32];
  char path[64];
};
