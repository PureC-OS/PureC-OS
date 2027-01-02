// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * AMD PCnet Am79C970A: древняя карта, живёт в основном в VirtualBox и QEMU.
 * Умеет только 32-битные адреса и работает через порты. Регистров наружу
 * торчит два: в RAP пишешь номер, через RDP или BDP читаешь и пишешь значение.
 */
#include <drivers/interrupts/timer.h>
#include <drivers/pci.h>
#include <lib/string.h>
#include <net/netdevice.h>
#include <net/ring.h>
#include <uapi/kernel/errno.h>

#define REG_DATA 0x10
#define REG_ADDRESS 0x14
#define REG_RESET 0x18
#define REG_BUS_DATA 0x1C
#define REG_RESET_16BIT 0x14

#define CSR_STATUS 0
#define CSR_INIT_LOW 1
#define CSR_INIT_HIGH 2
#define CSR_INTERRUPT_MASK 3

#define STATUS_INIT 0x0001U
#define STATUS_START 0x0002U
#define STATUS_STOP 0x0004U
#define STATUS_SEND_NOW 0x0008U
#define STATUS_TX_ON 0x0010U
#define STATUS_RX_ON 0x0020U
#define STATUS_RUNNING (STATUS_TX_ON | STATUS_RX_ON)
#define STATUS_INIT_DONE 0x0100U
#define STATUS_EVENTS 0xFF00U
#define STATUS_MISSED 0x1000U

/* Режим с 32-битными дескрипторами, именно таких, как ниже. */
#define BCR_STYLE 20
#define BCR_STYLE_MASK 0x01FFU
#define BCR_STYLE_32BIT 0x0102U

#define DESC_CARD_OWNS 0x8000U
#define DESC_ERROR 0x4000U
#define DESC_FIRST 0x0200U
#define DESC_LAST 0x0100U
#define DESC_WHOLE_FRAME (DESC_FIRST | DESC_LAST)

/* Одно соединение может прислать 45 кадров залпом, и не одно оно такое. На 16
 * местах всё лишнее терялось. Больше 512 карта не умеет. */
#define RING_COUNT 256U
#define RING_COUNT_LOG2 8U
#define BUFFER_SIZE 1548U
#define FRAME_MIN 60U
#define CRC_SIZE 4U

struct init_block {
  uint16_t mode;
  uint16_t ring_lengths;
  uint8_t mac[6];
  uint16_t reserved;
  uint32_t multicast[2];
  uint32_t rx_ring;
  uint32_t tx_ring;
} __attribute__((packed));

struct rx_descriptor {
  uint32_t address;
  uint16_t buffer_length;
  uint16_t status;
  uint32_t frame_length;
  uint32_t reserved;
} __attribute__((packed));

struct tx_descriptor {
  uint32_t address;
  uint16_t length;
  uint16_t status;
  uint32_t misc;
  uint32_t reserved;
} __attribute__((packed));

_Static_assert(sizeof(struct init_block) == 28, "init block is 28 bytes");
_Static_assert(sizeof(struct rx_descriptor) == 16, "RX descriptor is 16 bytes");
_Static_assert(sizeof(struct tx_descriptor) == 16, "TX descriptor is 16 bytes");
_Static_assert(RING_COUNT == 1U << RING_COUNT_LOG2, "ring size is a power of 2");

struct pcnet {
  struct device *dev;
  struct io_region regs;
  struct net_device net;
  struct net_ring rx;
  struct net_ring tx;
  struct dma_buffer init;
};

static uint16_t csr_read(struct pcnet *card, uint16_t reg) {
  io_write32(&card->regs, REG_ADDRESS, reg);
  return (uint16_t)io_read32(&card->regs, REG_DATA);
}

static void csr_write(struct pcnet *card, uint16_t reg, uint16_t value) {
  io_write32(&card->regs, REG_ADDRESS, reg);
  io_write32(&card->regs, REG_DATA, value);
}

static bool status_wait(struct pcnet *card, uint16_t mask, uint16_t want) {
  io_write32(&card->regs, REG_ADDRESS, CSR_STATUS);
  return io_poll32(&card->regs, REG_DATA, mask, want);
}

/* Длину карта хочет отрицательной, а старшие четыре бита единицами. Не
 * спрашивай, это AMD из девяностых. */
static uint16_t encode_length(uint32_t length) {
  return (uint16_t)(0xF000U | ((0U - length) & 0x0FFFU));
}

/* Чтение RESET сбрасывает карту. Неизвестно, в каком режиме её бросили, 16 или
 * 32 бита, поэтому дёргаем оба. Первая 32-битная запись переводит в 32 бита. */
static bool reset(struct pcnet *card) {
  (void)io_read32(&card->regs, REG_RESET);
  (void)io_read16(&card->regs, REG_RESET_16BIT);
  timer_sleep(1);
  for (uint32_t index = 0; index < 6; index++)
    card->net.mac[index] = io_read8(&card->regs, index);
  io_write32(&card->regs, REG_DATA, 0);
  if (!status_wait(card, STATUS_STOP | STATUS_INIT | STATUS_START, STATUS_STOP))
    return false;
  io_write32(&card->regs, REG_ADDRESS, BCR_STYLE);
  io_write32(&card->regs, REG_BUS_DATA, BCR_STYLE_32BIT);
  return (io_read32(&card->regs, REG_BUS_DATA) & BCR_STYLE_MASK) ==
         BCR_STYLE_32BIT;
}

static bool setup_memory(struct pcnet *card) {
  if (!net_ring_alloc_rx(card->dev, &card->rx, RING_COUNT,
                         sizeof(struct rx_descriptor), BUFFER_SIZE) ||
      !net_ring_alloc_tx(card->dev, &card->tx, RING_COUNT,
                         sizeof(struct tx_descriptor), BUFFER_SIZE) ||
      !dma_alloc(card->dev, &card->init, sizeof(struct init_block)))
    return false;
  for (uint32_t index = 0; index < RING_COUNT; index++) {
    volatile struct rx_descriptor *rx = net_ring_descriptor(&card->rx, index);
    rx->address = (uint32_t)net_ring_rx_bus(&card->rx, index);
    rx->buffer_length = encode_length(BUFFER_SIZE);
    rx->status = DESC_CARD_OWNS;
  }
  struct init_block *init = card->init.cpu;
  init->ring_lengths =
      (uint16_t)((RING_COUNT_LOG2 << 12) | (RING_COUNT_LOG2 << 4));
  memcpy(init->mac, card->net.mac, sizeof(init->mac));
  init->rx_ring = (uint32_t)card->rx.descriptors.bus;
  init->tx_ring = (uint32_t)card->tx.descriptors.bus;
  __atomic_thread_fence(__ATOMIC_RELEASE);
  return true;
}

static bool start(struct pcnet *card) {
  csr_write(card, CSR_INIT_LOW, (uint16_t)card->init.bus);
  csr_write(card, CSR_INIT_HIGH, (uint16_t)(card->init.bus >> 16));
  csr_write(card, CSR_INTERRUPT_MASK, 0);
  csr_write(card, CSR_STATUS, STATUS_INIT);
  if (!status_wait(card, STATUS_INIT_DONE, STATUS_INIT_DONE))
    return false;
  csr_write(card, CSR_STATUS, STATUS_INIT_DONE);
  csr_write(card, CSR_STATUS, STATUS_START);
  return status_wait(card, STATUS_RUNNING, STATUS_RUNNING);
}

static bool transmit(void *context, struct net_buffer *buffer) {
  struct pcnet *card = context;
  struct net_ring *ring = &card->tx;
  volatile struct tx_descriptor *descriptor =
      net_ring_descriptor(ring, ring->next);
  if (descriptor->status & DESC_CARD_OWNS)
    return false;
  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  if (!net_buffer_pad(buffer, FRAME_MIN))
    return false;
  /* Длину берём заранее: net_ring_transmit() пакет уже мог освободить. */
  uint32_t length = buffer->length;
  uint64_t address = net_ring_transmit(ring, ring->next, buffer);
  if (!address)
    return false;
  descriptor->address = (uint32_t)address;
  descriptor->misc = 0;
  descriptor->length = encode_length(length);
  /* Бит владельца ставим последним: после него дескриптор уже не наш. */
  __atomic_thread_fence(__ATOMIC_RELEASE);
  descriptor->status = DESC_CARD_OWNS | DESC_WHOLE_FRAME;
  __atomic_thread_fence(__ATOMIC_RELEASE);
  ring->next = net_ring_after(ring, ring->next);
  csr_write(card, CSR_STATUS, STATUS_SEND_NOW);
  return true;
}

static void receive_one(struct pcnet *card,
                        volatile struct rx_descriptor *descriptor) {
  uint16_t status = descriptor->status;
  uint32_t length = descriptor->frame_length & 0x0FFFU;
  if ((status & DESC_ERROR) ||
      (status & DESC_WHOLE_FRAME) != DESC_WHOLE_FRAME || length < CRC_SIZE) {
    card->net.stats.rx_errors++;
    return;
  }
  struct net_buffer *buffer =
      net_ring_receive(&card->rx, card->rx.next, length - CRC_SIZE);
  if (buffer)
    (void)net_device_receive(&card->net, buffer);
  else
    card->net.stats.rx_dropped++;
}

static void poll(void *context, uint32_t budget) {
  struct pcnet *card = context;
  struct net_ring *ring = &card->rx;
  /* RAP общий для всех, а отправка идёт с другого ядра. Без этой блокировки
   * poll и transmit подменяли друг другу номер регистра. */
  uint64_t flags = spin_lock_irqsave(&card->net.tx_lock);
  uint16_t events = csr_read(card, CSR_STATUS) & STATUS_EVENTS;
  if (events)
    csr_write(card, CSR_STATUS, events);
  /* Карта говорит только "было", а не сколько. Но хоть видно, что теряем. */
  if (events & STATUS_MISSED)
    card->net.stats.rx_dropped++;
  spin_unlock_irqrestore(&card->net.tx_lock, flags);
  while (budget--) {
    volatile struct rx_descriptor *descriptor =
        net_ring_descriptor(ring, ring->next);
    if (descriptor->status & DESC_CARD_OWNS)
      break;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    receive_one(card, descriptor);
    descriptor->address = (uint32_t)net_ring_rx_bus(ring, ring->next);
    descriptor->frame_length = 0;
    descriptor->buffer_length = encode_length(BUFFER_SIZE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    descriptor->status = DESC_CARD_OWNS;
    ring->next = net_ring_after(ring, ring->next);
  }
}

static bool link_up(void *context) {
  struct pcnet *card = context;
  uint64_t flags = spin_lock_irqsave(&card->net.tx_lock);
  uint16_t status = csr_read(card, CSR_STATUS);
  spin_unlock_irqrestore(&card->net.tx_lock, flags);
  return (status & STATUS_RUNNING) == STATUS_RUNNING;
}

static const struct net_device_ops ops = {
    .transmit = transmit,
    .poll = poll,
    .link_up = link_up,
};

static int probe(struct pci_dev *pdev, const struct pci_device_id *id) {
  (void)id;
  struct pcnet *card = dev_alloc(&pdev->dev, sizeof(*card));
  if (!card)
    return -KERR_NOMEM;
  card->dev = &pdev->dev;
  card->dev->dma_bits = 32;
  if (!pci_map_bar(pdev, 0, &card->regs) || !pci_enable_dma(pdev))
    return -KERR_IO;
  if (!reset(card)) {
    dev_err(card->dev, "reset failed");
    return -KERR_TIMEDOUT;
  }
  if (!setup_memory(card))
    return -KERR_NOMEM;
  card->net.ops = &ops;
  card->net.driver_context = card;
  if (!start(card)) {
    dev_err(card->dev, "start timed out");
    csr_write(card, CSR_STATUS, STATUS_STOP);
    return -KERR_TIMEDOUT;
  }
  if (!netdev_register(card->dev, &card->net)) {
    csr_write(card, CSR_STATUS, STATUS_STOP);
    return -KERR_IO;
  }
  return 0;
}

static const struct pci_device_id ids[] = {
    {PCI_DEVICE(0x1022, 0x2000)},
    {PCI_DEVICE(0x1022, 0x2001)},
    {0},
};

static struct pci_driver pcnet = {
    .name = "pcnet",
    .ids = ids,
    .probe = probe,
};
pci_driver_register(pcnet);
