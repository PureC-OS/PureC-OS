// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Сброс, приём и отправка для семейства Intel 8254x.
 * Прерываний нет, карту опрашивает сетевой поток ядра.
 */
#include "e1000.h"
#include <drivers/interrupts/timer.h>
#include <uapi/kernel/errno.h>

#define REG_ICR 0x00C0
#define REG_IMC 0x00D8
#define REG_RCTL 0x0100
#define REG_TCTL 0x0400
#define REG_TIPG 0x0410
#define REG_RX_RING 0x2800
#define REG_TX_RING 0x3800
#define REG_MULTICAST 0x5200
#define REG_MULTICAST_COUNT 128U
#define REG_MAC_LOW 0x5400
#define REG_MAC_HIGH 0x5404

/* Смещения от REG_RX_RING и REG_TX_RING, раскладка у них одинаковая. */
#define RING_BASE_LOW 0x00
#define RING_BASE_HIGH 0x04
#define RING_LENGTH 0x08
#define RING_HEAD 0x10
#define RING_TAIL 0x18

#define CTRL_RST (1U << 26)
#define MAC_HIGH_VALID (1U << 31)
#define RCTL_EN (1U << 1)
#define RCTL_BAM (1U << 15)
#define RCTL_SECRC (1U << 26)
#define TCTL_EN (1U << 1)
#define TCTL_PSP (1U << 3)
#define TCTL_RETRIES (15U << 4)
#define TCTL_DISTANCE (63U << 12)

#define STATUS_DONE (1U << 0)
#define RX_STATUS_LAST (1U << 1)
#define TX_COMMAND_LAST (1U << 0)
#define TX_COMMAND_CRC (1U << 1)
#define TX_COMMAND_REPORT (1U << 3)

#define RING_COUNT 256U
#define BUFFER_SIZE 2048U
#define RESET_SETTLE_MS 10U

struct rx_descriptor {
  uint64_t address;
  uint16_t length;
  uint16_t checksum;
  uint8_t status;
  uint8_t errors;
  uint16_t special;
} __attribute__((packed));

struct tx_descriptor {
  uint64_t address;
  uint16_t length;
  uint8_t checksum_offset;
  uint8_t command;
  uint8_t status;
  uint8_t checksum_start;
  uint16_t special;
} __attribute__((packed));

_Static_assert(sizeof(struct rx_descriptor) == 16, "RX descriptor is 16 bytes");
_Static_assert(sizeof(struct tx_descriptor) == 16, "TX descriptor is 16 bytes");
_Static_assert(RING_COUNT * 16U % 128U == 0, "ring length is a multiple of 128");

static void mask_interrupts(struct e1000 *card) {
  io_write32(&card->regs, REG_IMC, 0xFFFFFFFFU);
  (void)io_read32(&card->regs, REG_ICR);
}

static void stop(struct e1000 *card) {
  io_write32(&card->regs, REG_RCTL, 0);
  io_write32(&card->regs, REG_TCTL, 0);
}

static bool reset(struct e1000 *card) {
  mask_interrupts(card);
  stop(card);
  timer_sleep(RESET_SETTLE_MS);
  io_set32(&card->regs, E1000_REG_CTRL, CTRL_RST);
  if (!io_poll32(&card->regs, E1000_REG_CTRL, CTRL_RST, 0))
    return false;
  mask_interrupts(card);
  return true;
}

/* После сброса карта сама достаёт MAC из EEPROM и кладёт в регистры. */
static void load_mac(struct e1000 *card) {
  uint32_t low = io_read32(&card->regs, REG_MAC_LOW);
  uint32_t high = io_read32(&card->regs, REG_MAC_HIGH);
  for (uint32_t index = 0; index < 4; index++)
    card->net.mac[index] = (uint8_t)(low >> (index * 8));
  card->net.mac[4] = (uint8_t)high;
  card->net.mac[5] = (uint8_t)(high >> 8);
  io_write32(&card->regs, REG_MAC_HIGH, (high & 0xFFFFU) | MAC_HIGH_VALID);
}

static void program_ring(struct e1000 *card, uint32_t reg,
                         const struct net_ring *ring, uint32_t tail) {
  io_write32(&card->regs, reg + RING_BASE_LOW, (uint32_t)ring->descriptors.bus);
  io_write32(&card->regs, reg + RING_BASE_HIGH,
             (uint32_t)(ring->descriptors.bus >> 32));
  io_write32(&card->regs, reg + RING_LENGTH,
             ring->count * ring->descriptor_size);
  io_write32(&card->regs, reg + RING_HEAD, 0);
  io_write32(&card->regs, reg + RING_TAIL, tail);
}

static bool setup_rings(struct e1000 *card) {
  if (!net_ring_alloc_rx(card->dev, &card->rx, RING_COUNT,
                         sizeof(struct rx_descriptor), BUFFER_SIZE) ||
      !net_ring_alloc_tx(card->dev, &card->tx, RING_COUNT,
                         sizeof(struct tx_descriptor), BUFFER_SIZE))
    return false;
  for (uint32_t index = 0; index < RING_COUNT; index++) {
    volatile struct rx_descriptor *rx = net_ring_descriptor(&card->rx, index);
    volatile struct tx_descriptor *tx = net_ring_descriptor(&card->tx, index);
    rx->address = net_ring_rx_bus(&card->rx, index);
    tx->status = STATUS_DONE; /* свободен */
  }
  return true;
}

static void start(struct e1000 *card) {
  for (uint32_t index = 0; index < REG_MULTICAST_COUNT; index++)
    io_write32(&card->regs, REG_MULTICAST + index * 4, 0);
  program_ring(card, REG_RX_RING, &card->rx, RING_COUNT - 1);
  io_write32(&card->regs, REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);
  program_ring(card, REG_TX_RING, &card->tx, 0);
  /* Паузы между кадрами: для гигабита свои, для 10/100 свои. */
  bool gigabit = card->speed_mbps == 1000;
  io_write32(&card->regs, REG_TIPG,
             10U | ((gigabit ? 8U : 10U) << 10) | ((gigabit ? 6U : 10U) << 20));
  io_write32(&card->regs, REG_TCTL,
             TCTL_EN | TCTL_PSP | TCTL_RETRIES | TCTL_DISTANCE);
  io_set32(&card->regs, E1000_REG_CTRL, E1000_CTRL_SLU);
}

static bool transmit(void *context, struct net_buffer *buffer) {
  struct e1000 *card = context;
  struct net_ring *ring = &card->tx;
  uint32_t index = ring->next;
  uint32_t after = net_ring_after(ring, index);
  volatile struct tx_descriptor *descriptor = net_ring_descriptor(ring, index);
  volatile struct tx_descriptor *guard = net_ring_descriptor(ring, after);
  /* Один дескриптор всегда держим пустым. Займёшь все, хвост догонит голову,
   * а для карты это значит "кольцо пустое": она встаёт колом навсегда, и сеть
   * пиздец. На этом мы и ловили зависание под нагрузкой. */
  if (!(descriptor->status & STATUS_DONE) || !(guard->status & STATUS_DONE))
    return false;
  uint16_t length = (uint16_t)buffer->length;
  uint64_t address = net_ring_transmit(ring, index, buffer);
  if (!address)
    return false;
  descriptor->address = address;
  descriptor->length = length;
  descriptor->checksum_offset = 0;
  descriptor->checksum_start = 0;
  descriptor->special = 0;
  descriptor->status = 0;
  descriptor->command = TX_COMMAND_LAST | TX_COMMAND_CRC | TX_COMMAND_REPORT;
  __atomic_thread_fence(__ATOMIC_RELEASE);
  ring->next = after;
  io_write32(&card->regs, REG_TX_RING + RING_TAIL, after);
  return true;
}

static void receive_one(struct e1000 *card,
                        const volatile struct rx_descriptor *descriptor,
                        uint32_t index) {
  /* Кадр из нескольких буферов сюда прийти не должен: MTU 1500, буфер 2048. */
  if (descriptor->errors || !(descriptor->status & RX_STATUS_LAST)) {
    card->net.stats.rx_errors++;
    return;
  }
  struct net_buffer *buffer =
      net_ring_receive(&card->rx, index, descriptor->length);
  if (buffer)
    (void)net_device_receive(&card->net, buffer);
  else
    card->net.stats.rx_dropped++;
}

static void poll(void *context, uint32_t budget) {
  struct e1000 *card = context;
  struct net_ring *ring = &card->rx;
  while (budget--) {
    uint32_t index = ring->next;
    volatile struct rx_descriptor *descriptor = net_ring_descriptor(ring, index);
    if (!(descriptor->status & STATUS_DONE))
      break;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    receive_one(card, descriptor, index);
    descriptor->address = net_ring_rx_bus(ring, index);
    descriptor->status = 0;
    descriptor->errors = 0;
    descriptor->length = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    io_write32(&card->regs, REG_RX_RING + RING_TAIL, index);
    ring->next = net_ring_after(ring, index);
  }
}

static bool link_up(void *context) {
  struct e1000 *card = context;
  return io_read32(&card->regs, E1000_REG_STATUS) & E1000_STATUS_LU;
}

static const struct net_device_ops ops = {
    .transmit = transmit,
    .poll = poll,
    .link_up = link_up,
};

int e1000_probe(struct pci_dev *pdev, const struct pci_device_id *id) {
  const struct e1000_chip *chip = id->data;
  struct e1000 *card = dev_alloc(&pdev->dev, sizeof(*card));
  if (!card)
    return -KERR_NOMEM;
  card->dev = &pdev->dev;
  card->speed_mbps = 1000;
  card->full_duplex = true;
  if (!pci_map_bar(pdev, 0, &card->regs) || !pci_enable_dma(pdev))
    return -KERR_IO;
  if (!reset(card)) {
    dev_err(card->dev, "reset timed out");
    return -KERR_TIMEDOUT;
  }
  load_mac(card);
  if (chip->setup_link)
    chip->setup_link(card);
  if (!setup_rings(card)) {
    net_ring_free(&card->rx);
    return -KERR_NOMEM;
  }
  start(card);
  card->net.ops = &ops;
  card->net.driver_context = card;
  if (!netdev_register(card->dev, &card->net)) {
    stop(card);
    net_ring_free(&card->rx);
    return -KERR_IO;
  }
  return 0;
}
