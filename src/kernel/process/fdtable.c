#include "../ipc/pty.h"
#include <drivers/chardev.h>
#include "../tty/vtcon.h"
#include "fdtable.h"
#include "../../fs/vfs/vfs.h"
#include "../../lib/string.h"
#include "../ipc/evfd.h"
#include "../ipc/pipe.h"
#include "../ipc/unix.h"
#include "../../mm/shm.h"
#include <uapi/kernel/errno.h>
#include <uapi/kernel/fd.h>
#include <uapi/fs/stat.h>
#include <kernel/syscall/syscall.h>
#include "ofd.h"
#include "process.h"

#define O_CLOEXEC_FLAG 02000000U

static int32_t slot_find(const struct process *process, int32_t minimum)
{
  for (int32_t fd = minimum < 0 ? 0 : minimum; fd < PROCESS_FD_COUNT; fd++)
  {
    if (process->descriptors[fd] < 0)
      return fd;
  }
  return -1;
}

static int32_t object_get(int32_t fd)
{
  struct process *process = process_current();
  if (!process || fd < 0 || fd >= PROCESS_FD_COUNT)
    return -1;
  process_table_lock();
  int32_t object = process->descriptors[fd];
  process_table_unlock();
  return object;
}

int32_t fd_install_handle(int32_t handle)
{
  struct process *process = process_current();
  if (!process)
    return handle;
  int32_t object = ofd_create_file(handle, 0);
  if (object < 0)
    return -1;
  process_table_lock();
  for (int32_t fd = 3; fd < PROCESS_FD_COUNT; fd++)
  {
    if (process->descriptors[fd] < 0)
    {
      process->descriptors[fd] = object;
      process->fd_flags[fd] = 0;
      process_table_unlock();
      return fd;
    }
  }
  process_table_unlock();
  ofd_release(object);
  return -1;
}

int32_t fd_install_socket(int32_t sock_id, uint32_t flags)
{
  struct process *process = process_current();
  if (!process)
    return -KERR_BADF;
  int32_t object = ofd_create_socket(sock_id, flags);
  if (object < 0)
    return -KERR_NFILE;
  process_table_lock();
  int32_t fd = slot_find(process, 0);
  if (fd < 0)
  {
    process_table_unlock();
    ofd_release(object);
    return -KERR_MFILE;
  }
  process->descriptors[fd] = object;
  process->fd_flags[fd] = (flags & O_CLOEXEC_FLAG) ? PROCESS_FD_CLOEXEC : 0;
  process_table_unlock();
  return fd;
}

int32_t fd_install_ofd(int32_t object, uint32_t flags)
{
  struct process *process = process_current();
  if (!process)
  {
    ofd_release(object);
    return -KERR_BADF;
  }
  process_table_lock();
  int32_t fd = slot_find(process, 0);
  if (fd < 0)
  {
    process_table_unlock();
    ofd_release(object);
    return -KERR_MFILE;
  }
  process->descriptors[fd] = object;
  process->fd_flags[fd] = (flags & O_CLOEXEC_FLAG) ? PROCESS_FD_CLOEXEC : 0;
  process_table_unlock();
  return fd;
}

int32_t fd_install_event(int32_t event_id, uint32_t flags)
{
  int32_t object = ofd_create_event(event_id, flags);
  if (object < 0)
  {
    evfd_release(event_id);
    return -KERR_NFILE;
  }
  return fd_install_ofd(object, flags);
}

int32_t fd_install_shm(int32_t shm_id, uint32_t flags)
{
  int32_t object = ofd_create_shm(shm_id, flags);
  if (object < 0)
  {
    shm_unref(shm_id);
    return -KERR_NFILE;
  }
  return fd_install_ofd(object, flags);
}

int32_t fd_install_unix(int32_t unix_id, uint32_t flags)
{
  int32_t object = ofd_create_unix(unix_id, flags);
  if (object < 0)
  {
    unix_release(unix_id);
    return -KERR_NFILE;
  }
  return fd_install_ofd(object, flags);
}

int32_t fd_object(int32_t fd)
{
  return object_get(fd);
}

int32_t fd_socket_id(int32_t fd)
{
  int32_t object = object_get(fd);
  return object < 0 ? -1 : ofd_socket_id(object);
}

bool fd_nonblocking(int32_t fd)
{
  int32_t object = object_get(fd);
  return object >= 0 && ofd_nonblocking(object);
}

int32_t fd_vfs_handle(int32_t fd)
{
  struct process *process = process_current();
  if (!process)
    return fd;
  int32_t object = object_get(fd);
  return object < 0 ? -1 : ofd_vfs_handle(object);
}

static bool open_tty(const char *path, uint32_t flags, int32_t *result)
{
  if (strcmp(path, "/dev/tty") == 0)
  {
    int32_t object = object_get(0);
    int32_t id;
    bool master;
    if (object < 0 || !ofd_pty_info(object, &id, &master) || master)
      *result = -KERR_NODEV;
    else
      *result = fd_dup(0, 0, (flags & O_CLOEXEC_FLAG) != 0);
    return true;
  }
  int32_t index = vtcon_open_index(path);
  if (index == -2)
    return false;
  int32_t pty_id = index < 0 ? -1 : vtcon_pty(index);
  if (pty_id < 0)
  {
    *result = -KERR_NODEV;
    return true;
  }
  struct process *self = process_current();
  if (self && self->euid != 0)
  {
    int32_t own = object_get(0);
    int32_t own_id;
    bool own_master;
    if (own < 0 || !ofd_pty_info(own, &own_id, &own_master) || own_master || own_id != pty_id)
    {
      *result = -KERR_ACCES;
      return true;
    }
  }
  int32_t object = ofd_create_pty(pty_id, false);
  if (object < 0)
  {
    *result = object;
    return true;
  }
  vtcon_note_open(index);
  if (flags & 04000U)
    (void)ofd_flags_set(object, 04000U);
  *result = fd_install_ofd(object, flags & O_CLOEXEC_FLAG);
  return true;
}

static int32_t open_device(const struct chardev *device, uint32_t flags)
{
  int32_t id = chardev_open(device);
  if (id < 0)
    return id;
  int32_t object = ofd_create_device(id, flags);
  if (object < 0)
  {
    chardev_release(id);
    return object;
  }
  return fd_install_ofd(object, flags & O_CLOEXEC_FLAG);
}

int32_t fd_open(const char *path, uint32_t flags, uint32_t mode)
{
  struct process *process = process_current();
  if (!process)
    return -KERR_BADF;
  int32_t tty;
  if (path && strncmp(path, "/dev/", 5) == 0 && open_tty(path, flags, &tty))
    return tty;
  if (path && strncmp(path, "/dev/", 5) == 0)
  {
    const struct chardev *device = chardev_find(path + 5);
    if (device)
      return open_device(device, flags);
  }
  if (!filesystem_syscall_acquire())
    return -KERR_AGAIN;
  /* O_CREAT с заданным mode: права ставим только если файл создали мы. */
  bool fresh = false;
  if ((flags & 0100U) && (mode & 07777U))
  {
    struct file_stat_info before;
    fresh = vfs_stat(path, &before) < 0;
  }
  int32_t handle = vfs_open_flags(path, flags);
  if (handle >= 0 && fresh)
    (void)vfs_chmod(path, (uint16_t)(mode & 07777U));
  filesystem_syscall_unlock();
  if (handle < 0)
    return kerr_from_vfs(handle);
  int32_t object = ofd_create_file(handle, flags);
  if (object < 0)
  {
    (void)vfs_close(handle);
    return object;
  }
  process_table_lock();
  int32_t fd = slot_find(process, 0);
  if (fd < 0)
  {
    process_table_unlock();
    ofd_release(object);
    return -KERR_MFILE;
  }
  process->descriptors[fd] = object;
  process->fd_flags[fd] = (flags & O_CLOEXEC_FLAG) ? PROCESS_FD_CLOEXEC : 0;
  process_table_unlock();
  return fd;
}

int32_t fd_read(int32_t fd, void *buffer, uint32_t count)
{
  int32_t object = object_get(fd);
  return object < 0 ? -KERR_BADF : ofd_read(object, buffer, count);
}

int32_t fd_poll(int32_t fd)
{
  int32_t object = object_get(fd);
  return object < 0 ? KPOLLNVAL : ofd_poll(object);
}

int32_t fd_poll_wait(int32_t fd, struct wait_set *set)
{
  int32_t object = object_get(fd);
  if (object < 0)
    return KPOLLNVAL;
  ofd_poll_register(object, set);
  return ofd_poll(object);
}

int32_t fd_write(int32_t fd, const void *buffer, uint32_t count)
{
  int32_t object = object_get(fd);
  return object < 0 ? -KERR_BADF : ofd_write(object, buffer, count);
}

int64_t fd_seek(int32_t fd, int64_t offset, uint32_t whence)
{
  int32_t object = object_get(fd);
  return object < 0 ? -KERR_BADF : ofd_seek(object, offset, whence);
}

int32_t fd_truncate(int32_t fd, uint64_t length)
{
  int32_t object = object_get(fd);
  return object < 0 ? -KERR_BADF : ofd_truncate(object, length);
}

int32_t fd_close(int32_t fd)
{
  struct process *process = process_current();
  if (!process || fd < 0 || fd >= PROCESS_FD_COUNT)
    return -KERR_BADF;
  process_table_lock();
  int32_t object = process->descriptors[fd];
  process->descriptors[fd] = -1;
  process->fd_flags[fd] = 0;
  process_table_unlock();
  if (object < 0)
    return -KERR_BADF;
  ofd_release(object);
  return 0;
}

int32_t fd_dup(int32_t fd, int32_t minimum, bool cloexec)
{
  struct process *process = process_current();
  if (!process || fd < 0 || fd >= PROCESS_FD_COUNT || minimum < 0 ||
      minimum >= PROCESS_FD_COUNT)
    return -KERR_BADF;
  process_table_lock();
  int32_t object = process->descriptors[fd];
  int32_t slot = object < 0 ? -1 : slot_find(process, minimum);
  if (object < 0 || slot < 0)
  {
    process_table_unlock();
    return object < 0 ? -KERR_BADF : -KERR_MFILE;
  }
  ofd_ref(object);
  process->descriptors[slot] = object;
  process->fd_flags[slot] = cloexec ? PROCESS_FD_CLOEXEC : 0;
  process_table_unlock();
  return slot;
}

int32_t fd_dup2(int32_t old_fd, int32_t new_fd)
{
  struct process *process = process_current();
  if (!process || old_fd < 0 || old_fd >= PROCESS_FD_COUNT || new_fd < 0 ||
      new_fd >= PROCESS_FD_COUNT)
    return -KERR_BADF;
  process_table_lock();
  int32_t object = process->descriptors[old_fd];
  if (object < 0)
  {
    process_table_unlock();
    return -KERR_BADF;
  }
  if (old_fd == new_fd)
  {
    process_table_unlock();
    return new_fd;
  }
  int32_t previous = process->descriptors[new_fd];
  ofd_ref(object);
  process->descriptors[new_fd] = object;
  process->fd_flags[new_fd] = 0;
  process_table_unlock();
  if (previous >= 0)
    ofd_release(previous);
  return new_fd;
}

int32_t fd_pipe(int32_t fds[2], uint32_t flags)
{
  struct process *process = process_current();
  if (!process)
    return -KERR_BADF;
  int32_t id;
  int32_t status = pipe_create(&id);
  if (status < 0)
    return status;
  int32_t read_object = ofd_create_pipe(id, false);
  int32_t write_object = ofd_create_pipe(id, true);
  if (read_object < 0 || write_object < 0)
  {
    if (read_object >= 0)
      ofd_release(read_object);
    else
      pipe_release(id, false);
    if (write_object >= 0)
      ofd_release(write_object);
    else
      pipe_release(id, true);
    return -KERR_NFILE;
  }
  if (flags & 04000U)
  {
    (void)ofd_flags_set(read_object, 04000U);
    (void)ofd_flags_set(write_object, 04000U);
  }
  process_table_lock();
  int32_t read_fd = slot_find(process, 0);
  int32_t write_fd = -1;
  if (read_fd >= 0)
  {
    process->descriptors[read_fd] = read_object;
    write_fd = slot_find(process, 0);
    if (write_fd < 0)
      process->descriptors[read_fd] = -1;
  }
  if (read_fd < 0 || write_fd < 0)
  {
    process_table_unlock();
    ofd_release(read_object);
    ofd_release(write_object);
    return -KERR_MFILE;
  }
  uint8_t cloexec = (flags & O_CLOEXEC_FLAG) ? PROCESS_FD_CLOEXEC : 0;
  process->descriptors[write_fd] = write_object;
  process->fd_flags[read_fd] = cloexec;
  process->fd_flags[write_fd] = cloexec;
  process_table_unlock();
  fds[0] = read_fd;
  fds[1] = write_fd;
  return 0;
}

int32_t fd_openpty(int32_t fds[2], uint32_t flags)
{
  int32_t id;
  int32_t status = pty_create(&id);
  if (status < 0)
    return status;
  int32_t master = ofd_create_pty(id, true);
  int32_t slave = ofd_create_pty(id, false);
  if (master < 0 || slave < 0)
  {
    if (master >= 0)
      ofd_release(master);
    else
      pty_release(id, true);
    if (slave >= 0)
      ofd_release(slave);
    else
      pty_release(id, false);
    return -KERR_NFILE;
  }
  if (flags & 04000U)
    (void)ofd_flags_set(master, 04000U);
  int32_t mfd = fd_install_ofd(master, flags & O_CLOEXEC_FLAG);
  if (mfd < 0)
  {
    ofd_release(master);
    ofd_release(slave);
    return mfd;
  }
  int32_t sfd = fd_install_ofd(slave, 0);
  if (sfd < 0)
  {
    (void)fd_close(mfd);
    ofd_release(slave);
    return sfd;
  }
  fds[0] = mfd;
  fds[1] = sfd;
  return 0;
}

int32_t fd_ctl(int32_t fd, uint32_t command, uint64_t argument)
{
  struct process *process = process_current();
  if (!process || fd < 0 || fd >= PROCESS_FD_COUNT)
    return -KERR_BADF;
  int32_t object = object_get(fd);
  if (object < 0)
    return -KERR_BADF;
  switch (command)
  {
  case FD_CTL_GETFD:
    return process->fd_flags[fd];
  case FD_CTL_SETFD:
    process->fd_flags[fd] = (uint8_t)(argument & PROCESS_FD_CLOEXEC);
    return 0;
  case FD_CTL_DUPFD:
    return fd_dup(fd, (int32_t)argument, false);
  case FD_CTL_DUPFD_CLOEXEC:
    return fd_dup(fd, (int32_t)argument, true);
  case FD_CTL_KIND:
    return ofd_kind_of(object);
  case FD_CTL_GETFL:
    return ofd_flags_get(object);
  case FD_CTL_SETFL:
    return ofd_flags_set(object, (uint32_t)argument);
  case FD_CTL_ADD_SEALS:
  case FD_CTL_GET_SEALS:
  {
    int32_t shm = ofd_shm_id(object);
    if (shm < 0)
      return -KERR_INVAL;
    return command == FD_CTL_GET_SEALS ? shm_seals_get(shm)
                                       : shm_seals_add(shm, (uint32_t)argument);
  }
  default:
    return -KERR_INVAL;
  }
}

int32_t fd_path(int32_t fd, char *out, uint32_t capacity)
{
  int32_t object = object_get(fd);
  return object < 0 ? -KERR_BADF : ofd_path(object, out, capacity);
}

int32_t fd_stat(int32_t fd, struct file_stat_info *out)
{
  int32_t object = object_get(fd);
  return object < 0 ? -KERR_BADF : ofd_stat(object, out);
}

void fd_close_all(struct process *process)
{
  for (int32_t fd = 0; fd < PROCESS_FD_COUNT; fd++)
  {
    int32_t object = process->descriptors[fd];
    process->descriptors[fd] = -1;
    process->fd_flags[fd] = 0;
    if (object >= 0)
      ofd_release(object);
  }
}

void fd_close_on_exec(struct process *process)
{
  for (int32_t fd = 0; fd < PROCESS_FD_COUNT; fd++)
  {
    if (process->descriptors[fd] < 0 ||
        !(process->fd_flags[fd] & PROCESS_FD_CLOEXEC))
      continue;
    int32_t object = process->descriptors[fd];
    process->descriptors[fd] = -1;
    process->fd_flags[fd] = 0;
    ofd_release(object);
  }
}

void fd_clone(struct process *child, const struct process *parent)
{
  for (int32_t fd = 0; fd < PROCESS_FD_COUNT; fd++)
  {
    int32_t object = parent->descriptors[fd];
    child->descriptors[fd] = object;
    child->fd_flags[fd] = parent->fd_flags[fd];
    if (object >= 0)
      ofd_ref(object);
  }
}
