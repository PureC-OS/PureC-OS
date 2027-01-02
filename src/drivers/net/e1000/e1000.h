// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Общая часть старых гигабитных карт Intel (семейство 8254x).
 * Регистры, кольца и отправка у них одинаковые, отличается только то, как
 * поднимается линк. Поэтому карта описывается одной структурой e1000_chip.
 */
#pragma once
#include <drivers/pci.h>
#include <net/netdevice.h>
#include <net/ring.h>
#include <stdbool.h>
#include <stdint.h>

#define E1000_REG_CTRL 0x0000
#define E1000_REG_STATUS 0x0008
#define E1000_REG_CTRL_EXT 0x0018
#define E1000_REG_MDIC 0x0020

#define E1000_CTRL_FD (1U << 0)
#define E1000_CTRL_SLU (1U << 6)
#define E1000_STATUS_LU (1U << 1)

struct e1000;

struct e1000_chip {
  /* Поднять линк и заполнить speed_mbps. 0, если карта справится сама. */
  void (*setup_link)(struct e1000 *card);
};

struct e1000 {
  struct device *dev;
  struct io_region regs;
  struct net_device net;
  struct net_ring rx;
  struct net_ring tx;
  uint8_t phy_address;
  uint16_t speed_mbps;
  bool full_duplex;
};

/* probe для всех карт семейства, вариант чипа берёт из id->data. */
int e1000_probe(struct pci_dev *pdev, const struct pci_device_id *id);
