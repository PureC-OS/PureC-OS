#include "../trace/trace.h"
#include "../ipc/pty.h"
#include "../sync/mutex.h"
#include "../sync/waitqueue.h"
static mutex_t process_mutex;
#include "../../drivers/display/gop/include/gop.h"
#include "../../drivers/display/display_owner.h"
#include "../../drivers/interrupts/timer.h"
#include "../../fs/initramfs/initramfs.h"
#include "../../fs/vfs/vfs.h"
#include "../../fs/vfs/vfs_alias.h"
#include "../../fs/vfs/vfs_path.h"
#include "../../fs/vfs/vfs_perm.h"
#include "../../lib/string.h"
#include "../../mm/oom.h"
#include "../../mm/pmm.h"
#include "../../mm/shm.h"
#include "../../mm/vmm.h"
#include "../../net/transport/tcp.h"
#include "../diagnostics/klog.h"
#include "../postmortem/bugcheck.h"
#include <uapi/kernel/errno.h>
#include <uapi/fs/fs_types.h>
#include <uapi/mm/mman.h>
#include <uapi/kernel/monitor.h>
#include <uapi/fs/stat.h>
#include <kernel/syscall/syscall.h>
#include "../tty/tty.h"
#include "../ipc/ipc.h"
#include "../random/krandom.h"
#include "../ns/nsproxy.h"
#include "../time/itimer.h"
#include "elf.h"
#include "process.h"
#include "program_alias.h"
#include "scheduler.h"
#include "signal.h"
#include "fdtable.h"
#include "ofd.h"
#include "futex.h"
#include "vma.h"
#include "../../arch/x86_64/fpu/include/fpu.h"

#define USER_STACK_TOP 0x00007FFFFFF00000ULL
#define USER_STACK_PAGES 16
#define USER_STACK_MAX_PAGES 2048
#define USER_HEAP_GUARD_PAGES 1
#define MMAP_BASE 0x0000680000000000ULL
#define MMAP_END 0x00007F0000000000ULL
#define MMAP_MIN_FIXED 0x10000ULL
#define MMAP_PROT_MASK 7ULL
#define USER_PROCESS_PRIORITY 1
#define PROCESS_STOP_KICK_MS 10
#define USER_TOP_ADDRESS 0x0000800000000000ULL
#define SPAWN_PATH_CAP 128
#define SPAWN_READ_CHUNK 1048576U

struct spawn_image
{
  const void *data;
  uint64_t size;
  uint64_t pages;
  bool owned; // data лежит в kvmap_alloc, освобождать kvmap_free
  char path[SPAWN_PATH_CAP];
};

extern void arch_enter_user(uint64_t instruction_pointer,
                            uint64_t stack_pointer) __attribute__((noreturn));

static struct process *process_list;
static uint32_t next_pid = 1;
static uint64_t process_sample_tick;
static const char *last_spawn_error = "unknown process load failure";

const char *process_last_spawn_error(void) { return last_spawn_error; }

#define PROCESS_NODE_PAGES ((sizeof(struct process) + 4095) / 4096)

#define PHASH_BITS 8
#define PHASH_SIZE (1u << PHASH_BITS)
static struct process *phash_buckets[PHASH_SIZE];
static uint32_t phash_idx(uint32_t pid)
{
  pid ^= pid >> PHASH_BITS;
  return pid & (PHASH_SIZE - 1);
}
static void phash_insert(struct process *p)
{
  uint32_t i = phash_idx(p->pid);
  p->hnext = phash_buckets[i];
  phash_buckets[i] = p;
}
static void phash_remove(struct process *p)
{
  uint32_t i = phash_idx(p->pid);
  struct process **link = &phash_buckets[i];
  while (*link && *link != p)
    link = &(*link)->hnext;
  if (*link)
    *link = p->hnext;
  p->hnext = NULL;
}
static struct process *process_node_alloc(void)
{
  uint64_t phys = pmm_allocate_contiguous(PROCESS_NODE_PAGES);
  if (!phys)
    return NULL;
  struct process *process = (struct process *)pmm_physical_to_virtual(phys);
  memset(process, 0, sizeof(*process));
  process->node_phys = phys;
  return process;
}

static void process_node_free(struct process *process)
{
  if (!process)
    return;
  oom_forget(process);
  nsproxy_put(process->nsproxy);
  process->nsproxy = NULL;
  vma_table_destroy(process->vmas);
  process->vmas = NULL;
  ipc_cleanup(process);
  itimer_release(process);
  signal_free(process);
  uint64_t phys = process->node_phys;
  struct process **link = &process_list;
  while (*link && *link != process)
    link = &(*link)->next;
  if (*link)
    *link = process->next;
  phash_remove(process);
  if (phys)
    pmm_free_contiguous(phys, PROCESS_NODE_PAGES);
}

static int32_t spawn_fail(struct process *process, struct spawn_image *images,
                          uint64_t image_count, const char *message)
{
  last_spawn_error = message;
  for (uint64_t i = 0; i < image_count; i++)
  {
    if (images[i].owned)
      kvmap_free((void *)images[i].data, images[i].pages);
  }
  vmm_destroy_address_space(process->address_space);
  process->address_space = 0;
  process_node_free(process);
  return -1;
}

static const char *canonical_path(const char *path, char *buffer,
                                  uint32_t capacity)
{
  return vfs_alias_resolve(path, buffer, capacity) >= 0 ? buffer : path;
}

// 0 - всё хорошо, иначе -KERR_NOENT / -KERR_NOMEM / -KERR_NOEXEC.
static int32_t spawn_load_image(const char *requested, struct spawn_image *out)
{
  char canonical[512];
  const char *path = canonical_path(requested, canonical, sizeof(canonical));
  memset(out, 0, sizeof(*out));
  strncpy(out->path, path, sizeof(out->path) - 1);
  out->path[sizeof(out->path) - 1] = 0;
  const void *ram = 0;
  uint32_t ram_size = 0;
  struct file_stat_info disk = {0};
  bool on_disk = vfs_root_on_disk() && vfs_stat(path, &disk) >= 0 && !disk.is_directory && disk.size;
  if (!on_disk && initramfs_find(path, &ram, &ram_size))
  {
    out->data = ram;
    out->size = ram_size;
    out->owned = false;
    return out->size > 0 ? 0 : -KERR_NOEXEC;
  }
  int32_t fd = vfs_open(path);
  if (fd < 0)
    return -KERR_NOENT;
  struct file_stat_info st = {0};
  uint64_t blob_size = 0;
  if (vfs_stat(path, &st) >= 0)
    blob_size = st.size;
  // Потолка по размеру нет: clang весит 117 МБ, и это нормально. Буфер
  // собираем из разрозненных страниц (kvmap), непрерывная физика не нужна.
  if (!blob_size)
  {
    vfs_close(fd);
    return -KERR_NOEXEC;
  }
  uint64_t pages = (blob_size + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
  uint8_t *vbuf = (uint8_t *)kvmap_alloc(pages);
  if (!vbuf)
  {
    vfs_close(fd);
    return -KERR_NOMEM;
  }
  uint64_t done = 0;
  bool failed = false;
  while (done < blob_size)
  {
    uint64_t left = blob_size - done;
    uint32_t want = left > SPAWN_READ_CHUNK ? SPAWN_READ_CHUNK : (uint32_t)left;
    int32_t got = vfs_read(fd, vbuf + done, want);
    if (got <= 0)
    {
      failed = true;
      break;
    }
    done += (uint64_t)got;
  }
  vfs_close(fd);
  if (failed || done != blob_size)
  {
    kvmap_free(vbuf, pages);
    return -KERR_NOEXEC;
  }
  out->data = vbuf;
  out->size = done;
  out->pages = pages;
  out->owned = true;
  return 0;
}

static void exe_set(struct process *process, const char *path)
{
  memset(process->exe, 0, sizeof(process->exe));
  strncpy(process->exe, path, sizeof(process->exe) - 1);
}

static struct process *process_find_by_pid(uint32_t pid)
{
  if (!pid)
    return NULL;
  uint32_t i = phash_idx(pid);
  for (struct process *p = phash_buckets[i]; p; p = p->hnext)
    if (p->state != PROCESS_FREE && p->pid == pid)
      return p;
  return NULL;
}

uint32_t process_pids_with_stdin(bool (*match)(int32_t object, void *ctx), void *ctx, uint32_t *pids,
                                 uint32_t capacity)
{
  uint32_t n = 0;
  MUTEX_SCOPE(&process_mutex);
  for (uint32_t b = 0; b < PHASH_SIZE; b++)
    for (struct process *p = phash_buckets[b]; p; p = p->hnext)
      if (p->state != PROCESS_FREE && p->state != PROCESS_EXITED && n < capacity &&
          match(p->descriptors[0], ctx))
        pids[n++] = p->pid;
  return n;
}

bool process_socket_owner(int32_t sock_id, uint32_t *pid, uint32_t *uid,
                          uint32_t *fd, char *name, uint32_t capacity)
{
  MUTEX_SCOPE(&process_mutex);
  for (uint32_t b = 0; b < PHASH_SIZE; b++)
    for (struct process *p = phash_buckets[b]; p; p = p->hnext)
    {
      if (p->state == PROCESS_FREE || p->state == PROCESS_EXITED)
        continue;
      for (uint32_t d = 0; d < PROCESS_FD_COUNT; d++)
      {
        if (p->descriptors[d] < 0 || ofd_socket_id(p->descriptors[d]) != sock_id)
          continue;
        *pid = p->pid;
        *uid = p->euid;
        *fd = d;
        if (name && capacity)
        {
          strncpy(name, p->name, capacity - 1);
          name[capacity - 1] = '\0';
        }
        return true;
      }
    }
  return false;
}

bool process_name_of(uint32_t pid, uint32_t *uid, char *name, uint32_t capacity)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *p = process_find_by_pid(pid);
  if (!p || p->state == PROCESS_FREE)
    return false;
  *uid = p->euid;
  if (name && capacity)
  {
    strncpy(name, p->name, capacity - 1);
    name[capacity - 1] = '\0';
  }
  return true;
}

struct process *process_lookup_by_pid(uint32_t pid)
{
  return process_find_by_pid(pid);
}

bool process_exe_get(uint32_t pid, char *out, uint32_t capacity)
{
  struct process *process = process_current();
  if (process && process->pid == pid)
  {
    strncpy(out, process->exe, capacity - 1);
    out[capacity - 1] = '\0';
    return out[0] != '\0';
  }
  if (!process_lock_try())
    return false;
  process = process_find_by_pid(pid);
  if (process)
  {
    strncpy(out, process->exe, capacity - 1);
    out[capacity - 1] = '\0';
  }
  bool found = process && out[0];
  process_unlock();
  return found;
}

bool process_proc_info_get(uint32_t pid, struct process_proc_info *out)
{
  if (!out)
    return false;
  MUTEX_SCOPE(&process_mutex);
  struct process *p = process_find_by_pid(pid);
  if (!p)
    return false;
  out->uid = p->ruid;
  out->gid = p->rgid;
  out->exit_code = p->exit_code;
  {
    int32_t extra = __atomic_load_n(&p->extra_threads, __ATOMIC_ACQUIRE);
    out->threads = extra > 0 ? 1u + (uint32_t)extra : 1u;
  }
  out->heap_bytes =
      p->heap_break > p->heap_base ? p->heap_break - p->heap_base : 0;
  out->stack_bytes = p->stack_low && p->stack_limit && p->user_stack_top > p->stack_low
                         ? p->user_stack_top - p->stack_low
                         : 0;
  memcpy(out->command_line, p->command_line, sizeof(out->command_line));
  out->command_line[sizeof(out->command_line) - 1] = '\0';
  memcpy(out->cwd, p->cwd, sizeof(out->cwd));
  out->cwd[sizeof(out->cwd) - 1] = '\0';
  return true;
}

void process_table_lock(void)
{
  mutex_lock(&process_mutex);
}

void process_table_unlock(void)
{
  mutex_unlock(&process_mutex);
}

static bool environment_name_valid(const char *name)
{
  if (!name || !name[0])
    return false;
  for (uint32_t index = 0; name[index]; index++)
  {
    char character = name[index];
    if (index >= PROCESS_ENVIRONMENT_NAME_CAPACITY - 1 ||
        !((character >= 'a' && character <= 'z') ||
          (character >= 'A' && character <= 'Z') || character == '_' ||
          (index > 0 && character >= '0' && character <= '9')))
      return false;
  }
  return true;
}

static int32_t environment_find(const struct process *process,
                                const char *name)
{
  for (uint32_t index = 0; index < PROCESS_ENVIRONMENT_COUNT; index++)
  {
    if (process->environment[index].used &&
        strcmp(process->environment[index].name, name) == 0)
      return (int32_t)index;
  }
  return -1;
}

static void environment_put(struct process *process, const char *name,
                            const char *value)
{
  int32_t slot = environment_find(process, name);
  if (slot < 0)
  {
    for (uint32_t index = 0; index < PROCESS_ENVIRONMENT_COUNT; index++)
    {
      if (!process->environment[index].used)
      {
        slot = (int32_t)index;
        break;
      }
    }
  }
  if (slot < 0)
    return;
  struct process_environment_entry *entry = &process->environment[slot];
  entry->used = true;
  strncpy(entry->name, name, sizeof(entry->name) - 1);
  entry->name[sizeof(entry->name) - 1] = '\0';
  strncpy(entry->value, value, sizeof(entry->value) - 1);
  entry->value[sizeof(entry->value) - 1] = '\0';
}

static void environment_initialize(struct process *process,
                                   const struct process *parent)
{
  if (parent)
  {
    memcpy(process->environment, parent->environment,
           sizeof(process->environment));
    return;
  }
  environment_put(process, "HOME", "/");
  environment_put(process, "PWD", "/");
  environment_put(process, "USER", "purec");
  environment_put(process, "SHELL", "/bin/program/terminal");
  environment_put(process, "PATH", "/usr/bin:/bin:/usr/games:/sbin");
}

static struct process *allocate_process(void)
{
  struct process *process = process_node_alloc();
  if (!process)
    return 0;
  process->state = PROCESS_LOADING;
  struct process *creator = process_current();
  process->nsproxy = nsproxy_get(creator && creator->nsproxy ? creator->nsproxy
                                                            : &init_nsproxy);
  process->trace_slot = 0;
  process->trace_gen = 0;
  process->waiter_thread_id = -1;
  process->child_waiter_tid = -1;
  process->cwd[0] = '/';
  for (uint32_t fd = 0; fd < PROCESS_FD_COUNT; fd++)
    process->descriptors[fd] = -1;
  ofd_init();
  process->descriptors[0] = VFS_FD_STDIN;
  process->descriptors[1] = VFS_FD_STDOUT;
  process->descriptors[2] = VFS_FD_STDERR;
  process->next = NULL;
  if (!process_list)
    process_list = process;
  else
  {
    struct process *tail = process_list;
    while (tail->next)
      tail = tail->next;
    tail->next = process;
  }
  return process;
}

struct built_image
{
  uint64_t entry;
  uint64_t heap_base;
  uint64_t heap_limit;
  uint64_t stack_limit;
  uint64_t stack_low;
  bool interp;
  uint64_t exe_entry;
  uint64_t phdr_addr;
  uint64_t phdr_num;
  uint64_t phdr_ent;
  uint64_t interp_base;
};

#define AT_NULL_ 0
#define AT_PHDR_ 3
#define AT_PHENT_ 4
#define AT_PHNUM_ 5
#define AT_PAGESZ_ 6
#define AT_BASE_ 7
#define AT_ENTRY_ 9
#define AT_UID_ 11
#define AT_EUID_ 12
#define AT_GID_ 13
#define AT_EGID_ 14
#define AT_SECURE_ 23
#define AT_RANDOM_ 25
#define AT_EXECFN_ 31
#define AUXV_PAIRS 14
#define AUXV_BYTES (AUXV_PAIRS * 16ULL)

static bool write_user_bytes(uint64_t address_space, uint64_t address,
                             const void *data, uint64_t size);

static bool image_has_interp(const void *image, uint64_t image_size)
{
  char path[128];
  uint64_t phdr, entry;
  uint16_t phnum, phent;
  return elf_query_interp(image, image_size, path, sizeof(path), &phdr, &phnum,
                          &phent, &entry);
}

static uint64_t interp_data_bytes(const char *execfn)
{
  return 16 + ((strlen(execfn) + 1 + 15) & ~15ULL);
}

static bool write_interp_stack(uint64_t space, const struct built_image *built,
                               uint64_t table_addr, uint64_t table_words_before,
                               uint64_t data_addr, const char *execfn,
                               uint32_t uid, uint32_t euid, uint32_t gid,
                               uint32_t egid)
{
  uint8_t random_bytes[16];
  krandom_fill(random_bytes, sizeof(random_bytes));
  uint64_t execfn_addr = data_addr + 16;
  uint64_t aux[AUXV_PAIRS * 2];
  uint32_t n = 0;
#define AUXV_PUT(k, v) do { aux[n++] = (k); aux[n++] = (v); } while (0)
  AUXV_PUT(AT_PHDR_, built->phdr_addr);
  AUXV_PUT(AT_PHENT_, built->phdr_ent);
  AUXV_PUT(AT_PHNUM_, built->phdr_num);
  AUXV_PUT(AT_PAGESZ_, PMM_PAGE_SIZE);
  AUXV_PUT(AT_BASE_, built->interp_base);
  AUXV_PUT(AT_ENTRY_, built->exe_entry);
  AUXV_PUT(AT_UID_, uid);
  AUXV_PUT(AT_EUID_, euid);
  AUXV_PUT(AT_GID_, gid);
  AUXV_PUT(AT_EGID_, egid);
  AUXV_PUT(AT_SECURE_, (uid != euid || gid != egid) ? 1 : 0);
  AUXV_PUT(AT_RANDOM_, data_addr);
  AUXV_PUT(AT_EXECFN_, execfn_addr);
  AUXV_PUT(AT_NULL_, 0);
#undef AUXV_PUT
  return write_user_bytes(space, data_addr, random_bytes, 16) &&
         write_user_bytes(space, execfn_addr, execfn, strlen(execfn) + 1) &&
         write_user_bytes(space, table_addr + table_words_before * 8, aux,
                          sizeof(aux));
}

static bool build_user_image(const void *image, uint64_t image_size,
                             uint64_t address_space, uint64_t stack_pages,
                             struct built_image *out)
{
  struct elf_load_result loaded;
  uint64_t heap_base = 0;
  uint16_t image_type = elf_image_type(image, image_size);
  if (image_type != 2 && image_type != 3)
  {
    last_spawn_error = "ELF image validation or mapping failed";
    return false;
  }
  char interp_path[128];
  uint64_t phdr_vaddr = 0, exe_entry_raw = 0;
  uint16_t phnum = 0, phent = 0;
  out->interp = false;
  if (elf_query_interp(image, image_size, interp_path, sizeof(interp_path),
                       &phdr_vaddr, &phnum, &phent, &exe_entry_raw))
  {
    struct spawn_image interp_image;
    if (spawn_load_image(interp_path, &interp_image) < 0)
    {
      last_spawn_error = "program interpreter not found";
      return false;
    }
    uint64_t exe_bias = image_type == 3 ? ELF_PIE_DEFAULT_BASE : 0;
    struct elf_load_result interp_loaded;
    bool ok = elf_load_interp_image(interp_image.data, interp_image.size,
                                    address_space, ELF_INTERP_BASE,
                                    &interp_loaded);
    if (interp_image.owned)
      kvmap_free((void *)interp_image.data, interp_image.pages);
    if (!ok ||
        !elf_load_exec_deferred(image, image_size, address_space, exe_bias,
                                &loaded))
    {
      last_spawn_error = "ELF image validation or mapping failed";
      return false;
    }
    heap_base = loaded.highest_address + USER_HEAP_GUARD_PAGES * PMM_PAGE_SIZE;
    out->interp = true;
    out->exe_entry = loaded.entry;
    out->phdr_addr = phdr_vaddr + exe_bias;
    out->phdr_num = phnum;
    out->phdr_ent = phent;
    out->interp_base = ELF_INTERP_BASE;
    loaded.entry = interp_loaded.entry;
  }
  else if (image_type == 2)
  {
    if (!elf_load_user_image(image, image_size, address_space, &loaded))
    {
      last_spawn_error = "ELF image validation or mapping failed";
      return false;
    }
    heap_base = loaded.highest_address + USER_HEAP_GUARD_PAGES * PMM_PAGE_SIZE;
  }
  else
  {
    struct elf_dynamic_info dynamic;
    if (!elf_load_user_image_biased(image, image_size, address_space,
                                    ELF_PIE_DEFAULT_BASE, &loaded, &dynamic) ||
        !elf_apply_relative_relocs(address_space, &dynamic))
    {
      last_spawn_error = "ELF image validation or mapping failed";
      return false;
    }
    heap_base = loaded.highest_address + USER_HEAP_GUARD_PAGES * PMM_PAGE_SIZE;
  }
  uint64_t stack_base = USER_STACK_TOP - stack_pages * PMM_PAGE_SIZE;
  uint64_t stack_limit = USER_STACK_TOP - USER_STACK_MAX_PAGES * PMM_PAGE_SIZE;
  uint64_t heap_limit = stack_limit - USER_HEAP_GUARD_PAGES * PMM_PAGE_SIZE;
  if (heap_base >= heap_limit)
  {
    last_spawn_error = "ELF address range collides with user stack";
    return false;
  }
  if (!vmm_map_new_pages(address_space, stack_base, stack_pages,
                         VMM_PAGE_USER | VMM_PAGE_WRITABLE | VMM_PAGE_NX))
  {
    last_spawn_error = "cannot allocate user stack pages";
    return false;
  }
  out->entry = loaded.entry;
  out->heap_base = heap_base;
  out->heap_limit = heap_limit;
  out->stack_limit = stack_limit;
  out->stack_low = stack_base;
  return true;
}

static void assign_pid(struct process *process)
{
  process->pid = next_pid++;
  if (process->pid == 0)
    process->pid = next_pid++;
  for (;;)
  {
    struct process *hit = process_find_by_pid(process->pid);
    if (!hit || hit == process)
      break;
    process->pid = next_pid++;
    if (process->pid == 0)
      process->pid = next_pid++;
  }
}


static bool process_threads_stopped(const struct process *process)
{
  if (!scheduler_thread_stopped(process->thread_id))
    return false;
  if (process->exit_tid > 0 && !scheduler_thread_stopped(process->exit_tid))
    return false;
  return __atomic_load_n(&process->extra_threads, __ATOMIC_ACQUIRE) <= 0;
}

extern void arch_enter_user_frame(const uint64_t *frame);

static void fork_child_entry(void *argument)
{
  struct process *process = (struct process *)argument;
  mutex_lock(&process_mutex);
  process->state = PROCESS_RUNNING;
  mutex_unlock(&process_mutex);
  scheduler_leave_kernel();
  arch_enter_user_frame(process->fork_frame);
}

static void user_process_entry(void *argument)
{
  struct process *process = (struct process *)argument;
  mutex_lock(&process_mutex);
  process->state = PROCESS_RUNNING;
  mutex_unlock(&process_mutex);
  scheduler_leave_kernel();
  arch_enter_user(process->entry, process->user_stack_top);
}

void process_init(void)
{
  nsproxy_init();
  process_list = NULL;
  next_pid = 1;
  for (uint32_t i = 0; i < PHASH_SIZE; i++)
    phash_buckets[i] = NULL;
  klog(KLOG_OK, "process: dynamic table ready (limit=RAM)");
}

/* Кого убили за память и чей он ребёнок. Потом спросить будет не у кого:
 * процесса уже нет. Читает videod через /proc/oom_kills
 * Замок свой, потому что procfs под process_mutex ходить нельзя, там ABBA
 */
static struct process_oom_event oom_events[PROCESS_OOM_EVENTS];
static uint32_t oom_event_seq;
static spinlock_t oom_event_lock = SPINLOCK_INIT;

static void oom_event_record_locked(const struct process *victim)
{
  struct process_oom_event event = {.pid = victim->pid};
  strncpy(event.name, victim->name, sizeof(event.name) - 1);
  uint32_t parent = victim->parent_pid;
  for (uint32_t i = 0; i < PROCESS_OOM_PARENTS && parent; i++)
  {
    event.parents[i] = parent;
    const struct process *p = process_find_by_pid(parent);
    parent = p ? p->parent_pid : 0;
  }
  uint64_t flags = spin_lock_irqsave(&oom_event_lock);
  event.seq = ++oom_event_seq;
  oom_events[(event.seq - 1) % PROCESS_OOM_EVENTS] = event;
  spin_unlock_irqrestore(&oom_event_lock, flags);
}

uint32_t process_oom_events(struct process_oom_event *out, uint32_t capacity)
{
  uint64_t flags = spin_lock_irqsave(&oom_event_lock);
  uint32_t count = oom_event_seq < PROCESS_OOM_EVENTS ? oom_event_seq : PROCESS_OOM_EVENTS;
  if (count > capacity)
    count = capacity;
  for (uint32_t i = 0; i < count; i++)
    out[i] = oom_events[(oom_event_seq - count + i) % PROCESS_OOM_EVENTS];
  spin_unlock_irqrestore(&oom_event_lock, flags);
  return count;
}

/* Ну OOM выбрал жертву, мы её и валим
 * Живому SIGKILL, а если уже зомби то сами сносим нахуй
 */
uint32_t process_oom_kill(uint32_t pid)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *target = process_find_by_pid(pid);
  if (!target)
    return 0;
  if (target->pid == 1)
    return 0;
  if (target->state != PROCESS_EXITED)
  {
    if (signal_send_kernel(pid, SIGKILL) != 0)
      return 0;
    oom_event_record_locked(target);
    return pid;
  }
  if (!process_threads_stopped(target))
    return 0;
  int exiting_tid = target->thread_id;
  vmm_destroy_address_space(target->address_space);
  target->address_space = 0;
  scheduler_free_thread_by_id(exiting_tid);
  process_node_free(target);
  return pid;
}

/* Бежим по всем процессам и oom.c решает кого валить
 * Раньше был массив на 64 и кто не влез тот не жертва, ну бред же
 */
void process_oom_select(struct oom_candidate *best)
{
  MUTEX_SCOPE(&process_mutex);
  for (struct process *p = process_list; p; p = p->next)
  {
    if (p->state == PROCESS_FREE || p->state == PROCESS_EXITED)
      continue; // эти и так уже не жильцы
    struct oom_candidate candidate = {
        .pid = p->pid,
        .pages = __atomic_load_n(&p->oom_pages, __ATOMIC_RELAXED),
        .runtime_ms = scheduler_thread_runtime_ticks(p->thread_id),
        .is_system = p->pid == 1 || p->address_space == vmm_kernel_address_space() ||
                     __atomic_load_n(&p->exit_group, __ATOMIC_ACQUIRE),
    };
    oom_consider(best, &candidate);
  }
}

static uint32_t spawn_parent_pid(const struct process *self)
{
  struct process *current = process_current();
  if (current && current != self &&
      current->address_space != vmm_kernel_address_space())
    return current->pid;
  if (self->pid != 1 && process_find_by_pid(1))
    return 1;
  return 0;
}

static bool session_active;

static bool process_on_text_console(const struct process *process)
{
  int32_t pty_id;
  bool master;
  if (process->descriptors[0] < 0 || !ofd_pty_info(process->descriptors[0], &pty_id, &master) || master)
    return false;
  return pty_is_kernel(pty_id);
}
static uint32_t session_uid;
static uint32_t session_gid;
#define RESID_KEEP 0xFFFFFFFFu

static const struct
{
  const char *path;
  uint32_t capabilities;
} path_capabilities[] = {
    {"/sbin/installer", PROCESS_CAP_STORAGE_ADMIN},
    {"/usr/bin/disks", PROCESS_CAP_STORAGE_ADMIN},
    {"/bin/netd", PROCESS_CAP_NET_ADMIN | PROCESS_CAP_NET_BIND},
    {"/bin/dhcpc", PROCESS_CAP_NET_ADMIN | PROCESS_CAP_NET_BIND},
    {"/bin/resolved", PROCESS_CAP_NET_BIND},
    {"/bin/ntpd", PROCESS_CAP_NET_BIND | PROCESS_CAP_SYS_TIME},
};

uint32_t process_path_capabilities(const char *path)
{
  if (!path)
    return 0;
  for (uint32_t i = 0; i < sizeof(path_capabilities) / sizeof(path_capabilities[0]); i++)
    if (strcmp(path, path_capabilities[i].path) == 0)
      return path_capabilities[i].capabilities;
  return 0;
}

static uint32_t spawn_capabilities;
static char spawn_exe[PROCESS_EXE_CAPACITY];

int32_t process_spawn_elf(const void *image, uint64_t image_size,
                          const char *name, const char *command_line)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *parent = process_current();
  if (!oom_can_spawn())
  {
    last_spawn_error = "out of memory";
    klog(KLOG_WARN, "oom: spawn denied, kernel reserve kept");
    return -1;
  }
  struct process *process = allocate_process();
  if (!process)
  {
    last_spawn_error = "cannot allocate process descriptor";
    return -1;
  }
  process->address_space = vmm_create_address_space();
  if (!process->address_space)
  {
    last_spawn_error = "cannot create process address space";
    process_node_free(process);
    return -1;
  }
  struct built_image built;
  if (!build_user_image(image, image_size, process->address_space,
                        USER_STACK_PAGES, &built))
  {
    vmm_destroy_address_space(process->address_space);
    process->address_space = 0;
    process_node_free(process);
    return -1;
  }
  struct elf_load_result loaded = {.entry = built.entry};
  uint64_t heap_base = built.heap_base;
  uint64_t heap_limit = built.heap_limit;
  assign_pid(process);
  phash_insert(process);
  {
    uint64_t initial_user_pages = vmm_user_page_count(process->address_space);
    if (!oom_charge(process, initial_user_pages))
    {
      last_spawn_error = "out of memory";
      klogf(KLOG_WARN, "oom: spawn pid charge denied pages=%llu",
            (unsigned long long)initial_user_pages);
      vmm_destroy_address_space(process->address_space);
      process->address_space = 0;
      process_node_free(process);
      return -1;
    }
  }
  process->parent_pid = spawn_parent_pid(process);
  process->state = PROCESS_READY;
  process->entry = loaded.entry;
  process->user_stack_top = USER_STACK_TOP - 24;
  process->heap_base = heap_base;
  process->heap_break = heap_base;
  process->heap_mapped_end = heap_base;
  process->heap_limit = heap_limit;
  process->mmap_cursor = MMAP_BASE;
  process->stack_limit = built.stack_limit;
  process->stack_low = built.stack_low;
  environment_initialize(process, parent);
  if (parent)
    memcpy(process->cwd, parent->cwd, sizeof(process->cwd));
  exe_set(process, spawn_exe);
  spawn_exe[0] = '\0';
  process->sig_blocked = 0;
  process->ruid = process->euid = process->suid = parent ? parent->euid : 0;
  process->rgid = process->egid = process->sgid = parent ? parent->egid : 0;
  if (session_active && parent && parent->euid == 0 && parent->pid != 1 &&
      !process_on_text_console(parent))
  {
    process->ruid = process->euid = process->suid = session_uid;
    process->rgid = process->egid = process->sgid = session_gid;
  }
  if (command_line)
  {
    strncpy(process->command_line, command_line,
            sizeof(process->command_line) - 1);
    process->command_line[sizeof(process->command_line) - 1] = '\0';
  }
  strncpy(process->name, name ? name : "process", sizeof(process->name) - 1);
  process->capabilities |= spawn_capabilities;
  spawn_capabilities = 0;
  if (built.interp)
  {
    const char *execfn = name ? name : "process";
    uint64_t data_start =
        (USER_STACK_TOP - interp_data_bytes(execfn)) & ~15ULL;
    uint64_t sp = (data_start - 24 - AUXV_BYTES) & ~15ULL;
    uint64_t head[3] = {0, 0, 0};
    if (!write_user_bytes(process->address_space, sp, head, sizeof(head)) ||
        !write_interp_stack(process->address_space, &built, sp, 3, data_start,
                            execfn, process->ruid, process->euid, process->rgid,
                            process->egid))
    {
      last_spawn_error = "cannot build interpreter stack";
      vmm_destroy_address_space(process->address_space);
      process->address_space = 0;
      process_node_free(process);
      return -1;
    }
    process->user_stack_top = sp - 8;
  }
  process->thread_id = scheduler_create_user_thread(
      user_process_entry, process, process->name, USER_PROCESS_PRIORITY, -1,
      process->address_space, process);
  if (process->thread_id < 0)
  {
    last_spawn_error = "cannot create initial process thread";
    vmm_destroy_address_space(process->address_space);
    process->address_space = 0;
    process_node_free(process);
    return -1;
  }
  klogf(KLOG_OK, "process: pid=%u name=%s entry=0x%llx cr3=0x%llx",
        process->pid, process->name, process->entry, process->address_space);
  return (int32_t)process->pid;
}

int32_t process_fork(const struct syscall_regs *regs)
{
  return process_fork_ns(regs, 0);
}

int32_t process_fork_ns(const struct syscall_regs *regs, uint32_t ns_flags)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *parent = process_current();
  if (!parent || !process_current_is_user() || !regs)
    return -1;
  if (!oom_can_spawn())
  {
    klog(KLOG_WARN, "oom: fork denied, kernel reserve kept");
    return -1;
  }
  struct process *child = allocate_process();
  if (!child)
    return -1;
  if (ns_flags)
  {
    struct nsproxy *proxy;
    int32_t status = nsproxy_unshare(parent->nsproxy, ns_flags, &proxy);
    if (status < 0)
    {
      process_node_free(child);
      return status;
    }
    nsproxy_put(child->nsproxy);
    child->nsproxy = proxy;
  }
  child->address_space = vmm_clone_address_space(parent->address_space);
  if (!child->address_space)
  {
    process_node_free(child);
    return -1;
  }
  assign_pid(child);
  phash_insert(child);
  uint64_t pages = vmm_user_page_count(child->address_space);
  if (!oom_charge_shared(child, pages))
  {
    klogf(KLOG_WARN, "oom: fork pid charge denied pages=%llu",
          (unsigned long long)pages);
    vmm_destroy_address_space(child->address_space);
    child->address_space = 0;
    process_node_free(child);
    return -1;
  }
  child->parent_pid = parent->pid;
  child->entry = parent->entry;
  child->user_stack_top = parent->user_stack_top;
  child->heap_base = parent->heap_base;
  child->heap_break = parent->heap_break;
  child->heap_mapped_end = parent->heap_mapped_end;
  child->heap_limit = parent->heap_limit;
  child->mmap_cursor = parent->mmap_cursor;
  child->capabilities = parent->capabilities;
  child->ruid = parent->ruid;
  child->euid = parent->euid;
  child->suid = parent->suid;
  child->rgid = parent->rgid;
  child->egid = parent->egid;
  child->sgid = parent->sgid;
  trace_fork(parent, child);
  memcpy(child->environment, parent->environment, sizeof(child->environment));
  memcpy(child->command_line, parent->command_line,
         sizeof(child->command_line));
  memcpy(child->name, parent->name, sizeof(child->name));
  memcpy(child->cwd, parent->cwd, sizeof(child->cwd));
  memcpy(child->exe, parent->exe, sizeof(child->exe));
  child->stack_limit = parent->stack_limit;
  child->stack_low = parent->stack_low;
  if (!signal_clone(child, parent))
  {
    vmm_destroy_address_space(child->address_space);
    child->address_space = 0;
    process_node_free(child);
    return -1;
  }
  if (parent->vmas)
  {
    child->vmas = vma_table_clone(parent->vmas);
    if (!child->vmas)
    {
      vmm_destroy_address_space(child->address_space);
      child->address_space = 0;
      process_node_free(child);
      return -1;
    }
  }
  fd_clone(child, parent);
  memcpy(child->fork_frame, regs, sizeof(child->fork_frame));
  child->fork_frame[14] = 0;
  child->state = PROCESS_READY;
  child->thread_id = scheduler_create_forked_thread(
      fork_child_entry, child, child->name, USER_PROCESS_PRIORITY, -1,
      child->address_space, child);
  if (child->thread_id < 0)
  {
    fd_close_all(child);
    vmm_destroy_address_space(child->address_space);
    child->address_space = 0;
    process_node_free(child);
    return -1;
  }
  klogf(KLOG_OK, "process: fork pid=%u ppid=%u name=%s", child->pid,
        child->parent_pid, child->name);
  return (int32_t)child->pid;
}

int32_t process_spawn_module(const char *path, const char *command_line)
{
  MUTEX_SCOPE(&process_mutex);
  last_spawn_error = "unknown process load failure";
  const char *module_path = path;
  if (!path)
  {
    last_spawn_error = "process path is null";
    klog(KLOG_ERROR, "process: spawn requested with no path");
    return -1;
  }

  const char *name = path;
  for (const char *cursor = path; *cursor; cursor++)
  {
    if (*cursor == '/' && cursor[1])
      name = cursor + 1;
  }

  /* Initramfs files already reside in kernel-readable memory. Loading the
     ELF directly avoids allocating a VFS handle and a second contiguous
     copy of the executable during the memory-constrained boot phase. */
  const void *initramfs_image = 0;
  uint32_t initramfs_size = 0;
  char canonical[512];
  const char *resolved = canonical_path(path, canonical, sizeof(canonical));
  spawn_capabilities = process_path_capabilities(resolved);
  strncpy(spawn_exe, resolved, sizeof(spawn_exe) - 1);
  spawn_exe[sizeof(spawn_exe) - 1] = '\0';
  if (program_alias_resolve(path, &module_path) && module_path)
    spawn_capabilities |= process_path_capabilities(module_path);
  module_path = path;
  struct file_stat_info disk = {0};
  bool on_disk = vfs_root_on_disk() && vfs_stat(resolved, &disk) >= 0 && !disk.is_directory && disk.size;
  if (!on_disk && initramfs_find(resolved, &initramfs_image, &initramfs_size))
    return process_spawn_elf(initramfs_image, initramfs_size, name,
                             command_line);
  if (!on_disk && program_alias_resolve(path, &module_path) &&
      initramfs_find(module_path, &initramfs_image, &initramfs_size))
    return process_spawn_elf(initramfs_image, initramfs_size, name,
                             command_line);

  int32_t fd = vfs_open(path);
  const char *used_path = (fd >= 0) ? path : 0;
  if (fd < 0 && module_path && module_path != path)
  {
    fd = vfs_open(module_path);
    if (fd >= 0)
      used_path = module_path;
  }
  if (fd < 0)
  {
    last_spawn_error = fd == FS_ERROR_NO_SPACE
                           ? "VFS cannot allocate a file handle"
                           : "executable not found in initramfs or VFS";
    klogf(KLOG_ERROR, "process: cannot open %s (vfs=%d, root=%s)", path, fd,
          vfs_root_device_name());
    return -1;
  }
  {
    struct file_stat_info st = {0};
    uint64_t blob_size = 0;
    if (used_path && vfs_stat(used_path, &st) >= 0)
      blob_size = st.size;
    if (!blob_size || blob_size > 64ULL * 1024ULL * 1024ULL)
    {
      last_spawn_error = "invalid executable size in initramfs";
      klogf(KLOG_ERROR, "process: invalid size for %s: %llu", used_path,
            (unsigned long long)blob_size);
      vfs_close(fd);
      return -1;
    }
    uint64_t pages = (blob_size + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
    uint64_t phys = pmm_allocate_contiguous(pages);
    if (phys)
    {
      uint8_t *vbuf = (uint8_t *)pmm_physical_to_virtual(phys);
      uint64_t done = 0;
      int32_t failed = 0;
      while (done < blob_size)
      {
        uint64_t left = blob_size - done;
        uint32_t want = left > 1048576 ? 1048576 : (uint32_t)left;
        int32_t got = vfs_read(fd, vbuf + done, want);
        if (got <= 0)
        {
          last_spawn_error = "short read from initramfs";
          klogf(KLOG_ERROR, "process: read %s failed at %llu/%llu (vfs=%d)",
                used_path, (unsigned long long)done,
                (unsigned long long)blob_size, got);
          failed = 1;
          break;
        }
        done += (uint64_t)got;
      }
      vfs_close(fd);
      if (!failed)
      {
        int32_t pid = process_spawn_elf(vbuf, done, name, command_line);
        pmm_free_contiguous(phys, pages);
        if (pid < 0)
          klogf(KLOG_ERROR, "process: ELF load failed for %s (%llu bytes)",
                used_path, (unsigned long long)done);
        return pid;
      }
      pmm_free_contiguous(phys, pages);
      return -1;
    }
    klogf(KLOG_ERROR, "process: cannot allocate %llu pages for %s",
          (unsigned long long)pages, used_path);
    last_spawn_error = "cannot allocate executable read buffer";
    vfs_close(fd);
  }
  return -1;
}

int32_t process_spawn_service(void (*entry)(void *arg), void *arg,
                              const char *name, uint8_t priority,
                              int16_t affinity, uint8_t qos,
                              uint32_t capabilities)
{
  if (!entry || !name)
    return -1;
  MUTEX_SCOPE(&process_mutex);
  if (!oom_can_spawn())
  {
    last_spawn_error = "out of memory";
    return -1;
  }
  struct process *process = allocate_process();
  if (!process)
  {
    last_spawn_error = "cannot allocate process descriptor";
    return -1;
  }
  nsproxy_put(process->nsproxy);
  process->nsproxy = nsproxy_get(&init_nsproxy);
  process->pid = next_pid++;
  if (process->pid == 0)
    process->pid = next_pid++;
  for (;;)
  {
    struct process *hit = process_find_by_pid(process->pid);
    if (!hit || hit == process)
      break;
    process->pid = next_pid++;
    if (process->pid == 0)
      process->pid = next_pid++;
  }
  phash_insert(process);
  struct process *init = process_find_by_pid(1);
  process->parent_pid = init ? 1 : 0;
  process->state = PROCESS_RUNNING;
  process->entry = (uint64_t)(uintptr_t)entry;
  process->address_space = vmm_kernel_address_space();
  process->capabilities = capabilities;
  process->ruid = process->euid = process->suid = 0;
  process->rgid = process->egid = process->sgid = 0;
  strncpy(process->name, name, sizeof(process->name) - 1);
  process->name[sizeof(process->name) - 1] = '\0';
  environment_initialize(process, init);
  int32_t tid = scheduler_create_service_thread(
      entry, arg, process->name, priority, affinity, process->address_space,
      process);
  if (tid < 0)
  {
    last_spawn_error = "cannot create service thread";
    process_node_free(process);
    return -1;
  }
  process->thread_id = tid;
  scheduler_set_qos(tid, qos);
  klogf(KLOG_OK, "process: pid=%u ppid=%u service=%s entry=0x%llx",
        process->pid, process->parent_pid, process->name, process->entry);
  return (int32_t)process->pid;
}

static int32_t process_wait_step(uint32_t pid, int32_t *status, bool nohang,
                                 bool *done, bool *exiting)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *target = process_find_by_pid(pid);
  if (!target)
    return -1;
  int32_t caller = process_current_pid();
  if (caller > 0 && target->parent_pid != (uint32_t)caller)
    return -1;
  if (target->state == PROCESS_EXITED && process_threads_stopped(target))
  {
    if (status)
      *status = target->exit_code;
    int exiting_tid = target->thread_id;
    vmm_destroy_address_space(target->address_space);
    target->address_space = 0;
    scheduler_free_thread_by_id(exiting_tid);
    process_node_free(target);
    return (int32_t)pid;
  }
  if (nohang)
    return 0;
  int32_t waiter = scheduler_current_tid();
  if (waiter < 0 ||
      (target->waiter_thread_id >= 0 && target->waiter_thread_id != waiter))
    return -1;
  target->waiter_thread_id = waiter;
  *exiting = target->state == PROCESS_EXITED;
  *done = false;
  return 0;
}

int32_t process_wait(uint32_t pid, int32_t *status, bool nohang)
{
  if (!pid)
    return -1;
  bool watch_exit = false;
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    if (watch_exit)
      wait_queue_add(scheduler_exit_queue(), &entry);
    bool done = true;
    bool exiting = false;
    int32_t result = process_wait_step(pid, status, nohang, &done, &exiting);
    if (!done && (watch_exit || !exiting))
      (void)wait_entry_block(&entry, WAIT_FOREVER);
    if (watch_exit)
      wait_queue_remove(scheduler_exit_queue(), &entry);
    if (done)
      return result;
    watch_exit = exiting;
  }
}

struct process *process_current(void)
{
  struct thread *thread = scheduler_current_thread();
  return thread ? thread->process : 0;
}

int32_t process_current_pid(void)
{
  struct process *process = process_current();
  return process ? (int32_t)process->pid : 0;
}

int32_t process_parent_pid(uint32_t pid)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_find_by_pid(pid);
  if (!process)
    return -1;
  return (int32_t)process->parent_pid;
}

bool process_current_is_user(void)
{
  struct thread *thread = scheduler_current_thread();
  return thread && thread->user_mode;
}

bool process_has_capability(uint32_t capability)
{
  struct process *process = process_current();
  return !process || (process->capabilities & capability) == capability;
}

uint64_t process_current_address_space(void)
{
  struct process *process = process_current();
  return process ? process->address_space : vmm_kernel_address_space();
}

uint64_t process_heap_grow(uint64_t size)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user())
    return 0;
  if (!size)
    return process->heap_break;
  if (size > process->heap_limit - process->heap_break)
    return 0;
  uint64_t previous_break = process->heap_break;
  uint64_t requested_break = previous_break + size;
  uint64_t requested_mapping =
      (requested_break + PMM_PAGE_SIZE - 1) & ~(PMM_PAGE_SIZE - 1);
  uint64_t need_pages =
      (requested_mapping > process->heap_mapped_end)
          ? (requested_mapping - process->heap_mapped_end + PMM_PAGE_SIZE - 1) /
                PMM_PAGE_SIZE
          : 0;
  if (need_pages && !oom_charge(process, need_pages))
  {
    klogf(KLOG_WARN, "oom: heap grow denied pid=%u pages=%llu", process->pid,
          (unsigned long long)need_pages);
    return 0;
  }
  uint64_t mapped_pages = 0;
  while (process->heap_mapped_end < requested_mapping)
  {
    if (!vmm_map_new_pages(process->address_space, process->heap_mapped_end, 1,
                           VMM_PAGE_USER | VMM_PAGE_WRITABLE | VMM_PAGE_NX))
    {
      if (mapped_pages < need_pages)
        oom_uncharge(process, need_pages - mapped_pages);
      klogf(KLOG_WARN, "oom: heap map denied pid=%u", process->pid);
      return 0;
    }
    process->heap_mapped_end += PMM_PAGE_SIZE;
    mapped_pages++;
  }
  process->heap_break = requested_break;
  return previous_break;
}

static uint64_t mmap_prot_flags(uint64_t prot)
{
  if (!(prot & MMAP_PROT_MASK))
    return 0;
  uint64_t flags = VMM_PAGE_USER;
  if (prot & KMAP_PROT_WRITE)
    flags |= VMM_PAGE_WRITABLE;
  if (!(prot & KMAP_PROT_EXEC))
    flags |= VMM_PAGE_NX;
  return flags;
}

static bool mmap_range_ok(const struct process *process, uint64_t address,
                          uint64_t pages)
{
  if ((address & (PMM_PAGE_SIZE - 1)) || address < MMAP_MIN_FIXED || !pages)
    return false;
  if (pages > USER_STACK_TOP / PMM_PAGE_SIZE)
    return false;
  uint64_t end = address + pages * PMM_PAGE_SIZE;
  if (end < address)
    return false;
  uint64_t stack_floor = process->stack_limit
                             ? process->stack_limit
                             : USER_STACK_TOP - USER_STACK_MAX_PAGES * PMM_PAGE_SIZE;
  if (end > stack_floor)
    return false;
  if (address < process->heap_mapped_end && end > process->heap_base)
    return false;
  return true;
}

static uint64_t mmap_cursor_get(struct process *process)
{
  if (process->mmap_cursor < MMAP_BASE || process->mmap_cursor > MMAP_END)
    process->mmap_cursor = MMAP_BASE;
  return process->mmap_cursor;
}

static bool mmap_length_pages(uint64_t length, uint64_t *pages)
{
  if (!length || length > MMAP_END - MMAP_BASE)
    return false;
  *pages = (length + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
  return true;
}

static bool process_vmas_ensure(struct process *process)
{
  if (!process->vmas)
    process->vmas = vma_table_create();
  return process->vmas != NULL;
}

static int mmap_vma_insert(struct process *process, uint64_t base,
                           uint64_t bytes, uint64_t prot, int32_t shm,
                           uint64_t offset_pages)
{
  if (shm >= 0)
    return vma_map_shm(process->vmas, base, base + bytes, (uint32_t)prot, shm,
                       offset_pages);
  return vma_map(process->vmas, base, base + bytes, (uint32_t)prot);
}

int64_t process_mmap_shared(uint64_t address, uint64_t length, uint64_t prot,
                            uint64_t flags, int32_t shm, uint64_t offset_pages)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user())
    return -KERR_PERM;
  uint64_t pages;
  if ((prot & ~MMAP_PROT_MASK) || !mmap_length_pages(length, &pages))
    return -KERR_INVAL;
  if (!process_vmas_ensure(process))
    return -KERR_NOMEM;
  uint64_t bytes = pages * PMM_PAGE_SIZE;
  uint64_t base;
  if (flags & KMAP_FIXED)
  {
    if (!mmap_range_ok(process, address, pages))
      return -KERR_INVAL;
    base = address;
    int status = mmap_vma_insert(process, base, bytes, prot, shm, offset_pages);
    if (status < 0)
      return status;
    uint64_t freed = vmm_unmap_range(process->address_space, base, pages);
    if (freed)
      oom_uncharge(process, freed);
  }
  else
  {
    uint64_t cursor = mmap_cursor_get(process);
    base = vma_find_gap(process->vmas, bytes, cursor, MMAP_END);
    if (!base)
      base = vma_find_gap(process->vmas, bytes, MMAP_BASE, MMAP_END);
    if (!base)
      return -KERR_NOMEM;
    int status = mmap_vma_insert(process, base, bytes, prot, shm, offset_pages);
    if (status < 0)
      return status;
    if (__atomic_load_n(&process->absorbing, __ATOMIC_SEQ_CST))
      (void)vmm_unmap_range(process->address_space, base, pages);
  }
  if (base >= MMAP_BASE && base + bytes <= MMAP_END)
    process->mmap_cursor = base + bytes;
  return (int64_t)base;
}

int64_t process_map_device(uint64_t physical, uint64_t length, bool write_combine)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user())
    return -KERR_PERM;
  uint64_t pages;
  if ((physical & (PMM_PAGE_SIZE - 1)) || !mmap_length_pages(length, &pages))
    return -KERR_INVAL;
  if (!process_vmas_ensure(process))
    return -KERR_NOMEM;
  uint64_t bytes = pages * PMM_PAGE_SIZE;
  uint64_t cursor = mmap_cursor_get(process);
  uint64_t base = vma_find_gap(process->vmas, bytes, cursor, MMAP_END);
  if (!base)
    base = vma_find_gap(process->vmas, bytes, MMAP_BASE, MMAP_END);
  if (!base)
    return -KERR_NOMEM;
  int status = mmap_vma_insert(process, base, bytes,
                               KMAP_PROT_READ | KMAP_PROT_WRITE, -1, 0);
  if (status < 0)
    return status;
  if (!vmm_map_device_range(process->address_space, base, physical, pages,
                            VMM_PAGE_WRITABLE | VMM_PAGE_NX |
                                (write_combine ? arch_pat_wc_bits() : 0)))
  {
    (void)vma_unmap(process->vmas, base, base + bytes);
    return -KERR_NOMEM;
  }
  if (base >= MMAP_BASE && base + bytes <= MMAP_END)
    process->mmap_cursor = base + bytes;
  return (int64_t)base;
}

int64_t process_madvise(uint64_t address, uint64_t length, uint64_t advice)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user())
    return -KERR_PERM;
  if (address & (PMM_PAGE_SIZE - 1))
    return -KERR_INVAL;
  if (!length)
    return 0;
  uint64_t pages;
  if (!mmap_length_pages(length, &pages))
    return -KERR_INVAL;
  if (advice != KMADV_DONTNEED)
    return 0;
  if (!mmap_range_ok(process, address, pages))
    return -KERR_INVAL;
  uint64_t end = address + pages * PMM_PAGE_SIZE;
  if (!process->vmas || vma_range_free(process->vmas, address, end))
    return -KERR_NOMEM;
  uint64_t freed = vmm_unmap_range(process->address_space, address, pages);
  if (freed)
    oom_uncharge(process, freed);
  return 0;
}

int64_t process_mmap(uint64_t address, uint64_t length, uint64_t prot,
                     uint64_t flags)
{
  return process_mmap_shared(address, length, prot, flags, -1, 0);
}

int64_t process_munmap(uint64_t address, uint64_t length)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user())
    return -KERR_PERM;
  uint64_t pages;
  if (!mmap_length_pages(length, &pages) ||
      !mmap_range_ok(process, address, pages))
    return -KERR_INVAL;
  uint64_t end = address + pages * PMM_PAGE_SIZE;
  int status = vma_unmap(process->vmas, address, end);
  if (status < 0)
    return status;
  uint64_t freed = vmm_unmap_range(process->address_space, address, pages);
  if (freed)
    oom_uncharge(process, freed);
  if (address >= MMAP_BASE && address < process->mmap_cursor)
    process->mmap_cursor = address;
  return 0;
}

int64_t process_mprotect(uint64_t address, uint64_t length, uint64_t prot)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user())
    return -KERR_PERM;
  uint64_t pages;
  if ((prot & ~MMAP_PROT_MASK) || !mmap_length_pages(length, &pages) ||
      !mmap_range_ok(process, address, pages))
    return -KERR_INVAL;
  uint64_t end = address + pages * PMM_PAGE_SIZE;
  uint64_t flags = mmap_prot_flags(prot);
  if (process->vmas && !vma_range_free(process->vmas, address, end))
  {
    int status = vma_set_prot(process->vmas, address, end, (uint32_t)prot);
    if (status < 0)
      return status;
  }
  else if (vmm_present_count(process->address_space, address, pages) != pages)
  {
    return -KERR_NOMEM;
  }
  if (!vmm_protect_range(process->address_space, address, pages, flags, false))
    return -KERR_NOMEM;
  return 0;
}

int64_t process_mremap(uint64_t address, uint64_t old_length,
                       uint64_t new_length, uint64_t flags)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user())
    return -KERR_PERM;
  uint64_t old_pages, new_pages;
  if (!mmap_length_pages(old_length, &old_pages) ||
      !mmap_length_pages(new_length, &new_pages) ||
      !mmap_range_ok(process, address, old_pages))
    return -KERR_INVAL;
  uint64_t old_end = address + old_pages * PMM_PAGE_SIZE;
  uint32_t prot = 0;
  uint64_t area_start = 0;
  uint64_t area_end = 0;
  if (!process->vmas ||
      !vma_lookup(process->vmas, address, &prot, &area_start, &area_end) ||
      area_end < old_end)
    return -KERR_INVAL;
  int32_t shm = -1;
  uint64_t shm_offset = 0;
  if (!vma_lookup_shm(process->vmas, address, &shm, &shm_offset))
    shm = -1;
  if (new_pages == old_pages)
    return (int64_t)address;
  if (new_pages < old_pages)
  {
    uint64_t cut = address + new_pages * PMM_PAGE_SIZE;
    int status = vma_unmap(process->vmas, cut, old_end);
    if (status < 0)
      return status;
    uint64_t freed = vmm_unmap_range(process->address_space, cut,
                                     old_pages - new_pages);
    if (freed)
      oom_uncharge(process, freed);
    return (int64_t)address;
  }
  uint64_t extra = new_pages - old_pages;
  uint64_t new_end = address + new_pages * PMM_PAGE_SIZE;
  if (new_end > old_end && mmap_range_ok(process, old_end, extra) &&
      vma_range_free(process->vmas, old_end, new_end))
  {
    int status = mmap_vma_insert(process, old_end, new_end - old_end, prot, shm,
                                 shm_offset + old_pages);
    if (status < 0)
      return status;
    return (int64_t)address;
  }
  if (!(flags & KMAP_REMAP_MAYMOVE))
    return -KERR_NOMEM;
  uint64_t bytes = new_pages * PMM_PAGE_SIZE;
  uint64_t cursor = mmap_cursor_get(process);
  uint64_t target = vma_find_gap(process->vmas, bytes, cursor, MMAP_END);
  if (!target)
    target = vma_find_gap(process->vmas, bytes, MMAP_BASE, MMAP_END);
  if (!target)
    return -KERR_NOMEM;
  int status = mmap_vma_insert(process, target, bytes, prot, shm, shm_offset);
  if (status < 0)
    return status;
  uint64_t map_flags = mmap_prot_flags(prot);
  uint64_t moved = 0;
  bool failed = false;
  for (uint64_t page = 0; shm < 0 && page < old_pages && !failed; page++)
  {
    uint64_t source = address + page * PMM_PAGE_SIZE;
    if (!vmm_present_count(process->address_space, source, 1))
      continue;
    uint64_t destination = target + page * PMM_PAGE_SIZE;
    if (!oom_charge(process, 1))
    {
      failed = true;
      break;
    }
    if (!vmm_map_new_pages(process->address_space, destination, 1,
                           map_flags ? map_flags
                                     : (VMM_PAGE_USER | VMM_PAGE_NX)))
    {
      oom_uncharge(process, 1);
      failed = true;
      break;
    }
    moved++;
    vmm_swap_pause();
    memcpy(pmm_physical_to_virtual(
               vmm_translate(process->address_space, destination)),
           pmm_physical_to_virtual(
               vmm_translate(process->address_space, source)),
           PMM_PAGE_SIZE);
    vmm_swap_resume();
    if (!map_flags)
      vmm_protect_range(process->address_space, destination, 1, 0, false);
  }
  if (failed)
  {
    uint64_t freed = vmm_unmap_range(process->address_space, target, new_pages);
    if (freed)
      oom_uncharge(process, freed);
    vma_unmap(process->vmas, target, target + bytes);
    return -KERR_NOMEM;
  }
  vma_unmap(process->vmas, address, old_end);
  uint64_t freed = vmm_unmap_range(process->address_space, address, old_pages);
  if (freed)
    oom_uncharge(process, freed);
  (void)moved;
  if (target >= MMAP_BASE && target + bytes <= MMAP_END)
    process->mmap_cursor = target + bytes;
  return (int64_t)target;
}

#define LAZY_FAULT_WAIT_ATTEMPTS 300
#define LAZY_FAULT_WAIT_MS 10

static bool fault_killed(const struct process *process)
{
  return (__atomic_load_n(&process->sig_pending, __ATOMIC_ACQUIRE) &
          (1ULL << (SIGKILL - 1))) != 0;
}

static bool fault_wait_for_memory(struct process *process, bool user)
{
  bool charged = false;
  scheduler_enter_kernel();
  for (int attempt = 0; attempt < LAZY_FAULT_WAIT_ATTEMPTS; attempt++)
  {
    if (fault_killed(process))
      break;
    if (oom_charge(process, 1))
    {
      charged = true;
      break;
    }
    if (fault_killed(process))
      break;
    scheduler_sleep(LAZY_FAULT_WAIT_MS);
  }
  if (!charged && user && fault_killed(process))
    process_exit_signal(SIGKILL);
  scheduler_leave_kernel();
  return charged;
}

static int lazy_map_page(struct process *process, uint64_t page,
                         uint64_t error)
{
  struct vma_table *table = process->vmas;
  uint32_t prot = 0;
  if (!table || !vma_lookup(table, page, &prot, NULL, NULL) || !prot)
    return 0;
  if ((error & 2) && !(prot & KMAP_PROT_WRITE))
    return 0;
  if ((error & 16) && !(prot & KMAP_PROT_EXEC))
    return 0;
  if (!oom_charge_quiet(process, 1) && !fault_wait_for_memory(process, (error & 4) != 0))
    return -1;
  int mapped;
  int32_t shm_id;
  uint64_t shm_index;
  if (vma_lookup_shm(table, page, &shm_id, &shm_index))
  {
    uint64_t frame = shm_page(shm_id, shm_index);
    if (!frame)
    {
      oom_uncharge(process, 1);
      return 0;
    }
    mapped = vmm_map_shared_page(process->address_space, page, frame,
                                 mmap_prot_flags(prot));
    if (mapped != 1)
      pmm_free_page(frame);
  }
  else
  {
    mapped = vmm_map_zero_page(process->address_space, page,
                               mmap_prot_flags(prot));
  }
  if (mapped != 1)
  {
    oom_uncharge(process, 1);
    return mapped == 0 ? 1 : -1;
  }
  uint32_t current = 0;
  if (!vma_lookup(table, page, &current, NULL, NULL))
  {
    uint64_t freed = vmm_unmap_range(process->address_space, page, 1);
    if (freed)
      oom_uncharge(process, freed);
    return 0;
  }
  if (current != prot)
    vmm_protect_range(process->address_space, page, 1,
                      mmap_prot_flags(current), false);
  return 1;
}

bool process_fault_past_object(uint64_t address)
{
  struct process *process = process_current();
  int32_t shm;
  uint64_t index;
  if (!process || !process->vmas ||
      !vma_lookup_shm(process->vmas, address, &shm, &index))
    return false;
  return index >= (shm_size(shm) + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
}

static void fault_kill_starved(struct process *process, uint64_t address)
{
  klogf(KLOG_WARN, "oom: pid=%u got no page for 0x%llx, killed",
        process->pid, (unsigned long long)address);
  mutex_lock(&process_mutex);
  oom_event_record_locked(process);
  mutex_unlock(&process_mutex);
  process_exit_signal(SIGKILL);
}

void process_prepare_cow(uint64_t address, uint64_t error)
{
  if ((error & 7) != 7 || oom_user_can_alloc(1))
    return;
  struct process *process = process_current();
  if (!process || !process_current_is_user() ||
      !vmm_page_is_cow(process->address_space, address))
    return;
  if (fault_wait_for_memory(process, true))
    oom_uncharge(process, 1);
  else
    fault_kill_starved(process, address);
}

void process_fault_begin(void)
{
  struct thread *self = scheduler_current_thread();
  if (self)
    self->checked_start = self->checked_end = 0;
}

static void fault_note_checked(uint64_t address, uint64_t size)
{
  struct thread *self = scheduler_current_thread();
  if (!self)
    return;
  if (!self->checked_end || address < self->checked_start)
    self->checked_start = address;
  if (address + size > self->checked_end)
    self->checked_end = address + size;
}

bool process_absorb_fault(uint64_t address, uint64_t error)
{
  struct thread *self = scheduler_current_thread();
  struct process *process = process_current();
  bool write = (error & 2) != 0;
  if (!self || !process || !process_current_is_user() || (error & 0x1C) ||
      ((error & 1) && !write) || address < self->checked_start ||
      address >= self->checked_end)
    return false;
  uint64_t page = address & ~(PMM_PAGE_SIZE - 1);
  if (!self->absorb_end)
  {
    __atomic_fetch_add(&process->absorbing, 1, __ATOMIC_SEQ_CST);
    self->absorb_space = process->address_space;
    self->absorb_start = page;
    self->absorb_end = page + PMM_PAGE_SIZE;
  }
  if (page < self->absorb_start)
    self->absorb_start = page;
  if (page + PMM_PAGE_SIZE > self->absorb_end)
    self->absorb_end = page + PMM_PAGE_SIZE;
  if (error & 1)
    self->absorb_protected = true;
  if (!vmm_absorb_fault(process->address_space, page, write, &self->absorb_sink))
    return false;
  uint32_t prot = 0;
  if (!(error & 1) && self->absorb_retry != page + 1 &&
      vma_lookup(process->vmas, page, &prot, NULL, NULL) &&
      (prot & (write ? KMAP_PROT_WRITE : MMAP_PROT_MASK)))
  {
    self->absorb_retry = page + 1;
    vmm_release_absorbed(process->address_space, page, page + PMM_PAGE_SIZE,
                         self->absorb_sink);
  }
  return true;
}

bool process_fault_finish(void)
{
  struct thread *self = scheduler_current_thread();
  if (!self)
    return false;
  self->checked_start = self->checked_end = 0;
  if (!self->absorb_end)
    return false;
  struct process *process = process_current();
  uint64_t start = self->absorb_start;
  uint64_t end = self->absorb_end;
  uint64_t sink = self->absorb_sink;
  bool same_space = process && process->address_space == self->absorb_space;
  if (sink && same_space)
    vmm_release_absorbed(process->address_space, start, end, sink);
  if (self->absorb_protected && same_space)
  {
    mutex_lock(&process_mutex);
    for (uint64_t page = start; page < end;)
    {
      uint32_t prot = 0;
      uint64_t area_end = 0;
      if (!vma_lookup(process->vmas, page, &prot, NULL, &area_end))
      {
        page += PMM_PAGE_SIZE;
        continue;
      }
      if (area_end > end)
        area_end = end;
      vmm_protect_range(process->address_space, page,
                        (area_end - page) / PMM_PAGE_SIZE,
                        mmap_prot_flags(prot), false);
      page = area_end;
    }
    mutex_unlock(&process_mutex);
  }
  if (sink)
    pmm_free_page(sink);
  self->absorb_start = self->absorb_end = 0;
  self->absorb_sink = self->absorb_space = self->absorb_retry = 0;
  self->absorb_protected = false;
  if (process)
    __atomic_fetch_sub(&process->absorbing, 1, __ATOMIC_SEQ_CST);
  return true;
}

bool process_handle_lazy_fault(uint64_t address, uint64_t error)
{
  struct process *process = process_current();
  if (!process || !process->vmas || address >= 0x0000800000000000ULL)
    return false;
  if (!process_current_is_user() && !(error & 4))
    return false;
  int status = lazy_map_page(process, address & ~(PMM_PAGE_SIZE - 1), error);
  if (status == -1 && (error & 4))
    fault_kill_starved(process, address);
  return status == 1;
}

static void sibling_entry(void *argument)
{
  (void)argument;
  struct thread *self = scheduler_current_thread();
  scheduler_leave_kernel();
  arch_enter_user_frame(self->user_frame);
}

static void thread_die(struct process *process, struct thread *self)
    __attribute__((noreturn));

static void thread_die(struct process *process, struct thread *self)
{
  (void)process_fault_finish();
  if (self && (int32_t)self->id != process->thread_id)
    __atomic_fetch_sub(&process->extra_threads, 1, __ATOMIC_ACQ_REL);
  scheduler_exit();
  __builtin_unreachable();
}

bool process_exit_pending(void)
{
  struct process *process = process_current();
  return process && __atomic_load_n(&process->exit_group, __ATOMIC_ACQUIRE);
}

void process_thread_checkpoint(void)
{
  struct process *process = process_current();
  struct thread *self = scheduler_current_thread();
  if (!process || !self || !self->user_mode)
    return;
  if (!__atomic_load_n(&process->exit_group, __ATOMIC_ACQUIRE))
    return;
  if ((int32_t)self->id == process->exit_tid)
    return;
  thread_die(process, self);
}

int32_t process_thread_create(uint64_t entry, uint64_t stack, uint64_t argument,
                              uint64_t tls_base, uint64_t clear_tid)
{
  struct process *process = process_current();
  struct thread *self = scheduler_current_thread();
  if (!process || !self || !self->user_mode)
    return -KERR_PERM;
  if (!entry || entry >= USER_TOP_ADDRESS || !stack ||
      stack >= USER_TOP_ADDRESS || tls_base >= USER_TOP_ADDRESS ||
      clear_tid >= USER_TOP_ADDRESS || (stack & 7))
    return -KERR_INVAL;
  if (__atomic_load_n(&process->exit_group, __ATOMIC_ACQUIRE))
    return -KERR_AGAIN;
  struct syscall_regs frame;
  memset(&frame, 0, sizeof(frame));
  frame.rip = entry;
  frame.cs = ARCH_USER_CS;
  frame.ss = ARCH_USER_DS;
  frame.rflags = 0x202;
  frame.rsp = stack;
  frame.rdi = argument;
  __atomic_fetch_add(&process->extra_threads, 1, __ATOMIC_ACQ_REL);
  int tid = scheduler_create_sibling_thread(
      sibling_entry, process, process->name, USER_PROCESS_PRIORITY,
      process->address_space, process, (const uint64_t *)&frame, tls_base,
      clear_tid);
  if (tid < 0)
  {
    __atomic_fetch_sub(&process->extra_threads, 1, __ATOMIC_ACQ_REL);
    return -KERR_AGAIN;
  }
  return tid;
}

int32_t process_thread_exit(uint64_t unmap_address, uint64_t unmap_length)
{
  struct process *process = process_current();
  struct thread *self = scheduler_current_thread();
  if (!process || !self || !self->user_mode)
    return -KERR_PERM;
  if ((int32_t)self->id == process->thread_id)
    return -KERR_INVAL;
  uint64_t clear_address = self->clear_child_tid;
  self->clear_child_tid = 0;
  if (unmap_length && !(unmap_address & (PMM_PAGE_SIZE - 1)) &&
      unmap_address < USER_TOP_ADDRESS &&
      unmap_length < USER_TOP_ADDRESS - unmap_address)
    (void)process_munmap(unmap_address, unmap_length);
  if (clear_address &&
      process_user_buffer((const void *)(uintptr_t)clear_address,
                          sizeof(uint32_t), true))
  {
    *(volatile uint32_t *)(uintptr_t)clear_address = 0;
    (void)futex_wake(process->address_space, clear_address, INT32_MAX);
  }
  thread_die(process, self);
}

static void process_stop_siblings(struct process *process,
                                  struct thread *self)
{
  int self_tid = self ? (int)self->id : -1;
  int32_t others_extra = (self_tid != process->thread_id) ? 1 : 0;
  struct wait_queue *exits = scheduler_exit_queue();
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    wait_queue_add(exits, &entry);
    bool main_gone = self_tid == process->thread_id ||
                     scheduler_thread_stopped(process->thread_id);
    int32_t extra = __atomic_load_n(&process->extra_threads, __ATOMIC_ACQUIRE);
    bool stopped = main_gone && extra <= others_extra;
    if (!stopped)
    {
      scheduler_wake_process_threads(process, self_tid);
      (void)wait_entry_block(&entry, wait_deadline(PROCESS_STOP_KICK_MS));
    }
    wait_queue_remove(exits, &entry);
    if (stopped)
      break;
  }
}

static void process_stop_siblings_begin(struct process *process,
                                        struct thread *self)
{
  int32_t expected = 0;
  if (!__atomic_compare_exchange_n(&process->exit_group, &expected, 1, false,
                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    thread_die(process, self);
  int self_tid = self ? (int)self->id : -1;
  process->exit_tid = self_tid != process->thread_id ? self_tid : 0;
  process_stop_siblings(process, self);
}

static void process_terminate(int32_t status, int32_t signal)
    __attribute__((noreturn));

static void process_release_memory(struct process *process,
                                   struct thread *self)
{
  uint64_t space = process->address_space;
  if (!space || space == vmm_kernel_address_space())
    return;
  process->address_space = 0;
  if (self)
    self->address_space = vmm_kernel_address_space();
  vmm_switch_address_space(vmm_kernel_address_space());
  vmm_destroy_address_space(space);
  oom_forget(process);
  struct vma_table *table = process->vmas;
  process->vmas = NULL;
  vma_table_destroy(table);
}

static void process_terminate(int32_t status, int32_t signal)
{
  struct process *exiting = process_current();
  trace_process_exit(exiting, status, signal);
  struct thread *exiting_thread = scheduler_current_thread();
  if (exiting && exiting_thread && exiting_thread->user_mode)
    process_stop_siblings_begin(exiting, exiting_thread);
  mutex_lock(&process_mutex);
  struct process *process = process_current();
  int32_t parent_waiter = -1;
  int32_t parent_child_waiter = -1;
  if (process)
  {
    if (process->pid == 1)
      BUGCHECK(BUGCHECK_PROC_INIT_EXITED, "PID 1 exited");
    process->exit_code = status;
    process->term_signal = signal;
    process->runtime_ticks = scheduler_thread_runtime_ticks(process->thread_id);
    process->state = PROCESS_EXITED;
    itimer_release(process);
    for (struct process *child = process_list; child; child = child->next)
    {
      if (child->state != PROCESS_FREE && child->parent_pid == process->pid)
      {
        child->parent_pid = 1;
        child->waiter_thread_id = -1;
      }
    }
    display_owner_release(process->pid);
    tty_process_exit(process->pid);
    tcp_release_owner(process->pid);
    fd_close_all(process);
    klogf(KLOG_INFO, "process: pid=%u exited status=%d signal=%d", process->pid,
          status, signal);
    struct process *parent = process_find_by_pid(process->parent_pid);
    if (parent && parent->pid != 1 && signal_children_discarded(parent))
    {
      process->parent_pid = 1;
      parent_waiter = parent->thread_id;
      parent_child_waiter = parent->child_waiter_tid;
    }
    else if (parent)
    {
      signal_notify_child_exit(parent);
      parent_waiter = parent->thread_id;
      parent_child_waiter = parent->child_waiter_tid;
    }
    else if (process->parent_pid != 1)
    {
      process->parent_pid = 1;
    }
    if (process->waiter_thread_id >= 0)
      scheduler_unblock(process->waiter_thread_id);
  }
  mutex_unlock(&process_mutex);
  if (exiting && exiting_thread && exiting_thread->user_mode)
    process_release_memory(exiting, exiting_thread);
  if (parent_waiter >= 0)
    scheduler_unblock(parent_waiter);
  if (parent_child_waiter >= 0 && parent_child_waiter != parent_waiter)
    scheduler_unblock(parent_child_waiter);
  if (exiting && exiting_thread && exiting_thread->user_mode)
    thread_die(exiting, exiting_thread);
  scheduler_exit();
  __builtin_unreachable();
}

void process_exit_current(int32_t status) { process_terminate(status, 0); }

void process_exit_signal(int32_t signal)
{
  process_terminate(128 + signal, signal);
}

static void process_reap(struct process *target)
{
  int tid = target->thread_id;
  vmm_destroy_address_space(target->address_space);
  target->address_space = 0;
  scheduler_free_thread_by_id(tid);
  process_node_free(target);
}

int32_t process_waitpid(int32_t pid, int32_t *status, uint32_t options)
{
  struct process *caller = process_current();
  if (!caller)
    return -KERR_CHILD;
  bool watch_exit = false;
  for (;;)
  {
    struct wait_entry entry;
    wait_entry_init(&entry);
    if (watch_exit)
      wait_queue_add(scheduler_exit_queue(), &entry);
    int32_t result = 0;
    bool done = true;
    bool have_child = false;
    bool exiting = false;
    mutex_lock(&process_mutex);
    struct process *zombie = NULL;
    for (struct process *p = process_list; p; p = p->next)
    {
      if (p->state == PROCESS_FREE || p->parent_pid != caller->pid)
        continue;
      if (pid > 0 && p->pid != (uint32_t)pid)
        continue;
      have_child = true;
      if (p->state == PROCESS_EXITED)
      {
        if (process_threads_stopped(p))
        {
          zombie = p;
          break;
        }
        exiting = true;
      }
    }
    if (zombie)
    {
      uint32_t reaped = zombie->pid;
      if (status)
        *status = zombie->term_signal ? zombie->term_signal
                                      : ((zombie->exit_code & 0xFF) << 8);
      process_reap(zombie);
      result = (int32_t)reaped;
    }
    else if (!have_child)
      result = -KERR_CHILD;
    else if ((options & 1U) && !exiting)
      result = 0;
    else if (!(options & 1U) && signal_pending_current())
      result = -KERR_INTR;
    else
    {
      caller->child_waiter_tid = scheduler_current_tid();
      done = false;
    }
    mutex_unlock(&process_mutex);
    if (!done && (watch_exit || !exiting))
      (void)wait_entry_block(&entry, WAIT_FOREVER);
    if (watch_exit)
      wait_queue_remove(scheduler_exit_queue(), &entry);
    if (done)
      return result;
    watch_exit = exiting;
  }
}

int32_t process_resolve_path(const char *path, char *out, uint32_t capacity)
{
  struct process *process = process_current();
  char joined[VFS_PATH_MAX];
  if (!path || !path[0])
    return -KERR_NOENT;
  if (path[0] == '/' || !process)
  {
    if (strlen(path) >= sizeof(joined))
      return -KERR_NAMETOOLONG;
    strncpy(joined, path, sizeof(joined) - 1);
    joined[sizeof(joined) - 1] = '\0';
  }
  else
  {
    size_t base = strlen(process->cwd);
    size_t extra = strlen(path);
    if (base + extra + 2 > sizeof(joined))
      return -KERR_NAMETOOLONG;
    memcpy(joined, process->cwd, base);
    if (base && joined[base - 1] != '/')
      joined[base++] = '/';
    memcpy(joined + base, path, extra + 1);
  }
  return vfs_path_normalize(joined, out, capacity) < 0 ? -KERR_INVAL : 0;
}

int32_t process_chdir(const char *path)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process)
    return -KERR_INVAL;
  char resolved[VFS_PATH_MAX];
  int32_t status = process_resolve_path(path, resolved, sizeof(resolved));
  if (status < 0)
    return status;
  struct file_stat_info info = {0};
  if (vfs_stat(resolved, &info) < 0)
    return -KERR_NOENT;
  if (!info.is_directory)
    return -KERR_NOTDIR;
  if (vfs_access_dir(resolved) < 0)
    return -KERR_ACCES;
  strncpy(process->cwd, resolved, sizeof(process->cwd) - 1);
  process->cwd[sizeof(process->cwd) - 1] = '\0';
  environment_put(process, "PWD", process->cwd);
  return 0;
}

int32_t process_getcwd(char *buffer, uint32_t capacity)
{
  struct process *process = process_current();
  if (!process || !buffer || !capacity)
    return -KERR_INVAL;
  uint32_t length = (uint32_t)strlen(process->cwd);
  if (length + 1 > capacity)
    return -KERR_INVAL;
  memcpy(buffer, process->cwd, length + 1);
  return (int32_t)length;
}

bool process_handle_stack_fault(uint64_t address)
{
  struct process *process = process_current();
  if (!process || !process_current_is_user() || !process->stack_limit)
    return false;
  if (address >= USER_STACK_TOP || address < process->stack_limit)
    return false;
  uint64_t page = address & ~(PMM_PAGE_SIZE - 1);
  if (page >= process->stack_low)
    return false;
  uint64_t pages = (process->stack_low - page) / PMM_PAGE_SIZE;
  if (!oom_charge(process, pages))
    return false;
  if (!vmm_map_new_pages_lazy(process->address_space, page, pages,
                              VMM_PAGE_USER | VMM_PAGE_WRITABLE |
                                  VMM_PAGE_NX))
  {
    oom_uncharge(process, pages);
    return false;
  }
  process->stack_low = page;
  return true;
}

#define EXEC_ARG_MAX (128U * 1024U)
#define EXEC_ARG_PAGES (EXEC_ARG_MAX / 4096U)
#define EXEC_VECTOR_MAX 2048U

struct exec_args
{
  char *data;
  uint64_t phys;
  uint64_t size;
  uint32_t argc;
  uint32_t envc;
};

static int64_t user_string_length(const char *text, uint64_t limit)
{
  uint64_t length = 0;
  while (length < limit)
  {
    uint64_t address = (uint64_t)(uintptr_t)text + length;
    uint64_t chunk = PMM_PAGE_SIZE - (address & (PMM_PAGE_SIZE - 1));
    if (chunk > limit - length)
      chunk = limit - length;
    if (!process_user_buffer((const void *)(uintptr_t)address, chunk, false))
      return -1;
    const char *cursor = (const char *)(uintptr_t)address;
    for (uint64_t i = 0; i < chunk; i++)
    {
      if (!cursor[i])
        return (int64_t)(length + i);
    }
    length += chunk;
  }
  return -2;
}

static int32_t exec_copy_vector(const char *const *vector, struct exec_args *args,
                                uint32_t *count)
{
  *count = 0;
  if (!vector)
    return 0;
  for (uint32_t i = 0; i < EXEC_VECTOR_MAX; i++)
  {
    if (!process_user_buffer(&vector[i], sizeof(vector[i]), false))
      return -KERR_FAULT;
    const char *text = vector[i];
    if (!text)
      return 0;
    int64_t length = user_string_length(text, EXEC_ARG_MAX - args->size);
    if (length == -1)
      return -KERR_FAULT;
    if (length < 0 || args->size + (uint64_t)length + 1 > EXEC_ARG_MAX)
      return -KERR_2BIG;
    memcpy(args->data + args->size, text, (size_t)length + 1);
    args->size += (uint64_t)length + 1;
    (*count)++;
  }
  return -KERR_2BIG;
}

static bool write_user_bytes(uint64_t address_space, uint64_t address,
                             const void *source, uint64_t size)
{
  const uint8_t *bytes = (const uint8_t *)source;
  while (size)
  {
    vmm_swap_pause();
    uint64_t physical = vmm_translate(address_space, address);
    if (!physical)
    {
      vmm_swap_resume();
      return false;
    }
    uint64_t chunk = PMM_PAGE_SIZE - (address & (PMM_PAGE_SIZE - 1));
    if (chunk > size)
      chunk = size;
    memcpy(pmm_physical_to_virtual(physical), bytes, (size_t)chunk);
    vmm_swap_resume();
    address += chunk;
    bytes += chunk;
    size -= chunk;
  }
  return true;
}

static void exec_environment_apply(struct process *process,
                                   const struct exec_args *args)
{
  const char *cursor = args->data;
  for (uint32_t i = 0; i < args->argc; i++)
    cursor += strlen(cursor) + 1;
  memset(process->environment, 0, sizeof(process->environment));
  for (uint32_t i = 0; i < args->envc; i++)
  {
    const char *entry = cursor;
    cursor += strlen(cursor) + 1;
    const char *equals = entry;
    while (*equals && *equals != '=')
      equals++;
    if (!*equals)
      equals = 0;
    if (!equals)
      continue;
    char name[PROCESS_ENVIRONMENT_NAME_CAPACITY];
    size_t name_length = (size_t)(equals - entry);
    if (name_length == 0 || name_length >= sizeof(name))
      continue;
    memcpy(name, entry, name_length);
    name[name_length] = '\0';
    if (!environment_name_valid(name))
      continue;
    if (environment_find(process, name) < 0)
    {
      bool room = false;
      for (uint32_t slot = 0; slot < PROCESS_ENVIRONMENT_COUNT; slot++)
        if (!process->environment[slot].used)
          room = true;
      if (!room)
        continue;
    }
    environment_put(process, name, equals + 1);
  }
}

static void exec_command_line_apply(struct process *process,
                                    const struct exec_args *args)
{
  const char *cursor = args->data;
  size_t used = 0;
  process->command_line[0] = '\0';
  for (uint32_t i = 0; i < args->argc; i++)
  {
    size_t length = strlen(cursor);
    if (i > 0)
    {
      if (used + length + 2 > sizeof(process->command_line))
        break;
      if (used)
        process->command_line[used++] = ' ';
      memcpy(process->command_line + used, cursor, length + 1);
      used += length;
    }
    cursor += length + 1;
  }
}

/* Можно ли текущему процессу запускать этот файл: каталог нельзя, root
   только если хоть один x-бит стоит, остальные по обычным правам. Нет
   метаданных (initramfs и т.п.) - не ломаем, разрешаем как раньше. */
int32_t process_exec_check(const char *resolved)
{
  struct vfs_perm_meta meta;
  bool directory = false, known = false;
  if (vfs_get_exec_perm(resolved, &meta, &directory, &known) < 0)
    return 0;
  if (directory)
    return -KERR_ACCES;
  if (!known)
    return 0;
  uint32_t euid = process_current_uid();
  if (euid == 0)
    return (meta.mode & 0111) ? 0 : -KERR_ACCES;
  return vfs_perm_allowed(euid, process_current_gid(), &meta, 1)
             ? 0
             : -KERR_ACCES;
}

struct exec_layout
{
  uint64_t space;
  uint64_t pointer_bytes;
  uint64_t strings_start;
  uint64_t data_start;
  uint64_t sp;
  const char *alias;
  struct built_image built;
};

/* Читает файл и собирает новое адресное пространство. Зовётся БЕЗ
   process_mutex: на большом бинарнике это десятки миллисекунд, а под этим
   замком стоят fork, wait и каждый open/close в системе. Трогаем тут только
   своё: образ, args и пространство, которого ещё никто не видит. */
static int32_t exec_build_layout(const char *resolved,
                                 const struct exec_args *args,
                                 struct exec_layout *out)
{
  memset(out, 0, sizeof(*out));
  struct spawn_image image;
  int32_t loaded = spawn_load_image(resolved, &image);
  if (loaded == -KERR_NOENT && program_alias_resolve(resolved, &out->alias) &&
      out->alias)
  {
    int32_t alias_loaded = spawn_load_image(out->alias, &image);
    if (alias_loaded == 0 || alias_loaded != -KERR_NOENT)
      loaded = alias_loaded;
  }
  if (loaded < 0)
    return loaded;

  out->pointer_bytes = 8ULL * (1ULL + args->argc + 1ULL + args->envc + 1ULL);
  out->strings_start = USER_STACK_TOP - args->size;
  bool interp = image_has_interp(image.data, image.size);
  out->data_start =
      interp ? ((out->strings_start - interp_data_bytes(resolved)) & ~15ULL)
             : out->strings_start;
  uint64_t aux_bytes = interp ? AUXV_BYTES : 0;
  out->sp = (out->data_start - out->pointer_bytes - aux_bytes) & ~15ULL;
  uint64_t stack_pages =
      (USER_STACK_TOP - (out->sp - 8) + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE +
      USER_STACK_PAGES;
  int32_t status = 0;
  if (stack_pages > USER_STACK_MAX_PAGES / 2)
    status = -KERR_2BIG;
  else if (!(out->space = vmm_create_address_space()))
    status = -KERR_NOMEM;
  else if (!build_user_image(image.data, image.size, out->space, stack_pages,
                             &out->built))
    status = -KERR_NOEXEC;
  if (image.owned)
    kvmap_free((void *)image.data, image.pages);
  if (status < 0 && out->space)
  {
    vmm_destroy_address_space(out->space);
    out->space = 0;
  }
  return status;
}

int32_t process_execve(struct syscall_regs *regs, const char *path,
                       const char *const *argv, const char *const *envp)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process_current_is_user() || !regs)
    return -KERR_INVAL;
  char resolved[VFS_PATH_MAX];
  int32_t status = process_resolve_path(path, resolved, sizeof(resolved));
  if (status < 0)
    return status;
  status = process_exec_check(resolved);
  if (status < 0)
    return status;

  struct file_perm_info exec_perm;
  bool has_perm = vfs_get_perm(resolved, &exec_perm) >= 0 && !exec_perm.reserved;

  struct exec_args args = {0};
  args.phys = pmm_allocate_contiguous(EXEC_ARG_PAGES);
  if (!args.phys)
    return -KERR_NOMEM;
  args.data = (char *)pmm_physical_to_virtual(args.phys);
  if (argv)
  {
    status = exec_copy_vector(argv, &args, &args.argc);
  }
  else
  {
    size_t length = strlen(path);
    memcpy(args.data, path, length + 1);
    args.size = length + 1;
    args.argc = 1;
  }
  if (status >= 0)
    status = exec_copy_vector(envp, &args, &args.envc);
  if (status < 0)
  {
    pmm_free_contiguous(args.phys, EXEC_ARG_PAGES);
    return status;
  }

  struct exec_layout layout;
  mutex_unlock(&process_mutex);
  status = exec_build_layout(resolved, &args, &layout);
  mutex_lock(&process_mutex);
  /* Пока грузились, соседний поток мог начать завершать процесс. */
  if (status >= 0 && process_exit_pending())
  {
    vmm_destroy_address_space(layout.space);
    status = -KERR_INTR;
  }
  if (status < 0)
  {
    pmm_free_contiguous(args.phys, EXEC_ARG_PAGES);
    return status;
  }
  /* uid и gid читаем только сейчас: пока замка не было, соседний поток мог
     сбросить права, и старое значение вернуло бы их обратно. */
  uint32_t new_euid = has_perm && (exec_perm.mode & 04000) ? exec_perm.uid
                                                          : process->euid;
  uint32_t new_egid = has_perm && (exec_perm.mode & 02000) ? exec_perm.gid
                                                          : process->egid;
  struct built_image built = layout.built;
  const char *alias = layout.alias;
  uint64_t new_space = layout.space;
  uint64_t pointer_bytes = layout.pointer_bytes;
  uint64_t strings_start = layout.strings_start;
  uint64_t data_start = layout.data_start;
  uint64_t sp = layout.sp;

  uint64_t table_size = pointer_bytes;
  uint64_t table_pages = (table_size + PMM_PAGE_SIZE - 1) / PMM_PAGE_SIZE;
  uint64_t table_phys = pmm_allocate_contiguous(table_pages);
  bool layout_ok = table_phys != 0;
  if (layout_ok)
  {
    uint64_t *table = (uint64_t *)pmm_physical_to_virtual(table_phys);
    uint64_t index = 0;
    uint64_t offset = 0;
    table[index++] = args.argc;
    for (uint32_t i = 0; i < args.argc; i++)
    {
      table[index++] = strings_start + offset;
      offset += strlen(args.data + offset) + 1;
    }
    table[index++] = 0;
    for (uint32_t i = 0; i < args.envc; i++)
    {
      table[index++] = strings_start + offset;
      offset += strlen(args.data + offset) + 1;
    }
    table[index++] = 0;
    layout_ok = write_user_bytes(new_space, strings_start, args.data,
                                 args.size) &&
                write_user_bytes(new_space, sp, table, table_size);
    pmm_free_contiguous(table_phys, table_pages);
  }
  if (layout_ok && built.interp)
    layout_ok = write_interp_stack(new_space, &built, sp, pointer_bytes / 8,
                                   data_start, resolved, process->ruid,
                                   new_euid, process->rgid, new_egid);
  uint64_t new_pages = vmm_user_page_count(new_space);
  if (!layout_ok || !oom_charge(process, new_pages))
  {
    vmm_destroy_address_space(new_space);
    pmm_free_contiguous(args.phys, EXEC_ARG_PAGES);
    return layout_ok ? -KERR_NOMEM : -KERR_2BIG;
  }

  {
    struct thread *caller = scheduler_current_thread();
    if (__atomic_load_n(&process->extra_threads, __ATOMIC_ACQUIRE) > 0 ||
        (int32_t)caller->id != process->thread_id)
    {
      mutex_unlock(&process_mutex);
      process_stop_siblings_begin(process, caller);
      mutex_lock(&process_mutex);
      process->thread_id = (int32_t)caller->id;
      process->exit_tid = 0;
      __atomic_store_n(&process->extra_threads, 0, __ATOMIC_RELEASE);
      __atomic_store_n(&process->exit_group, 0, __ATOMIC_RELEASE);
    }
  }
  uint64_t old_space = process->address_space;
  uint64_t old_pages = vmm_user_page_count(old_space);
  fd_close_on_exec(process);
  signal_exec_reset(process);
  display_owner_release(process->pid);
  struct thread *thread = scheduler_current_thread();
  process->address_space = new_space;
  thread->address_space = new_space;
  scheduler_set_fs_base(0);
  vmm_switch_address_space(new_space);
  vmm_destroy_address_space(old_space);
  oom_uncharge(process, old_pages);
  vma_table_destroy(process->vmas);
  process->vmas = NULL;

  const char *base = resolved;
  for (const char *cursor = resolved; *cursor; cursor++)
    if (*cursor == '/' && cursor[1])
      base = cursor + 1;
  memset(process->name, 0, sizeof(process->name));
  strncpy(process->name, base, sizeof(process->name) - 1);
  exe_set(process, resolved);
  exec_command_line_apply(process, &args);
  exec_environment_apply(process, &args);
  process->entry = built.entry;
  process->user_stack_top = sp - 8;
  process->heap_base = built.heap_base;
  process->heap_break = built.heap_base;
  process->heap_mapped_end = built.heap_base;
  process->heap_limit = built.heap_limit;
  process->mmap_cursor = MMAP_BASE;
  process->stack_limit = built.stack_limit;
  process->stack_low = built.stack_low;
  process->capabilities = process_path_capabilities(resolved) |
                          (alias ? process_path_capabilities(alias) : 0);
  process->euid = process->suid = new_euid;
  process->egid = process->sgid = new_egid;
  pmm_free_contiguous(args.phys, EXEC_ARG_PAGES);

  uint8_t fpu_area[FPU_STATE_SIZE] __attribute__((aligned(16)));
  fpu_thread_init(fpu_area);
  fpu_restore(fpu_area);
  memset(regs, 0, sizeof(uint64_t) * 15);
  regs->rip = built.entry;
  regs->rsp = sp - 8;
  regs->rflags = 0x202;
  klogf(KLOG_OK, "process: pid=%u exec %s entry=0x%llx", process->pid,
        process->name, built.entry);
  return 0;
}

int32_t process_monitor_list_page(struct process_monitor_info *entries,
                                  uint32_t capacity, uint32_t offset)
{
  MUTEX_SCOPE(&process_mutex);
  uint64_t now = timer_ticks();
  uint64_t elapsed = now - process_sample_tick;
  uint32_t count = 0;
  for (struct process *process = process_list; process;
       process = process->next)
  {
    if (process->state == PROCESS_FREE)
      continue;
    uint64_t runtime = process->state == PROCESS_EXITED
                           ? process->runtime_ticks
                           : scheduler_thread_runtime_ticks(process->thread_id);
    if (count >= offset && count - offset < capacity)
    {
      struct process_monitor_info *entry = &entries[count - offset];
      memset(entry, 0, sizeof(*entry));
      entry->pid = process->pid;
      entry->parent_pid = process->parent_pid;
      entry->state = (uint32_t)process->state;
      if (process->state == PROCESS_RUNNING &&
          !scheduler_process_runnable(process))
        entry->state = PROCESS_READY; // все потоки спят -> в ps это S, а не вечный R
      entry->exit_code = process->exit_code;
      entry->runtime_ms = runtime;
      entry->resident_bytes =
          vmm_user_page_count(process->address_space) * PMM_PAGE_SIZE;
      uint64_t delta = runtime - process->sampled_runtime_ticks;
      entry->cpu_percent = elapsed ? (uint32_t)((delta * 100) / elapsed) : 0;
      if (entry->cpu_percent > 100)
        entry->cpu_percent = 100;
      strncpy(entry->name, process->name, sizeof(entry->name) - 1);
    }
    process->sampled_runtime_ticks = runtime;
    count++;
  }
  process_sample_tick = now;
  return (int32_t)count;
}

int32_t process_monitor_list(struct process_monitor_info *entries,
                             uint32_t capacity)
{
  return process_monitor_list_page(entries, capacity, 0);
}

bool process_lock_try(void)
{
  return mutex_trylock(&process_mutex);
}

void process_unlock(void)
{
  mutex_unlock(&process_mutex);
}

int32_t process_fd_install(int32_t kernel_descriptor)
{
  return fd_install_handle(kernel_descriptor);
}

int32_t process_fd_resolve(int32_t descriptor)
{
  struct process *process = process_current();
  if (!process)
    return descriptor;
  return fd_vfs_handle(descriptor);
}

int32_t process_fd_close(int32_t descriptor)
{
  struct process *process = process_current();
  if (!process)
    return vfs_close(descriptor);
  return fd_close(descriptor) < 0 ? -1 : 0;
}

bool process_user_buffer(const void *buffer, uint64_t size, bool writable)
{
  if (size == 0)
    return true;
  if (!process_current_is_user())
    return buffer != NULL;
  if (!buffer)
    return false;
  uint64_t address = (uint64_t)(uintptr_t)buffer;
  uint64_t space = process_current_address_space();
  if (vmm_user_range_accessible(space, address, size, writable))
  {
    fault_note_checked(address, size);
    return true;
  }
  struct process *process = process_current();
  if (!process || !process->vmas || size > 0x0000800000000000ULL - address)
    return false;
  uint64_t last = (address + size - 1) & ~(PMM_PAGE_SIZE - 1);
  for (uint64_t page = address & ~(PMM_PAGE_SIZE - 1); page <= last;
       page += PMM_PAGE_SIZE)
  {
    if (vmm_present_count(space, page, 1))
      continue;
    if (lazy_map_page(process, page, writable ? 2 : 0) != 1)
      return false;
  }
  if (!vmm_user_range_accessible(space, address, size, writable))
    return false;
  fault_note_checked(address, size);
  return true;
}

bool process_user_string(const char *text, uint64_t capacity)
{
  if (!process_current_is_user())
    return text != 0;
  if (!text || !capacity)
    return false;
  for (uint64_t index = 0; index < capacity; index++)
  {
    if (!process_user_buffer(text + index, 1, false))
      return false;
    if (text[index] == '\0')
      return true;
  }
  return false;
}

int32_t process_command_line(char *buffer, uint32_t capacity)
{
  struct process *process = process_current();
  if (!process || !buffer || !capacity)
    return -1;
  uint32_t length = (uint32_t)strlen(process->command_line);
  if (length + 1 > capacity)
    return -1;
  memcpy(buffer, process->command_line, length + 1);
  return (int32_t)length;
}

int32_t process_name(char *buffer, uint32_t capacity)
{
  struct process *process = process_current();
  if (!process || !buffer || !capacity)
    return -1;
  uint32_t length = (uint32_t)strlen(process->name);
  if (length + 1 > capacity)
    return -1;
  memcpy(buffer, process->name, length + 1);
  return (int32_t)length;
}

int32_t process_environment_get(const char *name, char *buffer,
                                uint32_t capacity)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !environment_name_valid(name) || !buffer || !capacity)
    return -1;
  int32_t slot = environment_find(process, name);
  if (slot < 0)
    return -1;
  uint32_t length = (uint32_t)strlen(process->environment[slot].value);
  if (length + 1 > capacity)
    return -1;
  memcpy(buffer, process->environment[slot].value, length + 1);
  return (int32_t)length;
}

int32_t process_environment_set(const char *name, const char *value)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !environment_name_valid(name) || !value ||
      strlen(value) >= PROCESS_ENVIRONMENT_VALUE_CAPACITY)
    return -1;
  int32_t slot = environment_find(process, name);
  if (slot < 0)
  {
    for (uint32_t index = 0; index < PROCESS_ENVIRONMENT_COUNT; index++)
    {
      if (!process->environment[index].used)
      {
        slot = (int32_t)index;
        break;
      }
    }
  }
  if (slot < 0)
    return -1;
  environment_put(process, name, value);
  if (strcmp(name, "PWD") == 0 && value[0] == '/')
    strncpy(process->cwd, value, sizeof(process->cwd) - 1);
  return 0;
}

int32_t process_environment_unset(const char *name)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !environment_name_valid(name))
    return -1;
  int32_t slot = environment_find(process, name);
  if (slot < 0)
    return -1;
  memset(&process->environment[slot], 0, sizeof(process->environment[slot]));
  return 0;
}

int32_t process_environment_list(struct process_environment_entry *entries,
                                 uint32_t capacity)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || (!entries && capacity))
    return -1;
  uint32_t count = 0;
  for (uint32_t index = 0; index < PROCESS_ENVIRONMENT_COUNT; index++)
  {
    if (!process->environment[index].used)
      continue;
    if (count < capacity)
      entries[count] = process->environment[index];
    count++;
  }
  return (int32_t)count;
}

bool process_set_affinity(uint32_t pid, int16_t core)
{
  MUTEX_SCOPE(&process_mutex);
  for (struct process *p = process_list; p; p = p->next)
  {
    if (p->pid == pid &&
        (p->state == PROCESS_READY || p->state == PROCESS_RUNNING))
    {
      scheduler_set_affinity(p->thread_id, core);
      return true;
    }
  }
  return false;
}

uint32_t process_current_uid(void)
{
  struct process *process = process_current();
  return process ? process->euid : 0;
}

uint32_t process_current_gid(void)
{
  struct process *process = process_current();
  return process ? process->egid : 0;
}

uint32_t process_current_ruid(void)
{
  struct process *process = process_current();
  return process ? process->ruid : 0;
}

uint32_t process_current_rgid(void)
{
  struct process *process = process_current();
  return process ? process->rgid : 0;
}

uint32_t process_current_suid(void)
{
  struct process *process = process_current();
  return process ? process->suid : 0;
}

uint32_t process_current_sgid(void)
{
  struct process *process = process_current();
  return process ? process->sgid : 0;
}

static bool id_in_set(uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
  return id == a || id == b || id == c;
}

int32_t process_set_resuid(uint32_t ruid, uint32_t euid, uint32_t suid)
{
  struct process *process = process_current();
  if (!process)
    return -KERR_PERM;
  if (process->euid != 0)
  {
    if ((ruid != RESID_KEEP && !id_in_set(ruid, process->ruid, process->euid, process->suid)) ||
        (euid != RESID_KEEP && !id_in_set(euid, process->ruid, process->euid, process->suid)) ||
        (suid != RESID_KEEP && !id_in_set(suid, process->ruid, process->euid, process->suid)))
      return -KERR_PERM;
  }
  if (ruid != RESID_KEEP)
    process->ruid = ruid;
  if (euid != RESID_KEEP)
    process->euid = euid;
  if (suid != RESID_KEEP)
    process->suid = suid;
  return 0;
}

int32_t process_set_resgid(uint32_t rgid, uint32_t egid, uint32_t sgid)
{
  struct process *process = process_current();
  if (!process)
    return -KERR_PERM;
  if (process->euid != 0)
  {
    if ((rgid != RESID_KEEP && !id_in_set(rgid, process->rgid, process->egid, process->sgid)) ||
        (egid != RESID_KEEP && !id_in_set(egid, process->rgid, process->egid, process->sgid)) ||
        (sgid != RESID_KEEP && !id_in_set(sgid, process->rgid, process->egid, process->sgid)))
      return -KERR_PERM;
  }
  if (rgid != RESID_KEEP)
    process->rgid = rgid;
  if (egid != RESID_KEEP)
    process->egid = egid;
  if (sgid != RESID_KEEP)
    process->sgid = sgid;
  return 0;
}

int32_t process_set_uid(uint32_t uid)
{
  struct process *process = process_current();
  if (!process)
    return -KERR_PERM;
  if (process->euid == 0)
    return process_set_resuid(uid, uid, uid);
  if (uid != process->ruid && uid != process->suid)
    return -KERR_PERM;
  process->euid = uid;
  return 0;
}

int32_t process_set_gid(uint32_t gid)
{
  struct process *process = process_current();
  if (!process)
    return -KERR_PERM;
  if (process->euid == 0)
    return process_set_resgid(gid, gid, gid);
  if (gid != process->rgid && gid != process->sgid)
    return -KERR_PERM;
  process->egid = gid;
  return 0;
}

bool process_session_user(uint32_t *uid, uint32_t *gid)
{
  if (!session_active)
    return false;
  if (uid)
    *uid = session_uid;
  if (gid)
    *gid = session_gid;
  return true;
}

int32_t process_session_begin(uint32_t uid, uint32_t gid)
{
  struct process *process = process_current();
  if (!process || process->euid != 0)
    return -1;
  session_uid = uid;
  session_gid = gid;
  session_active = true;
  return 0;
}

struct nsproxy *process_nsproxy_get_current(void)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process->nsproxy)
    return nsproxy_get(&init_nsproxy);
  return nsproxy_get(process->nsproxy);
}

int32_t process_ns_unshare(uint32_t flags)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process->nsproxy)
    return -KERR_PERM;
  struct nsproxy *proxy;
  int32_t status = nsproxy_unshare(process->nsproxy, flags, &proxy);
  if (status < 0)
    return status;
  struct nsproxy *old = process->nsproxy;
  process->nsproxy = proxy;
  nsproxy_put(old);
  return 0;
}

int32_t process_ns_install(struct ns_common *ns)
{
  MUTEX_SCOPE(&process_mutex);
  struct process *process = process_current();
  if (!process || !process->nsproxy)
    return -KERR_PERM;
  struct nsproxy *proxy;
  int32_t status = nsproxy_install(process->nsproxy, ns, &proxy);
  if (status < 0)
    return status;
  struct nsproxy *old = process->nsproxy;
  process->nsproxy = proxy;
  nsproxy_put(old);
  return 0;
}

struct ns_common *process_ns_get(uint32_t pid, uint32_t type)
{
  MUTEX_SCOPE(&process_mutex);
  if (pid >= PROCESS_KTHREAD_PID_BASE)
  {
    struct ns_common *ns = nsproxy_ns(&init_nsproxy, type);
    ns_get(ns);
    return ns;
  }
  struct process *process = process_find_by_pid(pid);
  if (!process || !process->nsproxy)
    return NULL;
  struct ns_common *ns = nsproxy_ns(process->nsproxy, type);
  ns_get(ns);
  return ns;
}
