#include "../ipc/inputdev.h"
#include "../ipc/pty.h"
#include <drivers/chardev.h>
#include "ofd.h"
#include "../../drivers/display/gop/include/gop.h"
#include "../../drivers/serial/serial.h"
#include "../tty/tty.h"
#include "../tty/vtcon.h"
#include "scheduler.h"
#include "../../fs/vfs/vfs.h"
#include "../../lib/string.h"
#include "../ipc/evfd.h"
#include "../ipc/flock.h"
#include "../ipc/pipe.h"
#include "../ipc/unix.h"
#include "../../mm/shm.h"
#include "../../net/api/socket.h"
#include "../sync/mutex.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include <kernel/syscall/syscall.h>

#define OFD_MAX 16384
#define OFD_CONSOLE_COUNT 3
#define OFD_O_ACCMODE 03U
#define OFD_O_WRONLY 01U
#define OFD_O_RDONLY 00U
#define OFD_O_APPEND 02000U
#define OFD_O_NONBLOCK 04000U

struct ofd
{
  uint8_t kind;
  bool write_end;
  uint32_t flags;
  uint32_t refs;
  int32_t object;
};

static mutex_t ofd_mutex;
static struct ofd table[OFD_MAX];
static bool initialized;

int32_t kerr_from_vfs(int32_t code)
{
  switch (code)
  {
  case FS_ERROR_NOT_FOUND:
    return -KERR_NOENT;
  case FS_ERROR_EXISTS:
    return -KERR_EXIST;
  case FS_ERROR_INVALID:
    return -KERR_INVAL;
  case FS_ERROR_NO_SPACE:
    return -KERR_NFILE;
  case FS_ERROR_NOT_DIR:
    return -KERR_NOTDIR;
  case FS_ERROR_DENIED:
  case FS_ERROR_READ_ONLY:
    return -KERR_ACCES;
  case FS_ERROR_UNSUPPORTED:
    return -KERR_BADF;
  case FS_ERROR_LOOP:
    return -KERR_LOOP;
  default:
    return -KERR_IO;
  }
}

void ofd_init(void)
{
  mutex_lock(&ofd_mutex);
  if (!initialized)
  {
    initialized = true;
    table[0] = (struct ofd){OFD_CONSOLE_IN, false, 0, UINT32_MAX / 2, -1};
    table[1] = (struct ofd){OFD_CONSOLE_OUT, false, 1, UINT32_MAX / 2, -1};
    table[2] = (struct ofd){OFD_CONSOLE_OUT, false, 1, UINT32_MAX / 2, -1};
  }
  mutex_unlock(&ofd_mutex);
}

static bool valid(int32_t index)
{
  return index >= 0 && index < OFD_MAX && table[index].kind != OFD_FREE;
}

static int32_t allocate(uint8_t kind, uint32_t flags, int32_t object,
                        bool write_end)
{
  ofd_init();
  mutex_lock(&ofd_mutex);
  for (int32_t i = OFD_CONSOLE_COUNT; i < OFD_MAX; i++)
  {
    if (table[i].kind != OFD_FREE)
      continue;
    table[i] = (struct ofd){kind, write_end, flags, 1, object};
    mutex_unlock(&ofd_mutex);
    return i;
  }
  mutex_unlock(&ofd_mutex);
  return -KERR_NFILE;
}

int32_t ofd_create_file(int32_t handle, uint32_t flags)
{
  return allocate(OFD_FILE, flags & OFD_STATUS_MASK, handle, false);
}

int32_t ofd_create_pipe(int32_t pipe_id, bool write_end)
{
  return allocate(OFD_PIPE, write_end ? OFD_O_WRONLY : OFD_O_RDONLY, pipe_id,
                  write_end);
}

static bool snapshot(int32_t index, struct ofd *out);

int32_t ofd_create_input(void)
{
  return allocate(OFD_INPUT, 0U, 0, false);
}

int32_t ofd_create_device(int32_t device_id, uint32_t flags)
{
  return allocate(OFD_DEVICE, flags & OFD_STATUS_MASK, device_id, false);
}

int32_t ofd_device_hold(int32_t index)
{
  int32_t device = -1;
  mutex_lock(&ofd_mutex);
  if (valid(index) && table[index].kind == OFD_DEVICE)
  {
    device = table[index].object;
    table[index].refs++;
  }
  mutex_unlock(&ofd_mutex);
  return device;
}

int32_t ofd_create_pty(int32_t pty_id, bool master)
{
  return allocate(OFD_PTY, 02U, pty_id, master);
}

bool ofd_pty_info(int32_t index, int32_t *pty_id, bool *master)
{
  struct ofd o;
  if (!snapshot(index, &o) || o.kind != OFD_PTY)
    return false;
  *pty_id = o.object;
  *master = o.write_end;
  return true;
}

int32_t ofd_create_socket(int32_t sock_id, uint32_t flags)
{
  return allocate(OFD_SOCKET, flags & OFD_O_NONBLOCK, sock_id, false);
}

int32_t ofd_create_event(int32_t event_id, uint32_t flags)
{
  return allocate(OFD_EVENT, flags & OFD_O_NONBLOCK, event_id, false);
}

int32_t ofd_create_unix(int32_t unix_id, uint32_t flags)
{
  return allocate(OFD_UNIX, flags & OFD_O_NONBLOCK, unix_id, false);
}

int32_t ofd_create_shm(int32_t shm_id, uint32_t flags)
{
  return allocate(OFD_SHM, flags & OFD_O_NONBLOCK, shm_id, false);
}

void ofd_ref(int32_t index)
{
  mutex_lock(&ofd_mutex);
  if (valid(index) && index >= OFD_CONSOLE_COUNT && table[index].refs < UINT32_MAX)
    table[index].refs++;
  mutex_unlock(&ofd_mutex);
}

void ofd_release(int32_t index)
{
  struct ofd dropped = {0};
  mutex_lock(&ofd_mutex);
  if (valid(index) && index >= OFD_CONSOLE_COUNT)
  {
    if (--table[index].refs == 0)
    {
      dropped = table[index];
      if (dropped.kind == OFD_FILE)
        flock_release(index);
      table[index].kind = OFD_FREE;
    }
  }
  mutex_unlock(&ofd_mutex);
  if (dropped.kind == OFD_FILE)
    (void)vfs_close(dropped.object);
  else if (dropped.kind == OFD_PIPE)
    pipe_release(dropped.object, dropped.write_end);
  else if (dropped.kind == OFD_SOCKET)
    sock_release(dropped.object);
  else if (dropped.kind == OFD_EVENT)
    evfd_release(dropped.object);
  else if (dropped.kind == OFD_UNIX)
    unix_release(dropped.object);
  else if (dropped.kind == OFD_SHM)
    shm_unref(dropped.object);
  else if (dropped.kind == OFD_PTY)
    pty_release(dropped.object, dropped.write_end);
  else if (dropped.kind == OFD_INPUT)
    inputdev_release();
  else if (dropped.kind == OFD_DEVICE)
    chardev_release(dropped.object);
}

static bool snapshot(int32_t index, struct ofd *out)
{
  mutex_lock(&ofd_mutex);
  bool ok = valid(index);
  if (ok)
    *out = table[index];
  mutex_unlock(&ofd_mutex);
  return ok;
}

int32_t ofd_vfs_handle(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o) || o.kind != OFD_FILE)
    return -1;
  return o.object;
}

int32_t ofd_kind_of(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return -1;
  if (o.kind == OFD_CONSOLE_IN || o.kind == OFD_CONSOLE_OUT)
    return FD_KIND_CONSOLE;
  if (o.kind == OFD_SOCKET || o.kind == OFD_UNIX)
    return FD_KIND_SOCKET;
  if (o.kind == OFD_EVENT)
    return FD_KIND_EVENT;
  if (o.kind == OFD_PTY)
    return FD_KIND_PTY;
  if (o.kind == OFD_INPUT)
    return FD_KIND_INPUT;
  if (o.kind == OFD_DEVICE)
    return FD_KIND_DEVICE;
  return o.kind == OFD_PIPE ? FD_KIND_PIPE : FD_KIND_FILE;
}

int32_t ofd_event_id(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o) || o.kind != OFD_EVENT)
    return -1;
  return o.object;
}

int32_t ofd_unix_id(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o) || o.kind != OFD_UNIX)
    return -1;
  return o.object;
}

int32_t ofd_shm_id(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o) || o.kind != OFD_SHM)
    return -1;
  return o.object;
}

int32_t ofd_socket_id(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o) || o.kind != OFD_SOCKET)
    return -1;
  return o.object;
}

bool ofd_nonblocking(int32_t index)
{
  struct ofd o;
  return snapshot(index, &o) && (o.flags & OFD_O_NONBLOCK) != 0;
}

static void console_write(const char *text, uint32_t count)
{
  for (uint32_t i = 0; i < count; i++)
    serial_putc(text[i]);
  if (vtcon_ready())
  {
    if (scheduler_is_running())
      vtcon_console_write(text, count);
    return;
  }
  for (uint32_t i = 0; i < count; i++)
    gop_putc(text[i]);
}

int32_t ofd_read(int32_t index, void *buffer, uint32_t count)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return -KERR_BADF;
  switch (o.kind)
  {
  case OFD_CONSOLE_IN:
    return -KERR_CONSOLE;
  case OFD_PTY:
    return pty_read(o.object, o.write_end, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
  case OFD_INPUT:
    return inputdev_read(buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
  case OFD_DEVICE:
  {
    int32_t device = ofd_device_hold(index);
    if (device < 0)
      return -KERR_BADF;
    int32_t result = chardev_read(device, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
    ofd_release(index);
    return result;
  }
  case OFD_PIPE:
    if (o.write_end)
      return -KERR_BADF;
    return pipe_read(o.object, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
  case OFD_SOCKET:
    return sock_read(o.object, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0, 0);
  case OFD_EVENT:
    return evfd_read(o.object, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
  case OFD_UNIX:
  {
    struct unix_iov iov = {(uint64_t)(uintptr_t)buffer, count};
    return unix_recv(o.object, &iov, 1, 0, 0, 0, 0,
                     (o.flags & OFD_O_NONBLOCK) != 0, 0);
  }
  case OFD_FILE:
  {
    if ((o.flags & OFD_O_ACCMODE) == OFD_O_WRONLY)
      return -KERR_BADF;
    if (!filesystem_syscall_acquire())
      return -KERR_AGAIN;
    int32_t result = vfs_read(o.object, buffer, count);
    filesystem_syscall_unlock();
    return result < 0 ? kerr_from_vfs(result) : result;
  }
  default:
    return -KERR_BADF;
  }
}

int32_t ofd_write(int32_t index, const void *buffer, uint32_t count)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return -KERR_BADF;
  switch (o.kind)
  {
  case OFD_CONSOLE_OUT:
    console_write((const char *)buffer, count);
    return (int32_t)count;
  case OFD_PTY:
    return pty_write(o.object, o.write_end, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
  case OFD_PIPE:
    if (!o.write_end)
      return -KERR_BADF;
    return pipe_write(o.object, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
  case OFD_SOCKET:
    return sock_write(o.object, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0, 0);
  case OFD_EVENT:
    return evfd_write(o.object, buffer, count, (o.flags & OFD_O_NONBLOCK) != 0);
  case OFD_UNIX:
  {
    struct unix_iov iov = {(uint64_t)(uintptr_t)buffer, count};
    return unix_send(o.object, &iov, 1, 0, 0, (o.flags & OFD_O_NONBLOCK) != 0, 0);
  }
  case OFD_FILE:
  {
    if ((o.flags & OFD_O_ACCMODE) == OFD_O_RDONLY)
      return -KERR_BADF;
    if (!filesystem_syscall_acquire())
      return -KERR_AGAIN;
    int32_t result = vfs_write(o.object, buffer, count);
    filesystem_syscall_unlock();
    return result < 0 ? kerr_from_vfs(result) : result;
  }
  default:
    return -KERR_BADF;
  }
}

int64_t ofd_seek(int32_t index, int64_t offset, uint32_t whence)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return -KERR_BADF;
  if (o.kind != OFD_FILE)
    return -KERR_SPIPE;
  if (!filesystem_syscall_acquire())
    return -KERR_AGAIN;
  int64_t result = vfs_seek(o.object, offset, whence);
  filesystem_syscall_unlock();
  return result < 0 ? kerr_from_vfs((int32_t)result) : result;
}

int32_t ofd_truncate(int32_t index, uint64_t length)
{
  struct ofd o;
  if (snapshot(index, &o) && o.kind == OFD_SHM)
    return shm_truncate(o.object, length);
  if (!snapshot(index, &o) || o.kind != OFD_FILE)
    return -KERR_BADF;
  if ((o.flags & OFD_O_ACCMODE) == OFD_O_RDONLY)
    return -KERR_INVAL;
  if (!filesystem_syscall_acquire())
    return -KERR_AGAIN;
  int32_t result = vfs_handle_truncate(o.object, length);
  filesystem_syscall_unlock();
  return result < 0 ? kerr_from_vfs(result) : 0;
}

int32_t ofd_stat(int32_t index, struct file_stat_info *out)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return -KERR_BADF;
  if (o.kind == OFD_SHM)
  {
    memset(out, 0, sizeof(*out));
    out->size = shm_size(o.object);
    return 0;
  }
  if (o.kind != OFD_FILE)
  {
    memset(out, 0, sizeof(*out));
    return 0;
  }
  if (!filesystem_syscall_acquire())
    return -KERR_AGAIN;
  int32_t result = vfs_handle_stat(o.object, out);
  filesystem_syscall_unlock();
  return result < 0 ? kerr_from_vfs(result) : 0;
}

int32_t ofd_path(int32_t index, char *out, uint32_t capacity)
{
  struct ofd o;
  if (!snapshot(index, &o) || o.kind != OFD_FILE)
    return -KERR_INVAL;
  int32_t result = vfs_handle_path(o.object, out, capacity);
  return result < 0 ? kerr_from_vfs(result) : result;
}

int32_t ofd_flags_get(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return -KERR_BADF;
  return (int32_t)o.flags;
}

int32_t ofd_flags_set(int32_t index, uint32_t flags)
{
  mutex_lock(&ofd_mutex);
  bool ok = valid(index) && index >= OFD_CONSOLE_COUNT;
  if (ok)
    table[index].flags = (table[index].flags & ~(OFD_O_APPEND | OFD_O_NONBLOCK)) |
                         (flags & (OFD_O_APPEND | OFD_O_NONBLOCK));
  mutex_unlock(&ofd_mutex);
  return ok ? 0 : -KERR_BADF;
}

static int32_t file_pending(int32_t handle)
{
  if (!filesystem_syscall_acquire())
    return -KERR_AGAIN;
  struct file_stat_info info;
  memset(&info, 0, sizeof(info));
  int32_t status = vfs_handle_stat(handle, &info);
  int64_t position = vfs_seek(handle, 0, 1);
  filesystem_syscall_unlock();
  if (status < 0)
    return kerr_from_vfs(status);
  if (position < 0)
    return kerr_from_vfs((int32_t)position);
  if ((uint64_t)position >= info.size)
    return 0;
  uint64_t left = info.size - (uint64_t)position;
  return left > INT32_MAX ? INT32_MAX : (int32_t)left;
}

int32_t ofd_pending(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return -KERR_BADF;
  switch (o.kind)
  {
  case OFD_PIPE:
    return pipe_pending(o.object);
  case OFD_UNIX:
    return unix_pending(o.object);
  case OFD_SOCKET:
    return sock_pending(o.object);
  case OFD_FILE:
    return file_pending(o.object);
  default:
    return -KERR_NOTTY;
  }
}

int32_t ofd_poll(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return KPOLLNVAL;
  switch (o.kind)
  {
  case OFD_CONSOLE_IN:
    return tty_input_ready() ? KPOLLIN : 0;
  case OFD_CONSOLE_OUT:
    return KPOLLOUT;
  case OFD_PTY:
    return pty_poll(o.object, o.write_end);
  case OFD_INPUT:
    return inputdev_poll();
  case OFD_DEVICE:
  {
    int32_t device = ofd_device_hold(index);
    if (device < 0)
      return KPOLLNVAL;
    int32_t result = chardev_poll(device);
    ofd_release(index);
    return result;
  }
  case OFD_PIPE:
    return pipe_poll(o.object, o.write_end);
  case OFD_SOCKET:
    return sock_poll(o.object);
  case OFD_EVENT:
    return evfd_poll(o.object);
  case OFD_UNIX:
    return unix_poll(o.object);
  case OFD_FILE:
  case OFD_SHM:
    return KPOLLIN | KPOLLOUT;
  default:
    return KPOLLNVAL;
  }
}

void ofd_poll_register(int32_t index, struct wait_set *set)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return;
  switch (o.kind)
  {
  case OFD_CONSOLE_IN:
    tty_poll_register(set);
    break;
  case OFD_PTY:
    pty_poll_register(o.object, set);
    break;
  case OFD_INPUT:
    inputdev_poll_register(set);
    break;
  case OFD_DEVICE:
  {
    int32_t device = ofd_device_hold(index);
    if (device < 0)
      break;
    chardev_poll_register(device, set);
    ofd_release(index);
    break;
  }
  case OFD_PIPE:
    pipe_poll_register(o.object, set);
    break;
  case OFD_SOCKET:
    sock_poll_register(o.object, set);
    break;
  case OFD_EVENT:
    evfd_poll_register(o.object, set);
    break;
  case OFD_UNIX:
    unix_poll_register(o.object, set);
    break;
  default:
    break;
  }
}

uint64_t ofd_poll_generation(int32_t index)
{
  struct ofd o;
  if (!snapshot(index, &o))
    return 0;
  switch (o.kind)
  {
  case OFD_PIPE:
    return pipe_generation(o.object);
  case OFD_PTY:
    return pty_generation(o.object);
  case OFD_INPUT:
    return inputdev_generation();
  case OFD_DEVICE:
  {
    int32_t device = ofd_device_hold(index);
    if (device < 0)
      return 0;
    uint64_t result = chardev_generation(device);
    ofd_release(index);
    return result;
  }
  case OFD_UNIX:
    return unix_generation(o.object);
  case OFD_SOCKET:
    return sock_poll_generation(o.object);
  case OFD_EVENT:
    return evfd_generation(o.object);
  default:
    return 0;
  }
}
