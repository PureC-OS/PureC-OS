#include "pipe.h"
#include "../../lib/string.h"
#include "../../mm/pmm.h"
#include "../process/signal.h"
#include "../sync/mutex.h"
#include "../sync/waitqueue.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>

#define PIPE_MAX 4096
#define PIPE_PAGES 4
#define PIPE_CAPACITY (PIPE_PAGES * 4096U)

struct pipe
{
  bool used;
  uint8_t *buffer;
  uint64_t phys;
  uint32_t head;
  uint32_t count;
  uint32_t readers;
  uint32_t writers;
};

static mutex_t pipe_mutex;
static struct pipe pipes[PIPE_MAX];
static struct wait_queue pipe_waits[PIPE_MAX];

static void pipe_wake(int32_t id)
{
  wait_queue_wake_all(&pipe_waits[id]);
}

static struct pipe *pipe_get(int32_t id)
{
  if (id < 0 || id >= PIPE_MAX || !pipes[id].used)
    return 0;
  return &pipes[id];
}

int32_t pipe_create(int32_t *id)
{
  mutex_lock(&pipe_mutex);
  for (int32_t i = 0; i < PIPE_MAX; i++)
  {
    if (pipes[i].used)
      continue;
    uint64_t phys = pmm_allocate_contiguous(PIPE_PAGES);
    if (!phys)
    {
      mutex_unlock(&pipe_mutex);
      return -KERR_NOMEM;
    }
    memset(&pipes[i], 0, sizeof(pipes[i]));
    pipes[i].used = true;
    pipes[i].phys = phys;
    pipes[i].buffer = (uint8_t *)pmm_physical_to_virtual(phys);
    pipes[i].readers = 1;
    pipes[i].writers = 1;
    *id = i;
    mutex_unlock(&pipe_mutex);
    return 0;
  }
  mutex_unlock(&pipe_mutex);
  return -KERR_NFILE;
}

void pipe_ref(int32_t id, bool write_end)
{
  mutex_lock(&pipe_mutex);
  struct pipe *pipe = pipe_get(id);
  if (pipe)
  {
    if (write_end)
      pipe->writers++;
    else
      pipe->readers++;
  }
  mutex_unlock(&pipe_mutex);
}

void pipe_release(int32_t id, bool write_end)
{
  mutex_lock(&pipe_mutex);
  struct pipe *pipe = pipe_get(id);
  if (pipe)
  {
    if (write_end && pipe->writers)
      pipe->writers--;
    else if (!write_end && pipe->readers)
      pipe->readers--;
    if (!pipe->readers && !pipe->writers)
    {
      pmm_free_contiguous(pipe->phys, PIPE_PAGES);
      memset(pipe, 0, sizeof(*pipe));
    }
    pipe_wake(id);
  }
  mutex_unlock(&pipe_mutex);
}

int32_t pipe_read(int32_t id, void *buffer, uint32_t count, bool nonblock)
{
  if (!count)
    return 0;
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    mutex_lock(&pipe_mutex);
    struct pipe *pipe = pipe_get(id);
    if (!pipe)
    {
      mutex_unlock(&pipe_mutex);
      return -KERR_BADF;
    }
    if (pipe->count)
    {
      uint32_t amount = count < pipe->count ? count : pipe->count;
      uint8_t *out = (uint8_t *)buffer;
      for (uint32_t i = 0; i < amount; i++)
        out[i] = pipe->buffer[(pipe->head + i) % PIPE_CAPACITY];
      pipe->head = (pipe->head + amount) % PIPE_CAPACITY;
      pipe->count -= amount;
      pipe_wake(id);
      mutex_unlock(&pipe_mutex);
      return (int32_t)amount;
    }
    if (!pipe->writers)
    {
      mutex_unlock(&pipe_mutex);
      return 0;
    }
    if (nonblock)
    {
      mutex_unlock(&pipe_mutex);
      return -KERR_AGAIN;
    }
    if (signal_pending_current())
    {
      mutex_unlock(&pipe_mutex);
      return -KERR_INTR;
    }
    wait_queue_add(&pipe_waits[id], &entry);
    mutex_unlock(&pipe_mutex);
    (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&pipe_waits[id], &entry);
  }
}

int32_t pipe_write(int32_t id, const void *buffer, uint32_t count,
                   bool nonblock)
{
  const uint8_t *in = (const uint8_t *)buffer;
  uint32_t written = 0;
  while (written < count)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    mutex_lock(&pipe_mutex);
    struct pipe *pipe = pipe_get(id);
    if (!pipe)
    {
      mutex_unlock(&pipe_mutex);
      return written ? (int32_t)written : -KERR_BADF;
    }
    if (!pipe->readers)
    {
      mutex_unlock(&pipe_mutex);
      signal_raise_current(SIGPIPE);
      return written ? (int32_t)written : -KERR_PIPE;
    }
    uint32_t space = PIPE_CAPACITY - pipe->count;
    if (space)
    {
      uint32_t amount = (count - written) < space ? (count - written) : space;
      for (uint32_t i = 0; i < amount; i++)
        pipe->buffer[(pipe->head + pipe->count + i) % PIPE_CAPACITY] =
            in[written + i];
      pipe->count += amount;
      written += amount;
      pipe_wake(id);
      mutex_unlock(&pipe_mutex);
      continue;
    }
    if (nonblock)
    {
      mutex_unlock(&pipe_mutex);
      return written ? (int32_t)written : -KERR_AGAIN;
    }
    if (signal_pending_current())
    {
      mutex_unlock(&pipe_mutex);
      return written ? (int32_t)written : -KERR_INTR;
    }
    wait_queue_add(&pipe_waits[id], &entry);
    mutex_unlock(&pipe_mutex);
    (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&pipe_waits[id], &entry);
  }
  return (int32_t)written;
}

void pipe_poll_register(int32_t id, struct wait_set *set)
{
  if (id >= 0 && id < PIPE_MAX)
    wait_set_add(set, &pipe_waits[id]);
}

int32_t pipe_poll(int32_t id, bool write_end)
{
  int32_t revents = 0;
  mutex_lock(&pipe_mutex);
  struct pipe *pipe = pipe_get(id);
  if (!pipe)
  {
    revents = KPOLLNVAL;
  }
  else if (write_end)
  {
    if (pipe->count < PIPE_CAPACITY)
      revents |= KPOLLOUT;
    if (!pipe->readers)
      revents |= KPOLLERR;
  }
  else
  {
    if (pipe->count)
      revents |= KPOLLIN;
    if (!pipe->writers)
      revents |= KPOLLHUP;
  }
  mutex_unlock(&pipe_mutex);
  return revents;
}

uint64_t pipe_generation(int32_t id)
{
  mutex_lock(&pipe_mutex);
  struct pipe *pipe = pipe_get(id);
  uint64_t value = pipe ? wait_queue_wakes(&pipe_waits[id]) : 0;
  mutex_unlock(&pipe_mutex);
  return value;
}

int32_t pipe_pending(int32_t id)
{
  mutex_lock(&pipe_mutex);
  struct pipe *pipe = pipe_get(id);
  int32_t value = pipe ? (int32_t)pipe->count : -KERR_BADF;
  mutex_unlock(&pipe_mutex);
  return value;
}
