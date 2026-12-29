// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Intel 82543GC и 82544GC с медным портом.
 * Всё общее в e1000_core.c, здесь только возня с линком: PHY приходится
 * будить и уговаривать руками. Оптическая 82543GC (8086:1001) не
 * поддерживается, ей нужен другой способ поднять линк.
 */
#include "e1000.h"
#include <drivers/interrupts/timer.h>

#define CTRL_IGNORE_LOSS (1U << 7)
#define CTRL_SPEED_MASK 0x00000300U
#define CTRL_SPEED_100 0x00000100U
#define CTRL_SPEED_1000 0x00000200U
#define CTRL_FORCE_SPEED (1U << 11)
#define CTRL_FORCE_DUPLEX (1U << 12)
#define CTRL_EXT_PHY_RESET_DIR 0x00400000U
#define CTRL_EXT_PHY_RESET 0x00000010U

#define MDIC_REG_SHIFT 16
#define MDIC_PHY_SHIFT 21
#define MDIC_WRITE (1U << 26)
#define MDIC_READ (1U << 27)
#define MDIC_READY (1U << 28)
#define MDIC_ERROR (1U << 30)
#define MDIC_ATTEMPTS 1024U

#define MII_CONTROL 0x00
#define MII_STATUS 0x01
#define MII_ID1 0x02
#define MII_ID2 0x03
#define MII_ADVERTISE 0x04
#define MII_GIGABIT_CONTROL 0x09
#define MII_CONTROL_AUTO 0x1000U
#define MII_CONTROL_RESTART 0x0200U
#define MII_STATUS_AUTO_DONE 0x0020U
#define MII_ADVERTISE_10_100 0x01E0U
#define MII_ADVERTISE_PAUSE 0x0400U
#define MII_GIGABIT_FULL 0x0200U

/* Свой регистр состояния PHY Marvell 88E1000. */
#define M88_STATUS 0x11
#define M88_LINK 0x0400U
#define M88_RESOLVED 0x0800U
#define M88_FULL_DUPLEX 0x2000U
#define M88_SPEED_MASK 0xC000U
#define M88_SPEED_100 0x4000U
#define M88_SPEED_1000 0x8000U

#define PHY_COUNT 32U
#define PHY_USUAL_ADDRESS 1U
#define AUTO_TIMEOUT_MS 3000U
#define LINK_TIMEOUT_MS 500U

static bool mdio(struct e1000 *card, uint32_t command, uint32_t *result) {
  io_write32(&card->regs, E1000_REG_MDIC, command);
  for (uint32_t attempt = 0; attempt < MDIC_ATTEMPTS; attempt++) {
    uint32_t value = io_read32(&card->regs, E1000_REG_MDIC);
    if (value & MDIC_READY) {
      *result = value;
      return !(value & MDIC_ERROR);
    }
    arch_cpu_relax();
  }
  return false;
}

static bool phy_read(struct e1000 *card, uint8_t reg, uint16_t *value) {
  uint32_t result;
  if (!mdio(card, ((uint32_t)reg << MDIC_REG_SHIFT) |
                      ((uint32_t)card->phy_address << MDIC_PHY_SHIFT) |
                      MDIC_READ, &result))
    return false;
  *value = (uint16_t)result;
  return true;
}

static void phy_write(struct e1000 *card, uint8_t reg, uint16_t value) {
  uint32_t result;
  (void)mdio(card, value | ((uint32_t)reg << MDIC_REG_SHIFT) |
                       ((uint32_t)card->phy_address << MDIC_PHY_SHIFT) |
                       MDIC_WRITE, &result);
}

static bool phy_answers(struct e1000 *card, uint8_t address) {
  uint16_t id1, id2;
  card->phy_address = address;
  if (!phy_read(card, MII_ID1, &id1) || !phy_read(card, MII_ID2, &id2) ||
      !id1 || id1 == 0xFFFF)
    return false;
  dev_info(card->dev, "PHY %04x:%04x at address %u", id1, id2, address);
  return true;
}

/* Обычно PHY сидит на адресе 1, но бывает, что хер там. Тогда ищем везде. */
static bool phy_find(struct e1000 *card) {
  if (phy_answers(card, PHY_USUAL_ADDRESS))
    return true;
  for (uint32_t address = 0; address < PHY_COUNT; address++)
    if (address != PHY_USUAL_ADDRESS && phy_answers(card, (uint8_t)address))
      return true;
  return false;
}

/* true, когда PHY договорился со свитчем и знает скорость. */
static bool phy_link_ready(struct e1000 *card) {
  uint16_t status;
  uint16_t need = M88_LINK | M88_RESOLVED;
  if (!phy_read(card, M88_STATUS, &status) || (status & need) != need)
    return false;
  uint16_t speed = status & M88_SPEED_MASK;
  card->speed_mbps = speed == M88_SPEED_1000 ? 1000
                     : speed == M88_SPEED_100 ? 100 : 10;
  card->full_duplex = status & M88_FULL_DUPLEX;
  return true;
}

static bool phy_negotiated(struct e1000 *card) {
  uint16_t status;
  /* Первое чтение отдаёт старое состояние, верить можно только второму. */
  return phy_read(card, MII_STATUS, &status) &&
         phy_read(card, MII_STATUS, &status) && (status & MII_STATUS_AUTO_DONE);
}

static bool wait_for(struct e1000 *card, bool (*ready)(struct e1000 *),
                     uint32_t timeout_ms) {
  uint64_t start = timer_ticks();
  while (timer_ticks() - start < timeout_ms) {
    if (ready(card))
      return true;
    timer_sleep(1);
  }
  return false;
}

/* Сам чип скорость у PHY не спрашивает, её надо вбить руками. */
static void force_speed(struct e1000 *card) {
  uint32_t control = io_read32(&card->regs, E1000_REG_CTRL);
  control &= ~(CTRL_SPEED_MASK | CTRL_IGNORE_LOSS);
  control |= E1000_CTRL_SLU | CTRL_FORCE_SPEED | CTRL_FORCE_DUPLEX;
  if (card->full_duplex)
    control |= E1000_CTRL_FD;
  if (card->speed_mbps == 1000)
    control |= CTRL_SPEED_1000;
  else if (card->speed_mbps == 100)
    control |= CTRL_SPEED_100;
  io_write32(&card->regs, E1000_REG_CTRL, control);
}

static void setup_link(struct e1000 *card) {
  timer_sleep(20);
  if (io_read32(&card->regs, E1000_REG_STATUS) & E1000_STATUS_LU) {
    if (phy_find(card))
      (void)phy_link_ready(card);
    force_speed(card);
    return;
  }
  uint32_t extended =
      io_read32(&card->regs, E1000_REG_CTRL_EXT) | CTRL_EXT_PHY_RESET_DIR;
  io_write32(&card->regs, E1000_REG_CTRL_EXT, extended & ~CTRL_EXT_PHY_RESET);
  timer_sleep(10);
  io_write32(&card->regs, E1000_REG_CTRL_EXT, extended | CTRL_EXT_PHY_RESET);
  timer_sleep(1);
  io_set32(&card->regs, E1000_REG_CTRL,
           E1000_CTRL_SLU | CTRL_FORCE_SPEED | CTRL_FORCE_DUPLEX);
  if (!phy_find(card)) {
    dev_warn(card->dev, "no PHY found, assuming 1000/full");
    force_speed(card);
    return;
  }
  phy_write(card, MII_ADVERTISE, MII_ADVERTISE_10_100 | MII_ADVERTISE_PAUSE);
  phy_write(card, MII_GIGABIT_CONTROL, MII_GIGABIT_FULL);
  phy_write(card, MII_CONTROL, MII_CONTROL_AUTO | MII_CONTROL_RESTART);
  if (!wait_for(card, phy_negotiated, AUTO_TIMEOUT_MS))
    dev_warn(card->dev, "auto-negotiation timed out");
  if (!wait_for(card, phy_link_ready, LINK_TIMEOUT_MS))
    dev_warn(card->dev, "PHY reports no link, assuming 1000/full");
  force_speed(card);
}

static const struct e1000_chip chip = {.setup_link = setup_link};

static const struct pci_device_id ids[] = {
    {PCI_DEVICE(0x8086, 0x1004), .data = &chip},
    {PCI_DEVICE(0x8086, 0x100C), .data = &chip},
    {0},
};

static struct pci_driver e1000_82543gc = {
    .name = "e1000-82543gc",
    .ids = ids,
    .probe = e1000_probe,
};
pci_driver_register(e1000_82543gc);
