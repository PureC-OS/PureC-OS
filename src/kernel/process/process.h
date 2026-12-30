#pragma once

#include <stdbool.h>
#include <uapi/kernel/monitor.h>
#include <stdint.h>

#define PROCESS_FD_COUNT 1024
#define PROCESS_CWD_CAPACITY 256
#define PROCESS_EXE_CAPACITY 512
#define PROCESS_FD_CLOEXEC 1
#define FD_PIPE_BASE 0x40000000
#define PROCESS_COMMAND_LINE_CAPACITY 256
#define PROCESS_ENVIRONMENT_COUNT 16
#define PROCESS_ENVIRONMENT_NAME_CAPACITY 32
#define PROCESS_ENVIRONMENT_VALUE_CAPACITY 128
#define PROCESS_CAP_STORAGE_ADMIN (1U << 0)
#define PROCESS_CAP_NET_ADMIN (1U << 1)
#define PROCESS_CAP_DISPLAY (1U << 2)
#define PROCESS_CAP_NET_BIND (1U << 3)
#define PROCESS_CAP_SYS_TIME (1U << 4)

struct syscall_regs;

struct process_environment_entry
{
  bool used;
  char name[PROCESS_ENVIRONMENT_NAME_CAPACITY];
  char value[PROCESS_ENVIRONMENT_VALUE_CAPACITY];
};

struct ipc_mbox;
struct process_signals;
struct process_itimer;
struct vma_table;
struct nsproxy;
struct ns_common;

enum process_state
{
  PROCESS_FREE = 0,
  PROCESS_READY,
  PROCESS_RUNNING,
  PROCESS_EXITED,
  PROCESS_LOADING
};

struct process
{
  uint32_t pid;
  uint32_t parent_pid;
  enum process_state state;
  int32_t exit_code;
  uint64_t address_space;
  uint64_t entry;
  uint64_t user_stack_top;
  uint64_t heap_base;
  uint64_t heap_break;
  uint64_t heap_mapped_end;
  uint64_t heap_limit;
  int32_t thread_id;
  int32_t waiter_thread_id;
  uint64_t runtime_ticks;
  uint64_t sampled_runtime_ticks;
  uint32_t capabilities;
  uint32_t ruid;
  uint32_t euid;
  uint32_t suid;
  uint32_t rgid;
  uint32_t egid;
  uint32_t sgid;
  int32_t descriptors[PROCESS_FD_COUNT];
  char command_line[PROCESS_COMMAND_LINE_CAPACITY];
  struct process_environment_entry environment[PROCESS_ENVIRONMENT_COUNT];
  char name[32];
  struct process *next;
  struct process *hnext;
  uint64_t node_phys;
  struct ipc_mbox *ipc_mailbox;
  uint64_t fork_frame[22];
  uint8_t fd_flags[PROCESS_FD_COUNT];
  char cwd[PROCESS_CWD_CAPACITY];
  char exe[PROCESS_EXE_CAPACITY];
  uint64_t stack_limit;
  uint64_t stack_low;
  int32_t term_signal;
  int32_t child_waiter_tid;
  uint64_t sig_pending;
  uint64_t sig_blocked;
  struct process_signals *signals;
  uint64_t mmap_cursor;
  int32_t exit_group;
  int32_t exit_tid;
  int32_t extra_threads;
  uint8_t trace_slot;
  uint32_t trace_gen;
  struct vma_table *vmas;
  struct syscall_regs *syscall_regs;
  struct nsproxy *nsproxy;
  struct process_itimer *itimer;
  uint32_t absorbing;
  uint64_t oom_pages; // сколько страниц на нём записано, крутит oom.c
};

void process_init(void);
uint32_t process_path_capabilities(const char *path);
int32_t process_spawn_elf(const void *image, uint64_t image_size,
                          const char *name, const char *command_line);
int32_t process_spawn_module(const char *path, const char *command_line);
int32_t process_spawn_service(void (*entry)(void *arg), void *arg,
                              const char *name, uint8_t priority,
                              int16_t affinity, uint8_t qos,
                              uint32_t capabilities);
const char *process_last_spawn_error(void);
struct syscall_regs;
int32_t process_fork(const struct syscall_regs *regs);
void process_fault_begin(void);
bool process_fault_finish(void);
bool process_absorb_fault(uint64_t address, uint64_t error);
void process_prepare_cow(uint64_t address, uint64_t error);
int32_t process_fork_ns(const struct syscall_regs *regs, uint32_t ns_flags);
struct nsproxy *process_nsproxy_get_current(void);
int32_t process_ns_unshare(uint32_t flags);
int32_t process_ns_install(struct ns_common *ns);
struct ns_common *process_ns_get(uint32_t pid, uint32_t type);
int32_t process_waitpid(int32_t pid, int32_t *status, uint32_t options);
int32_t process_execve(struct syscall_regs *regs, const char *path,
                       const char *const *argv, const char *const *envp);
int32_t process_exec_check(const char *resolved);
int32_t process_resolve_path(const char *path, char *out, uint32_t capacity);
int32_t process_chdir(const char *path);
int32_t process_getcwd(char *buffer, uint32_t capacity);
bool process_handle_stack_fault(uint64_t address);
bool process_handle_lazy_fault(uint64_t address, uint64_t error);
bool process_fault_past_object(uint64_t address);
void process_exit_signal(int32_t signal) __attribute__((noreturn));
int32_t process_wait(uint32_t pid, int32_t *status, bool nohang);
struct process *process_current(void);
int32_t process_current_pid(void);
int32_t process_parent_pid(uint32_t pid);
bool process_current_is_user(void);
uint32_t process_current_uid(void);
uint32_t process_current_gid(void);
uint32_t process_current_ruid(void);
uint32_t process_current_rgid(void);
uint32_t process_current_suid(void);
uint32_t process_current_sgid(void);
int32_t process_set_resuid(uint32_t ruid, uint32_t euid, uint32_t suid);
int32_t process_set_resgid(uint32_t rgid, uint32_t egid, uint32_t sgid);
int32_t process_session_begin(uint32_t uid, uint32_t gid);
int32_t process_set_uid(uint32_t uid);
int32_t process_set_gid(uint32_t gid);
bool process_session_user(uint32_t *uid, uint32_t *gid);
bool process_has_capability(uint32_t capability);
uint64_t process_current_address_space(void);
uint64_t process_heap_grow(uint64_t size);
int64_t process_mmap_shared(uint64_t address, uint64_t length, uint64_t prot,
                            uint64_t flags, int32_t shm, uint64_t offset_pages);
int64_t process_madvise(uint64_t address, uint64_t length, uint64_t advice);
#define PROCESS_KTHREAD_PID_BASE 1000000u

int64_t process_map_device(uint64_t physical, uint64_t length, bool write_combine);
int64_t process_mmap(uint64_t address, uint64_t length, uint64_t prot,
                     uint64_t flags);
int64_t process_munmap(uint64_t address, uint64_t length);
int64_t process_mprotect(uint64_t address, uint64_t length, uint64_t prot);
int64_t process_mremap(uint64_t address, uint64_t old_length,
                       uint64_t new_length, uint64_t flags);
void process_exit_current(int32_t status) __attribute__((noreturn));
int32_t process_thread_create(uint64_t entry, uint64_t stack, uint64_t argument,
                              uint64_t tls_base, uint64_t clear_tid);
int32_t process_thread_exit(uint64_t unmap_address, uint64_t unmap_length);
void process_thread_checkpoint(void);
bool process_exit_pending(void);
int32_t process_fd_install(int32_t kernel_descriptor);
int32_t process_fd_resolve(int32_t descriptor);
int32_t process_fd_close(int32_t descriptor);
bool process_user_buffer(const void *buffer, uint64_t size, bool writable);
bool process_user_string(const char *text, uint64_t capacity);
int32_t process_command_line(char *buffer, uint32_t capacity);
int32_t process_name(char *buffer, uint32_t capacity);
int32_t process_environment_get(const char *name, char *buffer,
                                uint32_t capacity);
int32_t process_environment_set(const char *name, const char *value);
int32_t process_environment_unset(const char *name);
int32_t process_environment_list(struct process_environment_entry *entries,
                                 uint32_t capacity);
struct process_monitor_info;
int32_t process_monitor_list(struct process_monitor_info *entries,
                             uint32_t capacity);
int32_t process_monitor_list_page(struct process_monitor_info *entries,
                                  uint32_t capacity, uint32_t offset);
bool process_lock_try(void);
void process_unlock(void);

bool process_set_affinity(uint32_t pid, int16_t core);
struct process *process_lookup_by_pid(uint32_t pid);
uint32_t process_pids_with_stdin(bool (*match)(int32_t object, void *ctx), void *ctx, uint32_t *pids,
                                 uint32_t capacity);
struct oom_candidate;
void process_oom_select(struct oom_candidate *best);

#define PROCESS_OOM_EVENTS 16
#define PROCESS_OOM_PARENTS 8
struct process_oom_event
{
  uint32_t seq;
  uint32_t pid;
  uint32_t parents[PROCESS_OOM_PARENTS];
  char name[32];
};
/* Последние убитые за память, от старых к новым. Возвращает сколько записал */
uint32_t process_oom_events(struct process_oom_event *out, uint32_t capacity);
uint32_t process_oom_kill(uint32_t pid);
struct process_proc_info {
  uint32_t uid;
  uint32_t gid;
  int32_t exit_code;
  uint32_t threads;
  uint64_t heap_bytes;
  uint64_t stack_bytes;
  char command_line[PROCESS_COMMAND_LINE_CAPACITY];
  char cwd[PROCESS_CWD_CAPACITY];
};

bool process_exe_get(uint32_t pid, char *out, uint32_t capacity);
bool process_proc_info_get(uint32_t pid, struct process_proc_info *out);
bool process_socket_owner(int32_t sock_id, uint32_t *pid, uint32_t *uid,
                          uint32_t *fd, char *name, uint32_t capacity);
bool process_name_of(uint32_t pid, uint32_t *uid, char *name, uint32_t capacity);
void process_table_lock(void);
void process_table_unlock(void);
