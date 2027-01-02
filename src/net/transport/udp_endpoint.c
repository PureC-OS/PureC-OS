#include "udp_endpoint.h"
#include <net/netdev.h>
#include "../network/ipv4.h"
#include "../../drivers/interrupts/timer.h"
#include "../../kernel/process/scheduler.h"
#include "../../kernel/process/signal.h"
#include "../../kernel/sync/spinlock.h"
#include "../../kernel/sync/waitqueue.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>
#include "../../lib/string.h"

#define UDPE_MAX 128
/* Сколько памяти может занять очередь одного сокета. Программа не читает, а ей
 * всё шлют и шлют: без предела любой сосед по сети съест всю память. */
#define UDPE_QUEUE_BYTES (256U * 1024U)
#define UDPE_EPHEMERAL_FIRST 49152U
#define UDPE_EPHEMERAL_LAST 65535U
#define UDPE_SEND_TIMEOUT_MS 1500U

struct udpe {
  bool used;
  bool bound;
  bool connected;
  bool broadcast;
  bool reuse;
  uint32_t local_address;
  uint16_t local_port;
  uint32_t peer_address;
  uint16_t peer_port;
  struct net_device *device;
  struct net_buffer_queue queue;
  uint32_t dropped;
};

static spinlock_t udpe_lock = SPINLOCK_INIT;
static struct udpe table[UDPE_MAX];
static struct wait_queue udpe_waits[UDPE_MAX];
static uint16_t next_ephemeral = UDPE_EPHEMERAL_FIRST;

static struct udpe *get(int32_t id)
{
  if (id < 0 || id >= UDPE_MAX || !table[id].used)
    return 0;
  return &table[id];
}

int32_t udpe_create(void)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  for (int32_t i = 0; i < UDPE_MAX; i++)
  {
    if (table[i].used)
      continue;
    memset(&table[i], 0, sizeof(table[i]));
    table[i].used = true;
    spin_unlock_irqrestore(&udpe_lock, flags);
    return i;
  }
  spin_unlock_irqrestore(&udpe_lock, flags);
  return -KERR_NFILE;
}

void udpe_release(int32_t id)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  if (e)
  {
    net_buffer_queue_clear(&e->queue);
    memset(e, 0, sizeof(*e));
    wait_queue_wake_all(&udpe_waits[id]);
  }
  spin_unlock_irqrestore(&udpe_lock, flags);
}

static bool port_taken_locked(uint16_t port, uint32_t address, bool reuse,
                              int32_t self)
{
  for (int32_t i = 0; i < UDPE_MAX; i++)
  {
    if (i == self || !table[i].used || !table[i].bound ||
        table[i].local_port != port)
      continue;
    if (reuse && table[i].reuse)
      continue;
    if (table[i].local_address && address &&
        table[i].local_address != address)
      continue;
    return true;
  }
  return false;
}

bool udpe_port_in_use(uint16_t port)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  bool taken = port_taken_locked(port, 0, false, -1);
  spin_unlock_irqrestore(&udpe_lock, flags);
  return taken;
}

static int32_t bind_locked(struct udpe *e, int32_t id, uint32_t address,
                           uint16_t port)
{
  if (e->bound)
    return -KERR_INVAL;
  if (!port)
  {
    for (uint32_t tries = 0; tries <= UDPE_EPHEMERAL_LAST - UDPE_EPHEMERAL_FIRST;
         tries++)
    {
      uint16_t candidate = next_ephemeral;
      next_ephemeral = candidate >= UDPE_EPHEMERAL_LAST
                           ? (uint16_t)UDPE_EPHEMERAL_FIRST
                           : (uint16_t)(candidate + 1);
      if (!port_taken_locked(candidate, address, false, id) &&
          !udp_port_bound(candidate))
      {
        port = candidate;
        break;
      }
    }
    if (!port)
      return -KERR_ADDRINUSE;
  }
  else if (port_taken_locked(port, address, e->reuse, id) ||
           udp_port_bound(port))
    return -KERR_ADDRINUSE;
  e->local_address = address;
  e->local_port = port;
  e->bound = true;
  return 0;
}

int32_t udpe_bind(int32_t id, uint32_t address, uint16_t port, bool reuse)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  int32_t status = -KERR_BADF;
  if (e)
  {
    e->reuse = reuse;
    status = bind_locked(e, id, address, port);
  }
  spin_unlock_irqrestore(&udpe_lock, flags);
  return status;
}

int32_t udpe_connect(int32_t id, uint32_t address, uint16_t port)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  int32_t status = -KERR_BADF;
  if (e)
  {
    status = 0;
    if (!address && !port)
      e->connected = false;
    else
    {
      if (!e->bound)
        status = bind_locked(e, id, 0, 0);
      if (status == 0)
      {
        e->peer_address = address;
        e->peer_port = port;
        e->connected = true;
      }
    }
  }
  spin_unlock_irqrestore(&udpe_lock, flags);
  return status;
}

int32_t udpe_set_broadcast(int32_t id, bool enabled)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  if (e)
    e->broadcast = enabled;
  spin_unlock_irqrestore(&udpe_lock, flags);
  return e ? 0 : -KERR_BADF;
}

int32_t udpe_bind_device(int32_t id, const char *name)
{
  struct net_device *found = 0;
  if (name && name[0])
  {
    for (uint32_t i = 0; i < net_device_count(); i++)
    {
      struct net_device *d = net_device_get(i);
      if (d && strcmp(d->name, name) == 0)
        found = d;
    }
    if (!found)
      return -KERR_NODEV;
  }
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  if (e)
    e->device = found;
  spin_unlock_irqrestore(&udpe_lock, flags);
  return e ? 0 : -KERR_BADF;
}

bool udpe_info(int32_t id, struct udpe_info *out)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  if (e)
  {
    memset(out, 0, sizeof(*out));
    out->bound = e->bound;
    out->connected = e->connected;
    out->broadcast = e->broadcast;
    out->reuse = e->reuse;
    out->local_address = e->local_address;
    out->local_port = e->local_port;
    out->peer_address = e->peer_address;
    out->peer_port = e->peer_port;
    out->dropped = e->dropped;
    for (const struct net_buffer *b = e->queue.head; b; b = b->next)
      out->queued_bytes += b->length;
    if (e->device)
      strncpy(out->device, e->device->name, sizeof(out->device) - 1);
  }
  spin_unlock_irqrestore(&udpe_lock, flags);
  return e != 0;
}

int32_t udpe_name(int32_t id, bool peer, uint32_t *address, uint16_t *port)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  int32_t status = -KERR_BADF;
  if (e)
  {
    if (peer)
    {
      status = e->connected ? 0 : -KERR_NOTCONN;
      *address = e->peer_address;
      *port = e->peer_port;
    }
    else
    {
      status = 0;
      *address = e->local_address;
      *port = e->local_port;
    }
  }
  spin_unlock_irqrestore(&udpe_lock, flags);
  return status;
}

static bool loopback(uint32_t address) { return (address >> 24) == 127; }

static bool enqueue_locked(struct udpe *e, struct net_buffer *buffer)
{
  if (e->queue.footprint >= UDPE_QUEUE_BYTES)
  {
    e->dropped++;
    return false;
  }
  net_buffer_queue_push(&e->queue, buffer);
  return true;
}

static bool accepts(const struct udpe *e, const struct udp_datagram *d)
{
  if (!e->used || !e->bound || e->local_port != d->destination_port)
    return false;
  if (e->device && d->device && e->device != d->device)
    return false;
  if (e->local_address && e->local_address != d->destination_address &&
      d->destination_address != IPV4_BROADCAST &&
      !(loopback(e->local_address) && loopback(d->destination_address)))
    return false;
  if (e->connected &&
      (e->peer_address != d->source_address || e->peer_port != d->source_port))
    return false;
  return true;
}

/* Буфер умеет лежать только в одной очереди. Первый сокет получает его самого,
 * остальным (broadcast, один порт на двоих) достаются копии. */
static struct net_buffer *share(const struct udp_datagram *d, bool taken)
{
  struct net_buffer *buffer = d->buffer;
  if (taken)
    buffer = net_buffer_from(d->payload, d->payload_length);
  else
    net_buffer_hold(buffer);
  if (buffer)
  {
    buffer->peer_address = d->source_address;
    buffer->peer_port = d->source_port;
  }
  return buffer;
}

bool udpe_deliver(const struct udp_datagram *datagram)
{
  bool delivered = false, taken = false;
  bool multicast = datagram->destination_address == IPV4_BROADCAST;
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  for (int32_t i = 0; i < UDPE_MAX; i++)
  {
    if (!accepts(&table[i], datagram))
      continue;
    struct net_buffer *buffer = share(datagram, taken);
    if (buffer && enqueue_locked(&table[i], buffer))
    {
      taken = true;
      wait_queue_wake_all(&udpe_waits[i]);
    }
    else
      net_buffer_release(buffer);
    delivered = true;
    if (!multicast && !table[i].reuse)
      break;
  }
  spin_unlock_irqrestore(&udpe_lock, flags);
  return delivered;
}

static struct net_device *route(struct net_device *bound, uint32_t destination,
                                uint32_t *source)
{
  struct ipv4_interface_config config;
  if (bound)
  {
    *source = ipv4_get_config(bound, &config) && config.configured
                  ? config.address
                  : 0;
    return bound;
  }
  struct net_device *fallback = 0;
  for (uint32_t i = 0; i < net_device_count(); i++)
  {
    struct net_device *d = net_device_get(i);
    if (!d || !ipv4_get_config(d, &config) || !config.configured)
      continue;
    if ((destination & config.netmask) == (config.address & config.netmask))
    {
      *source = config.address;
      return d;
    }
    if (!fallback && config.gateway)
      fallback = d;
  }
  struct net_device *d = fallback ? fallback : net_device_default();
  *source = d && ipv4_get_config(d, &config) && config.configured
                ? config.address
                : 0;
  return d;
}

int32_t udpe_sendto(int32_t id, const void *buffer, uint32_t length,
                    bool has_target, uint32_t address, uint16_t port)
{
  if (length > UDP_PAYLOAD_MAX_LENGTH)
    return -KERR_MSGSIZE;
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  if (!e)
  {
    spin_unlock_irqrestore(&udpe_lock, flags);
    return -KERR_BADF;
  }
  if (!has_target)
  {
    if (!e->connected)
    {
      spin_unlock_irqrestore(&udpe_lock, flags);
      return -KERR_DESTADDRREQ;
    }
    address = e->peer_address;
    port = e->peer_port;
  }
  if (!port)
  {
    spin_unlock_irqrestore(&udpe_lock, flags);
    return -KERR_INVAL;
  }
  if (address == IPV4_BROADCAST && !e->broadcast)
  {
    spin_unlock_irqrestore(&udpe_lock, flags);
    return -KERR_ACCES;
  }
  if (!e->bound)
  {
    int32_t status = bind_locked(e, id, 0, 0);
    if (status < 0)
    {
      spin_unlock_irqrestore(&udpe_lock, flags);
      return status;
    }
  }
  uint16_t source_port = e->local_port;
  uint32_t bound_address = e->local_address;
  struct net_device *bound_device = e->device;
  spin_unlock_irqrestore(&udpe_lock, flags);

  if (loopback(address))
  {
    struct net_buffer *packet = net_buffer_from(buffer, length);
    if (!packet)
      return -KERR_NOBUFS;
    struct udp_datagram d = {
        .buffer = packet,
        .device = 0,
        .source_address = UDPE_LOOPBACK_ADDRESS,
        .destination_address = address,
        .source_port = source_port,
        .destination_port = port,
        .payload = packet->data,
        .payload_length = (uint16_t)length};
    udpe_deliver(&d);
    net_buffer_release(packet);
    return (int32_t)length;
  }

  uint32_t source = 0;
  struct net_device *device = route(bound_device, address, &source);
  if (!device)
    return -KERR_NETUNREACH;
  if (bound_address && !loopback(bound_address))
    source = bound_address;
  if (!source && address != IPV4_BROADCAST)
    return -KERR_NETUNREACH;
  uint64_t deadline = timer_ticks() + UDPE_SEND_TIMEOUT_MS;
  for (;;)
  {
    enum ipv4_send_result result =
        udp_send_from(device, source, address, source_port, port,
                      buffer, (uint16_t)length);
    if (result == IPV4_SEND_OK)
      return (int32_t)length;
    if (timer_ticks() >= deadline)
      return result == IPV4_SEND_WAITING_ARP ? -KERR_HOSTUNREACH : -KERR_IO;
    if (signal_pending_current())
      return -KERR_INTR;
    scheduler_sleep(result == IPV4_SEND_WAITING_ARP ? 10 : 1);
  }
}

int32_t udpe_recvfrom(int32_t id, void *buffer, uint32_t length, bool nonblock,
                      uint32_t timeout_ms, bool peek, uint32_t *address,
                      uint16_t *port)
{
  uint64_t deadline = timeout_ms ? timer_ticks() + timeout_ms : 0;
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    uint64_t flags = spin_lock_irqsave(&udpe_lock);
    struct udpe *e = get(id);
    if (!e)
    {
      spin_unlock_irqrestore(&udpe_lock, flags);
      return -KERR_BADF;
    }
    struct net_buffer *packet =
        peek ? e->queue.head : net_buffer_queue_pop(&e->queue);
    if (packet)
    {
      if (peek)
        net_buffer_hold(packet);
      spin_unlock_irqrestore(&udpe_lock, flags);
      uint32_t copy = packet->length < length ? packet->length : length;
      memcpy(buffer, packet->data, copy);
      if (address)
        *address = packet->peer_address;
      if (port)
        *port = packet->peer_port;
      net_buffer_release(packet);
      return (int32_t)copy;
    }
    if (nonblock || (deadline && timer_ticks() >= deadline))
    {
      spin_unlock_irqrestore(&udpe_lock, flags);
      return -KERR_AGAIN;
    }
    if (signal_pending_current())
    {
      spin_unlock_irqrestore(&udpe_lock, flags);
      return -KERR_INTR;
    }
    wait_queue_add(&udpe_waits[id], &entry);
    spin_unlock_irqrestore(&udpe_lock, flags);
    (void)wait_entry_block(&entry, deadline ? deadline : WAIT_FOREVER);
    wait_queue_remove(&udpe_waits[id], &entry);
  }
}

struct wait_queue *udpe_wait_queue(int32_t id)
{
  return id >= 0 && id < UDPE_MAX ? &udpe_waits[id] : 0;
}

int32_t udpe_poll(int32_t id)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  int32_t out = e ? KPOLLOUT : KPOLLNVAL;
  if (e && e->queue.head)
    out |= KPOLLIN;
  spin_unlock_irqrestore(&udpe_lock, flags);
  return out;
}

int32_t udpe_pending(int32_t id)
{
  uint64_t flags = spin_lock_irqsave(&udpe_lock);
  struct udpe *e = get(id);
  int32_t value = !e ? -KERR_BADF : e->queue.head ? (int32_t)e->queue.head->length : 0;
  spin_unlock_irqrestore(&udpe_lock, flags);
  return value;
}
