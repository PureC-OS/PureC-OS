// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Форматирование, прямое чтение секторов, скан USB.
 */
#pragma once
#include <stdint.h>

#define FS_TYPE_EXT2 1
#define FS_TYPE_AUTO 255

struct format_request {
  char device[32];
  char serial[32];
  char erase[8];
  uint8_t fs_type;
  uint8_t reserved[3];
};

struct usb_scan_status {
  uint32_t xhci_controllers;
  uint32_t xhci_connected_ports;
  uint32_t xhci_addressed_devices;
  uint32_t xhci_disks;
  uint32_t xhci_hid_mice;
  uint32_t xhci_hid_interfaces;
  uint32_t xhci_hubs;
  uint32_t xhci_mouse_transfer_errors;
  uint32_t xhci_failures;
  uint32_t xhci_stage;
  uint32_t xhci_error;
  uint32_t xhci_last_port;
  uint32_t xhci_portsc;
  uint32_t xhci_completion_code;
  uint32_t xhci_max_ports;
  uint32_t xhci_usb_status;
  uint32_t xhci_scratchpad_count;
  uint32_t ehci_connected_ports;
  uint32_t ehci_high_speed_ports;
  uint32_t ehci_disks;
  uint32_t ehci_failures;
  uint32_t ehci_stage;
};

struct custom_format_request {
  char device[32];
  uint32_t partition_count;
  uint64_t sizes_gb[4];
  uint32_t reserved;
};

#define DISK_IO_MAX_SECTORS 128

struct disk_io_request {
  char device[16];
  uint64_t lba;
  uint64_t buffer;
  uint32_t count;
  uint32_t write;
};
