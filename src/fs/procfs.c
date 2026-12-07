#include <arch/arch.h>
#include <fs/fs_registry.h>
#include <fs/vfs_backends.h>
#include <fs/vfs.h>
#include <arch/x86_64/idt/include/idt.h>
#include <boot/boot_options.h>
#include <drivers/interrupts/timer.h>
#include <io/storage/block_device.h>
#include <io/storage/storage_types.h>
#include <io/swap.h>
#include <kernel/ns/nsproxy.h>
#include <kernel/process/scheduler.h>
#include <kernel/process/process.h>
#include <kernel/smp/cpu.h>
#include <kernel/syscall/syscall.h>
#include <lib/format.h>
#include <lib/string.h>
#include <mm/pmm.h>
#include <mm/slab.h>

#define PROCFS_MAX_OPEN 16
#define PROCFS_BUFFER 4096
#define PROCFS_MAX_PROCESSES 128

struct pbuf {
  char *data;
  uint32_t capacity;
  uint32_t length;
};

typedef void (*generator_fn)(struct pbuf *out, uint32_t pid);

struct proc_entry {
  const char *name;
  generator_fn generate;
};

struct procfs_file {
  bool used;
  uint32_t length;
  uint32_t position;
  struct ns_common *ns;
  char data[PROCFS_BUFFER];
};

static struct procfs_file files[PROCFS_MAX_OPEN];
static struct process_monitor_info process_list[PROCFS_MAX_PROCESSES];
static int32_t process_list_count;

static int32_t snapshot_processes(void) {
  if (!process_lock_try())
    return process_list_count;
  int32_t count = process_monitor_list(process_list, PROCFS_MAX_PROCESSES);
  process_unlock();
  if (count >= 0)
    process_list_count =
        count > PROCFS_MAX_PROCESSES ? PROCFS_MAX_PROCESSES : count;
  return process_list_count;
}

static bool proc_info(uint32_t pid, struct process_proc_info *out) {
  if (!process_lock_try())
    return false;
  bool ok = process_proc_info_get(pid, out);
  process_unlock();
  return ok;
}

static struct ns_common *proc_ns(uint32_t pid, uint32_t type) {
  if (!process_lock_try())
    return 0;
  struct ns_common *ns = process_ns_get(pid, type);
  process_unlock();
  return ns;
}

static void emit(struct pbuf *out, const char *format, ...) {
  if (out->length >= out->capacity - 1)
    return;
  va_list args;
  va_start(args, format);
  int32_t written = kvformat(out->data + out->length,
                             out->capacity - out->length, format, args);
  va_end(args);
  if (written < 0)
    return;
  uint32_t room = out->capacity - 1 - out->length;
  out->length += (uint32_t)written < room ? (uint32_t)written : room;
}

static void generate_version(struct pbuf *out, uint32_t pid) {
  (void)pid;
  emit(out, "PureC OS kernel 2.2.0 (x86_64)\n");
}

static void generate_cmdline(struct pbuf *out, uint32_t pid) {
  (void)pid;
  const char *cmd = boot_cmdline();
  emit(out, "%s\n", cmd ? cmd : "");
}

static void generate_uptime(struct pbuf *out, uint32_t pid) {
  (void)pid;
  uint64_t milliseconds = timer_ticks();
  emit(out, "%llu.%02llu\n", milliseconds / 1000, (milliseconds % 1000) / 10);
}

static void generate_meminfo(struct pbuf *out, uint32_t pid) {
  (void)pid;
  uint64_t total = pmm_total_bytes() / 1024;
  uint64_t free = pmm_free_bytes() / 1024;
  uint64_t available = pmm_available_bytes() / 1024;
  uint64_t cached = pmm_cache_bytes() / 1024;
  uint64_t idle = free + cached;
  emit(out, "MemTotal:    %8llu kB\n", total);
  emit(out, "MemFree:     %8llu kB\n", free);
  emit(out, "MemAvailable:%8llu kB\n", available);
  emit(out, "Cached:      %8llu kB\n", cached);
  emit(out, "MemUsed:     %8llu kB\n", total > idle ? total - idle : 0);
  struct swap_info swap;
  swap_info_get(&swap);
  uint64_t swap_total = swap.enabled ? (uint64_t)swap.total_pages * 4 : 0;
  uint64_t swap_used = swap.enabled ? (uint64_t)swap.used_pages * 4 : 0;
  emit(out, "SwapTotal:   %8llu kB\n", swap_total);
  emit(out, "SwapFree:    %8llu kB\n",
       swap_total > swap_used ? swap_total - swap_used : 0);
  emit(out, "Slab:        %8llu kB\n", (unsigned long long)kmem_pages_used() * 4);
  emit(out, "SwapIn:      %8llu pages\n", (unsigned long long)swap.pages_in);
  emit(out, "SwapOut:     %8llu pages\n", (unsigned long long)swap.pages_out);
}
static void slabinfo_row(const struct kmem_cache_stat *stat, void *context) {
  emit((struct pbuf *)context, "%-16s %8llu %8llu %8llu %6llu %6llu %4llu\n",
       stat->name, (unsigned long long)stat->objects_active,
       (unsigned long long)stat->objects_total,
       (unsigned long long)stat->object_size,
       (unsigned long long)stat->slabs,
       (unsigned long long)stat->slabs_empty,
       (unsigned long long)stat->pages_per_slab);
}
static void generate_slabinfo(struct pbuf *out, uint32_t pid) {
  (void)pid;
  emit(out, "slabinfo - version: 1.0\n");
  emit(out, "%-16s %8s %8s %8s %6s %6s %4s\n", "# name", "active", "objs",
       "objsize", "slabs", "empty", "pgs");
  kmem_cache_foreach(slabinfo_row, out);
  emit(out, "# pages in use: %llu\n", (unsigned long long)kmem_pages_used());
}
static void generate_cpuinfo(struct pbuf *out, uint32_t pid) {
  (void)pid;
  char brand[49];
  arch_cpu_brand_string(brand);
  uint32_t megahertz = arch_cpu_freq_mhz();
  uint32_t count = cpu_registered_count();
  for (uint32_t id = 0; id < count; id++) {
    const struct cpu_info *info = cpu_get_info(id);
    emit(out, "processor\t: %u\n", id);
    emit(out, "model name\t: %s\n", brand[0] ? brand : "unknown");
    if (megahertz && id == 0)
      emit(out, "cpu MHz\t\t: %u\n", megahertz);
    emit(out, "apicid\t\t: %u\n", info ? info->lapic_id : 0);
    emit(out, "online\t\t: %s\n\n", cpu_is_online(id) ? "yes" : "no");
  }
}

static void generate_stat(struct pbuf *out, uint32_t pid) {
  (void)pid;
  uint32_t count = cpu_registered_count();
  uint64_t total_sum = 0, idle_sum = 0;
  uint32_t online_count = 0;
  for (uint32_t id = 0; id < count; id++) {
    uint64_t total = 0, idle = 0;
    (void)scheduler_cpu_ticks(id, &total, &idle);
    total_sum += total;
    idle_sum += idle;
    if (cpu_is_online(id))
      online_count++;
  }
  emit(out, "cpu  %llu %llu %u\n", (unsigned long long)total_sum,
       (unsigned long long)idle_sum, online_count);
  for (uint32_t id = 0; id < count; id++) {
    uint64_t total = 0, idle = 0;
    (void)scheduler_cpu_ticks(id, &total, &idle);
    emit(out, "cpu%u %llu %llu %u\n", id, (unsigned long long)total,
         (unsigned long long)idle, cpu_is_online(id) ? 1u : 0u);
  }
  int32_t processes = snapshot_processes();
  uint32_t running = 0;
  for (int32_t i = 0; i < processes; i++)
    if (process_list[i].state == PROCESS_MONITOR_STATE_RUNNING)
      running++;
  emit(out, "tasks %d %u\n", processes < 0 ? 0 : processes, running);
  emit(out, "ticks %llu\n", (unsigned long long)timer_ticks());
}

static void emit_mount(const char *source, const char *path, const char *type,
                       bool read_only, void *arg) {
  emit(arg, "%s %s %s %s 0 0\n", source, path, type, read_only ? "ro" : "rw");
}

static void generate_mounts(struct pbuf *out, uint32_t pid) {
  (void)vfs_mounts_visit(pid, emit_mount, out);
}

static void generate_interrupts(struct pbuf *out, uint32_t pid) {
  (void)pid;
  for (uint32_t vector = 0; vector < 256; vector++) {
    uint64_t count = idt_vector_count((uint8_t)vector);
    if (count)
      emit(out, "%3u: %llu\n", vector, count);
  }
}

static void generate_filesystems(struct pbuf *out, uint32_t pid) {
  (void)pid;
  for (struct fs_driver *driver = fs_driver_first(); driver;
       driver = driver->next)
    emit(out, "%s\n", driver->name);
  emit(out, "initramfs\nnodev\tdevfs\nnodev\tkernelfs\nnodev\tprocfs\nnodev\tsysfs\n");
}

static void generate_partitions(struct pbuf *out, uint32_t pid) {
  (void)pid;
  struct storage_device_info devices[16];
  int32_t count = block_device_list(devices, 16);
  emit(out, "name      sectors  sector-size  model\n");
  for (int32_t i = 0; i < count; i++)
    emit(out, "%-8s %8llu %12u  %s\n", devices[i].name, devices[i].sector_count,
         devices[i].sector_size, devices[i].model);
}

static const struct process_monitor_info *find_process(uint32_t pid) {
  int32_t count = snapshot_processes();
  for (int32_t i = 0; i < count; i++)
    if (process_list[i].pid == pid)
      return &process_list[i];
  return 0;
}

#define PROCFS_MAX_KTHREADS 128
static struct kthread_info kthread_list[PROCFS_MAX_KTHREADS];

static const struct kthread_info *find_kthread(uint32_t pid) {
  if (pid < PROCESS_KTHREAD_PID_BASE)
    return 0;
  uint32_t count = scheduler_kthread_list(kthread_list, PROCFS_MAX_KTHREADS);
  for (uint32_t i = 0; i < count; i++)
    if (kthread_list[i].tid == pid - PROCESS_KTHREAD_PID_BASE)
      return &kthread_list[i];
  return 0;
}

static const char *kthread_state(uint8_t state) {
  if (state == THREAD_RUNNING)
    return "running";
  if (state == THREAD_READY)
    return "ready";
  return "sleeping";
}

static void kthread_name(const struct kthread_info *k, char *out, uint32_t cap) {
  if (k->name[0])
    kformat(out, cap, "[%s]", k->name);
  else
    kformat(out, cap, "[%s%u]", k->idle ? "idle/" : "kthread/", k->idle ? (uint32_t)k->cpu : k->tid);
}

static void generate_kthread_status(struct pbuf *out, const struct kthread_info *k, uint32_t pid) {
  char name[48];
  kthread_name(k, name, sizeof(name));
  emit(out, "Name:\t%s\n", name);
  emit(out, "State:\t%s\n", kthread_state(k->state));
  emit(out, "Pid:\t%u\n", pid);
  emit(out, "PPid:\t0\n");
  emit(out, "VmRSS:\t0 kB\n");
  emit(out, "CpuTime:\t%llu ms\n", (unsigned long long)k->runtime_ms);
  emit(out, "Uid:\t0\n");
  emit(out, "Gid:\t0\n");
  emit(out, "Threads:\t1\n");
  emit(out, "Kernel:\t1\n");
  emit(out, "Cpu:\t%d\n", (int)k->cpu);
}

static const char *state_name(uint32_t state) {
  if (state == PROCESS_MONITOR_STATE_READY)
    return "ready";
  if (state == PROCESS_MONITOR_STATE_RUNNING)
    return "running";
  if (state == PROCESS_MONITOR_STATE_EXITED)
    return "exited";
  return "unknown";
}

static void generate_pid_status(struct pbuf *out, uint32_t pid) {
  const struct kthread_info *k = find_kthread(pid);
  if (k) {
    generate_kthread_status(out, k, pid);
    return;
  }
  const struct process_monitor_info *process = find_process(pid);
  if (!process)
    return;
  emit(out, "Name:\t%s\n", process->name);
  emit(out, "State:\t%s\n", state_name(process->state));
  emit(out, "Pid:\t%u\n", process->pid);
  emit(out, "PPid:\t%u\n", process->parent_pid);
  emit(out, "VmRSS:\t%llu kB\n", process->resident_bytes / 1024);
  emit(out, "CpuTime:\t%llu ms\n", process->runtime_ms);
  emit(out, "Cpu:\t%u%%\n", process->cpu_percent);
  struct process_proc_info extra;
  if (proc_info(pid, &extra)) {
    emit(out, "Uid:\t%u\n", extra.uid);
    emit(out, "Gid:\t%u\n", extra.gid);
    emit(out, "Threads:\t%u\n", extra.threads);
    emit(out, "VmHeap:\t%llu kB\n", (unsigned long long)(extra.heap_bytes / 1024));
    emit(out, "VmStack:\t%llu kB\n", (unsigned long long)(extra.stack_bytes / 1024));
    if (process->state == PROCESS_MONITOR_STATE_EXITED)
      emit(out, "ExitCode:\t%d\n", extra.exit_code);
  }
}

static void generate_pid_name(struct pbuf *out, uint32_t pid) {
  const struct kthread_info *k = find_kthread(pid);
  if (k) {
    char name[48];
    kthread_name(k, name, sizeof(name));
    emit(out, "%s\n", name);
    return;
  }
  const struct process_monitor_info *process = find_process(pid);
  if (process)
    emit(out, "%s\n", process->name);
}

static void generate_pid_cmdline(struct pbuf *out, uint32_t pid) {
  if (find_kthread(pid)) {
    generate_pid_name(out, pid);
    return;
  }
  const struct process_monitor_info *process = find_process(pid);
  if (!process)
    return;
  struct process_proc_info extra;
  if (proc_info(pid, &extra) && extra.command_line[0])
    emit(out, "%s %s\n", process->name, extra.command_line);
  else
    emit(out, "%s\n", process->name);
}

static void generate_pid_cwd(struct pbuf *out, uint32_t pid) {
  if (find_kthread(pid)) {
    emit(out, "/\n");
    return;
  }
  struct process_proc_info extra;
  if (proc_info(pid, &extra))
    emit(out, "%s\n", extra.cwd[0] ? extra.cwd : "/");
}

static const struct proc_entry root_entries[] = {
    {"version", generate_version},       {"uptime", generate_uptime},
    {"cmdline", generate_cmdline},
    {"meminfo", generate_meminfo},       {"slabinfo", generate_slabinfo},       {"cpuinfo", generate_cpuinfo},
    {"stat", generate_stat},
    {"mounts", generate_mounts},         {"interrupts", generate_interrupts},
    {"filesystems", generate_filesystems},
    {"partitions", generate_partitions}};

static const struct proc_entry pid_entries[] = {
    {"mounts", generate_mounts}, {"status", generate_pid_status}, {"name", generate_pid_name},
    {"cmdline", generate_pid_cmdline}, {"cwd", generate_pid_cwd}};

#define ROOT_COUNT (sizeof(root_entries) / sizeof(root_entries[0]))
#define PID_COUNT (sizeof(pid_entries) / sizeof(pid_entries[0]))

enum node_kind { NODE_NONE, NODE_ROOT, NODE_KERNEL_DIR, NODE_FILE, NODE_PID_DIR, NODE_NS_DIR, NODE_NS_FILE };

struct node {
  enum node_kind kind;
  generator_fn generate;
  uint32_t pid;
  uint32_t ns_type;
  bool kernel;
};

static bool parse_pid(const char *text, uint32_t *pid, uint32_t *length) {
  uint32_t value = 0, digits = 0;
  while (text[digits] >= '0' && text[digits] <= '9') {
    value = value * 10 + (uint32_t)(text[digits] - '0');
    if (++digits > 9)
      return false;
  }
  if (!digits)
    return false;
  *pid = value;
  *length = digits;
  return true;
}

static struct node lookup_kthread(const char *name) {
  struct node node = {NODE_NONE, 0, 0, 0, true};
  if (!name[0]) {
    node.kind = NODE_KERNEL_DIR;
    return node;
  }
  uint32_t pid, digits;
  if (!parse_pid(name, &pid, &digits) || !find_kthread(pid))
    return node;
  node.pid = pid;
  if (!name[digits]) {
    node.kind = NODE_PID_DIR;
    return node;
  }
  if (name[digits] != '/')
    return node;
  const char *rest = name + digits + 1;
  for (uint32_t i = 0; i < PID_COUNT; i++)
    if (strcmp(rest, pid_entries[i].name) == 0) {
      node.kind = NODE_FILE;
      node.generate = pid_entries[i].generate;
      return node;
    }
  return node;
}

static struct node lookup(const char *path) {
  struct node node = {NODE_NONE, 0, 0, 0, false};
  if (!path || path[0] != '/')
    return node;
  if (!path[1]) {
    node.kind = NODE_ROOT;
    return node;
  }
  const char *name = path + 1;
  if (strncmp(name, "kernel", 6) == 0 && (!name[6] || name[6] == '/'))
    return lookup_kthread(name[6] ? name + 7 : name + 6);
  uint32_t pid, digits;
  bool is_self = strncmp(name, "self", 4) == 0 && (!name[4] || name[4] == '/');
  if (is_self) {
    pid = (uint32_t)process_current_pid();
    digits = 4;
  }
  if (is_self || parse_pid(name, &pid, &digits)) {
    if (!find_process(pid))
      return node;
    if (!name[digits]) {
      node.kind = NODE_PID_DIR;
      node.pid = pid;
      return node;
    }
    if (name[digits] != '/')
      return node;
    const char *rest = name + digits + 1;
    if (strcmp(rest, "ns") == 0) {
      node.kind = NODE_NS_DIR;
      node.pid = pid;
      return node;
    }
    if (strncmp(rest, "ns/", 3) == 0) {
      for (uint32_t type = 0; type < NS_TYPE_COUNT; type++)
        if (strcmp(rest + 3, ns_type_name(type)) == 0) {
          node.kind = NODE_NS_FILE;
          node.pid = pid;
          node.ns_type = type;
          return node;
        }
      return node;
    }
    for (uint32_t i = 0; i < PID_COUNT; i++)
      if (strcmp(rest, pid_entries[i].name) == 0) {
        node.kind = NODE_FILE;
        node.generate = pid_entries[i].generate;
        node.pid = pid;
        return node;
      }
    return node;
  }
  for (uint32_t i = 0; i < ROOT_COUNT; i++)
    if (strcmp(name, root_entries[i].name) == 0) {
      node.kind = NODE_FILE;
      node.generate = root_entries[i].generate;
      return node;
    }
  return node;
}

static int32_t procfs_open(void *context, const char *path) {
  (void)context;
  struct node node = lookup(path);
  if (node.kind == NODE_NONE)
    return FS_ERROR_NOT_FOUND;
  if (node.kind != NODE_FILE && node.kind != NODE_NS_FILE)
    return FS_ERROR_NOT_FILE;
  struct ns_common *ns = 0;
  if (node.kind == NODE_NS_FILE) {
    ns = proc_ns(node.pid, node.ns_type);
    if (!ns)
      return FS_ERROR_NOT_FOUND;
  }
  for (int32_t i = 0; i < PROCFS_MAX_OPEN; i++) {
    if (files[i].used)
      continue;
    struct pbuf out = {files[i].data, PROCFS_BUFFER, 0};
    files[i].data[0] = '\0';
    files[i].ns = ns;
    if (node.kind == NODE_FILE)
      node.generate(&out, node.pid);
    files[i].used = true;
    files[i].length = out.length;
    files[i].position = 0;
    return i;
  }
  ns_put(ns);
  return FS_ERROR_NO_SPACE;
}

static struct procfs_file *get_file(int32_t descriptor) {
  if (descriptor < 0 || descriptor >= PROCFS_MAX_OPEN || !files[descriptor].used)
    return 0;
  return &files[descriptor];
}

static int32_t procfs_read(void *context, int32_t descriptor, void *buffer,
                           uint32_t count) {
  (void)context;
  struct procfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  if (file->position >= file->length)
    return 0;
  uint32_t remaining = file->length - file->position;
  uint32_t amount = count < remaining ? count : remaining;
  memcpy(buffer, file->data + file->position, amount);
  file->position += amount;
  return (int32_t)amount;
}

static int64_t procfs_seek(void *context, int32_t descriptor, int64_t offset,
                           uint32_t whence) {
  (void)context;
  struct procfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  int64_t base = whence == SEEK_CUR   ? (int64_t)file->position
                 : whence == SEEK_END ? (int64_t)file->length
                                      : 0;
  int64_t target = base + offset;
  if (target < 0)
    return FS_ERROR_INVALID;
  if (target > (int64_t)file->length)
    target = file->length;
  file->position = (uint32_t)target;
  return target;
}

static int32_t procfs_close(void *context, int32_t descriptor) {
  (void)context;
  struct procfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  ns_put(file->ns);
  file->ns = 0;
  file->used = false;
  return 0;
}

static int32_t procfs_stat(void *context, const char *path,
                           struct file_stat_info *out) {
  (void)context;
  struct node node = lookup(path);
  if (node.kind == NODE_NONE)
    return FS_ERROR_NOT_FOUND;
  out->size = 0;
  out->is_directory = node.kind != NODE_FILE && node.kind != NODE_NS_FILE;
  out->reserved = FS_NODE_FILE;
  return 0;
}

static void fill_short(struct fs_directory_entry *entry, const char *name,
                       uint8_t attributes) {
  strncpy(entry->name, name, FS_DIRECTORY_NAME_CAPACITY - 1);
  entry->name[FS_DIRECTORY_NAME_CAPACITY - 1] = '\0';
  entry->size = 0;
  entry->attributes = attributes;
}

static void fill_long(struct fs_directory_entry_long *entry, const char *name,
                      uint8_t attributes) {
  strncpy(entry->name, name, FS_LONG_NAME_CAPACITY - 1);
  entry->name[FS_LONG_NAME_CAPACITY - 1] = '\0';
  entry->size = 0;
  entry->attributes = attributes;
}

static int32_t list_node(const char *path, void *entries, uint32_t capacity,
                         bool long_names) {
  struct node node = lookup(path);
  if (node.kind == NODE_NONE)
    return FS_ERROR_NOT_FOUND;
  if (node.kind == NODE_FILE || node.kind == NODE_NS_FILE)
    return FS_ERROR_NOT_DIR;
  uint32_t count = 0;
  char name[16];
#define ADD(text, attributes)                                                  \
  do {                                                                         \
    if (count < capacity) {                                                    \
      if (long_names)                                                          \
        fill_long(&((struct fs_directory_entry_long *)entries)[count], text,   \
                  attributes);                                                 \
      else                                                                     \
        fill_short(&((struct fs_directory_entry *)entries)[count], text,       \
                   attributes);                                                \
      count++;                                                                 \
    }                                                                          \
  } while (0)
  if (node.kind == NODE_ROOT) {
    for (uint32_t i = 0; i < ROOT_COUNT; i++)
      ADD(root_entries[i].name, 0);
    int32_t processes = snapshot_processes();
    for (int32_t i = 0; i < processes; i++) {
      kformat(name, sizeof(name), "%u", process_list[i].pid);
      ADD(name, FS_ATTRIBUTE_DIRECTORY);
    }
    ADD("kernel", FS_ATTRIBUTE_DIRECTORY);
  } else if (node.kind == NODE_KERNEL_DIR) {
    uint32_t kthreads = scheduler_kthread_list(kthread_list, PROCFS_MAX_KTHREADS);
    for (uint32_t i = 0; i < kthreads; i++) {
      kformat(name, sizeof(name), "%u", PROCESS_KTHREAD_PID_BASE + kthread_list[i].tid);
      ADD(name, FS_ATTRIBUTE_DIRECTORY);
    }
  } else if (node.kind == NODE_NS_DIR) {
    for (uint32_t type = 0; type < NS_TYPE_COUNT; type++)
      ADD(ns_type_name(type), 0);
  } else {
    for (uint32_t i = 0; i < PID_COUNT; i++)
      ADD(pid_entries[i].name, 0);
    if (!node.kernel)
      ADD("ns", FS_ATTRIBUTE_DIRECTORY);
  }
#undef ADD
  return (int32_t)count;
}

static int32_t procfs_list(void *context, const char *path,
                           struct fs_directory_entry *entries,
                           uint32_t capacity) {
  (void)context;
  return list_node(path, entries, capacity, false);
}

static int32_t procfs_list_long(void *context, const char *path,
                                struct fs_directory_entry_long *entries,
                                uint32_t capacity) {
  (void)context;
  return list_node(path, entries, capacity, true);
}

static int32_t procfs_readlink(void *context, const char *path, char *out,
                               uint32_t capacity) {
  (void)context;
  struct node node = lookup(path);
  if (node.kind != NODE_NS_FILE)
    return node.kind == NODE_NONE ? FS_ERROR_NOT_FOUND : FS_ERROR_INVALID;
  struct ns_common *ns = proc_ns(node.pid, node.ns_type);
  if (!ns)
    return FS_ERROR_NOT_FOUND;
  int32_t length = kformat(out, capacity, "%s:[%llu]", ns_type_name(node.ns_type),
                           (unsigned long long)ns->id);
  ns_put(ns);
  return length;
}

static struct ns_common *procfs_ns_get(void *context, int32_t descriptor) {
  (void)context;
  struct procfs_file *file = get_file(descriptor);
  if (!file || !file->ns)
    return 0;
  ns_get(file->ns);
  return file->ns;
}

const struct vfs_fs_ops vfs_procfs_ops = {
    .name = "procfs",
    .open = procfs_open,
    .read = procfs_read,
    .seek = procfs_seek,
    .close = procfs_close,
    .stat = procfs_stat,
    .list = procfs_list,
    .list_long = procfs_list_long,
    .readlink = procfs_readlink,
    .ns_get = procfs_ns_get,
};
