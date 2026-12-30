#include "flock.h"
#include "../../fs/vfs/vfs_path.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include "../process/ofd.h"
#include "../process/signal.h"
#include "../sync/mutex.h"
#include "../sync/waitqueue.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>

struct file_lock
{
  struct file_lock *next;
  int32_t ofd;
  bool exclusive;
  char *path;
};

static mutex_t lock_mutex;
static struct file_lock *locks;
static struct wait_queue lock_waits = WAIT_QUEUE_INIT;

static struct file_lock *lock_find(int32_t ofd)
{
  struct file_lock *lock = locks;
  while (lock && lock->ofd != ofd)
    lock = lock->next;
  return lock;
}

static bool lock_drop(int32_t ofd)
{
  for (struct file_lock **link = &locks; *link; link = &(*link)->next)
  {
    struct file_lock *lock = *link;
    if (lock->ofd != ofd)
      continue;
    *link = lock->next;
    kfree(lock->path);
    kfree(lock);
    return true;
  }
  return false;
}

static bool lock_conflicts(int32_t ofd, const char *path, bool exclusive)
{
  for (struct file_lock *lock = locks; lock; lock = lock->next)
    if (lock->ofd != ofd && (exclusive || lock->exclusive) &&
        strcmp(lock->path, path) == 0)
      return true;
  return false;
}

static int32_t lock_store(int32_t ofd, const char *path, bool exclusive)
{
  struct file_lock *lock = lock_find(ofd);
  if (lock)
  {
    lock->exclusive = exclusive;
    return 0;
  }
  lock = (struct file_lock *)kzalloc(sizeof(*lock));
  char *copy = kstrdup(path);
  if (!lock || !copy)
  {
    kfree(lock);
    kfree(copy);
    return -KERR_NOMEM;
  }
  lock->ofd = ofd;
  lock->exclusive = exclusive;
  lock->path = copy;
  lock->next = locks;
  locks = lock;
  return 0;
}

void flock_release(int32_t ofd)
{
  if (!__atomic_load_n(&locks, __ATOMIC_ACQUIRE))
    return;
  mutex_lock(&lock_mutex);
  bool dropped = lock_drop(ofd);
  mutex_unlock(&lock_mutex);
  if (dropped)
    wait_queue_wake_all(&lock_waits);
}

int32_t flock_apply(int32_t ofd, int32_t operation)
{
  int32_t kind = operation & ~KLOCK_NB;
  if (kind != KLOCK_SH && kind != KLOCK_EX && kind != KLOCK_UN)
    return -KERR_INVAL;
  if (kind == KLOCK_UN)
  {
    flock_release(ofd);
    return 0;
  }
  bool exclusive = kind == KLOCK_EX;
  char *path = (char *)kmalloc(VFS_PATH_MAX);
  if (!path)
    return -KERR_NOMEM;
  int32_t result = ofd_path(ofd, path, VFS_PATH_MAX);
  if (result < 0)
  {
    kfree(path);
    return result;
  }
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    mutex_lock(&lock_mutex);
    if (!lock_conflicts(ofd, path, exclusive))
    {
      result = lock_store(ofd, path, exclusive);
      mutex_unlock(&lock_mutex);
      if (!exclusive)
        wait_queue_wake_all(&lock_waits);
      break;
    }
    if ((operation & KLOCK_NB) || signal_pending_current())
    {
      mutex_unlock(&lock_mutex);
      result = (operation & KLOCK_NB) ? -KERR_AGAIN : -KERR_INTR;
      break;
    }
    bool dropped = lock_drop(ofd);
    wait_queue_add(&lock_waits, &entry);
    mutex_unlock(&lock_mutex);
    if (dropped)
      wait_queue_wake_all(&lock_waits);
    (void)wait_entry_block(&entry, WAIT_FOREVER);
    wait_queue_remove(&lock_waits, &entry);
  }
  kfree(path);
  return result;
}
