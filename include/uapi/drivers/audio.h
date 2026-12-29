// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Состояние звука: громкость, выход, кто сейчас играет.
 */
#pragma once
#include <stdint.h>

#define AUDIO_BACKEND_NONE 0
#define AUDIO_BACKEND_PC_SPEAKER 1
#define AUDIO_BACKEND_HDA 2

struct audio_status {
  uint32_t volume;
  uint32_t muted;
  uint32_t backend;
  uint32_t available_backends;
  uint32_t pcm_ready;
  uint32_t test_active;
  uint32_t output_device_count;
  uint32_t selected_output_device;
  uint32_t hda_codec;
  uint32_t hda_dac_node;
  uint32_t hda_pin_node;
};
