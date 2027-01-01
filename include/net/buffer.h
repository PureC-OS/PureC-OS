// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Сетевой буфер: один пакет на всю дорогу от карты до программы.
 * Раньше каждый уровень копировал кадр к себе, а на отправке все толпились у
 * одного статического массива под одним замком. Теперь данные лежат на месте,
 * а уровни двигают указатель: отправка дописывает заголовок спереди, приём
 * свой заголовок отрезает.
 *
 * Кто освобождает, правило одно на всех:
 *   отправка: отдал буфер вниз и забыл про него, даже если вернулось false;
 *   приём: буфер дали посмотреть. Нужен дольше, бери net_buffer_hold().
 */
#pragma once
#include <kernel/sync/spinlock.h>
#include <stdbool.h>
#include <stdint.h>

/* Сюда влезают Ethernet, IP и TCP со всеми опциями, и ещё остаётся. */
#define NET_BUFFER_HEADROOM 128U

struct net_device;

struct net_buffer {
  struct net_buffer *next; /* место в очереди, одновременно только в одной */
  struct net_device *device;
  uint8_t *data; /* начало того, что видит текущий уровень */
  uint32_t length;
  uint32_t capacity; /* размер storage */
  uint32_t holders;
  uint32_t peer_address; /* от кого датаграмма, заполняет UDP */
  uint16_t peer_port;
  _Alignas(16) uint8_t storage[];
};

/* Пустой буфер: спереди запас под заголовки, сзади не меньше size байт. */
struct net_buffer *net_buffer_alloc(uint32_t size);

/* То же самое, но с копией данных внутри. */
struct net_buffer *net_buffer_from(const void *data, uint32_t length);

void net_buffer_hold(struct net_buffer *buffer);
void net_buffer_release(struct net_buffer *buffer); /* 0 можно */

/* Добавить length байт спереди или сзади и вернуть, куда их писать. Там мусор,
 * заполнить надо всё. 0, если места нет. */
uint8_t *net_buffer_push(struct net_buffer *buffer, uint32_t length);
uint8_t *net_buffer_append(struct net_buffer *buffer, uint32_t length);

/* Отрезать length байт спереди. false, если столько там нет. */
bool net_buffer_pull(struct net_buffer *buffer, uint32_t length);

/* Укоротить до length. Длиннее не сделает. */
void net_buffer_trim(struct net_buffer *buffer, uint32_t length);

/* Добить нулями до length, для карт, которые сами короткий кадр не тянут. */
bool net_buffer_pad(struct net_buffer *buffer, uint32_t length);

/* Адрес данных для карты. */
uint64_t net_buffer_bus(const struct net_buffer *buffer);

/* Сколько памяти пакет держит на самом деле. Считать по length нельзя: сто
 * датаграмм по одному байту весят сильно больше ста байт. */
static inline uint32_t net_buffer_footprint(const struct net_buffer *buffer) {
  return (uint32_t)sizeof(*buffer) + buffer->capacity;
}

/* Очередь владеет тем, что в ней лежит. Обнулённая уже готова к работе. */
struct net_buffer_queue {
  spinlock_t lock;
  struct net_buffer *head;
  struct net_buffer *tail;
  uint32_t footprint;
};

void net_buffer_queue_push(struct net_buffer_queue *queue,
                           struct net_buffer *buffer);
struct net_buffer *net_buffer_queue_pop(struct net_buffer_queue *queue);
void net_buffer_queue_clear(struct net_buffer_queue *queue);
