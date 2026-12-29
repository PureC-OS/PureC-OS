#include "inputdev.h"
#include "../../drivers/interrupts/timer.h"
#include "../../lib/string.h"
#include "../process/signal.h"
#include "../sync/spinlock.h"
#include "../sync/waitqueue.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>
#include <uapi/drivers/input.h>

#define INPUT_RING 512

static spinlock_t input_lock = SPINLOCK_INIT;
static struct wait_queue input_waits = WAIT_QUEUE_INIT;
static struct input_record ring[INPUT_RING];
static uint32_t head;
static uint32_t tail;
static volatile bool opened;
static volatile uint64_t generation;

int32_t inputdev_open(void)
{
  uint64_t flags = spin_lock_irqsave(&input_lock);
  if (opened)
  {
    spin_unlock_irqrestore(&input_lock, flags);
    return -KERR_BUSY;
  }
  opened = true;
  head = tail = 0;
  spin_unlock_irqrestore(&input_lock, flags);
  return 0;
}

void inputdev_release(void)
{
  uint64_t flags = spin_lock_irqsave(&input_lock);
  opened = false;
  head = tail = 0;
  generation++;
  spin_unlock_irqrestore(&input_lock, flags);
  wait_queue_wake_all(&input_waits);
}

bool inputdev_active(void) { return opened; }

void inputdev_push(const struct input_record *record)
{
  if (!opened || !record)
    return;
  uint64_t flags = spin_lock_irqsave(&input_lock);
  uint32_t next = (head + 1) % INPUT_RING;
  if (next == tail)
    tail = (tail + 1) % INPUT_RING;
  ring[head] = *record;
  ring[head].time_ms = (uint32_t)timer_ticks();
  head = next;
  generation++;
  spin_unlock_irqrestore(&input_lock, flags);
  wait_queue_wake_all(&input_waits);
}

int32_t inputdev_read(void *buffer, uint32_t count, bool nonblock)
{
  uint32_t want = count / (uint32_t)sizeof(struct input_record);
  if (!want)
    return -KERR_INVAL;
  if (want > 32)
    want = 32;
  struct input_record local[32];
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    wait_queue_add(&input_waits, &entry);
    uint32_t got = 0;
    uint64_t flags = spin_lock_irqsave(&input_lock);
    while (got < want && tail != head)
    {
      local[got++] = ring[tail];
      tail = (tail + 1) % INPUT_RING;
    }
    spin_unlock_irqrestore(&input_lock, flags);
    int32_t result = 1;
    if (got)
      result = (int32_t)(got * sizeof(struct input_record));
    else if (!opened)
      result = 0;
    else if (nonblock)
      result = -KERR_AGAIN;
    else if (signal_pending_current())
      result = -KERR_INTR;
    else
      (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&input_waits, &entry);
    if (result == 1)
      continue;
    if (got)
      memcpy(buffer, local, got * sizeof(struct input_record));
    return result;
  }
}

int32_t inputdev_poll(void)
{
  uint64_t flags = spin_lock_irqsave(&input_lock);
  bool ready = head != tail;
  spin_unlock_irqrestore(&input_lock, flags);
  return ready ? KPOLLIN : 0;
}

uint64_t inputdev_generation(void) { return generation; }

void inputdev_poll_register(struct wait_set *set)
{
  wait_set_add(set, &input_waits);
}
