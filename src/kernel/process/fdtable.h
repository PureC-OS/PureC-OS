#pragma once

#include <stdbool.h>
#include <uapi/fs/stat.h>
#include <stdint.h>

struct process;
struct file_stat_info;
struct wait_set;

int32_t fd_open(const char *path, uint32_t flags, uint32_t mode);
int32_t fd_read(int32_t fd, void *buffer, uint32_t count);
int32_t fd_write(int32_t fd, const void *buffer, uint32_t count);
int64_t fd_seek(int32_t fd, int64_t offset, uint32_t whence);
int32_t fd_truncate(int32_t fd, uint64_t length);
int32_t fd_close(int32_t fd);
int32_t fd_dup(int32_t fd, int32_t minimum, bool cloexec);
int32_t fd_dup2(int32_t old_fd, int32_t new_fd);
int32_t fd_pipe(int32_t fds[2], uint32_t flags);
int32_t fd_openpty(int32_t fds[2], uint32_t flags);
int32_t fd_poll(int32_t fd);
int32_t fd_poll_wait(int32_t fd, struct wait_set *set);
int32_t fd_ctl(int32_t fd, uint32_t command, uint64_t argument);
int32_t fd_path(int32_t fd, char *out, uint32_t capacity);
int32_t fd_stat(int32_t fd, struct file_stat_info *out);
int32_t fd_install_handle(int32_t handle);
int32_t fd_install_socket(int32_t sock_id, uint32_t flags);
int32_t fd_install_event(int32_t event_id, uint32_t flags);
int32_t fd_install_unix(int32_t unix_id, uint32_t flags);
int32_t fd_install_ofd(int32_t object, uint32_t flags);
int32_t fd_install_shm(int32_t shm_id, uint32_t flags);
int32_t fd_object(int32_t fd);
int32_t fd_socket_id(int32_t fd);
bool fd_nonblocking(int32_t fd);
int32_t fd_vfs_handle(int32_t fd);
void fd_close_all(struct process *process);
void fd_close_on_exec(struct process *process);
void fd_clone(struct process *child, const struct process *parent);