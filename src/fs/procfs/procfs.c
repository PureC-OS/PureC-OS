#include <arch/arch.h>
#include <fs/proc_dir.h>
#include <fs/vfs/fs_registry.h>
#include <fs/vfs/vfs_backends.h>
#include <fs/vfs/vfs.h>
#include <arch/x86_64/idt/include/idt.h>
#include <arch/x86_64/boot/boot_options.h>
#include <drivers/interrupts/timer.h>
#include <io/storage/block_device.h>
#include <uapi/fs/fs_types.h>
#include <uapi/kernel/monitor.h>
#include <uapi/fs/stat.h>
#include <uapi/drivers/storage_types.h>
#include <mm/swap.h>
#include <kernel/diagnostics/build_stamp.h>
#include <kernel/ns/nsproxy.h>
#include <fs/vfs/rootfs.h>
#include <kernel/postmortem/region.h>
#include <kernel/postmortem/sysrq.h>
#include <kernel/process/scheduler.h>
#include <kernel/process/process.h>
#include <kernel/smp/cpu.h>
#include <lib/format.h>
#include <lib/string.h>
#include <mm/kmalloc.h>
#include <mm/pmm.h>
#include <mm/slab.h>


struct pbuf {
  char *data;
  uint32_t capacity;
  uint32_t length;
};

typedef void (*generator_fn)(struct pbuf *out, uint32_t pid);

typedef int32_t (*writer_fn)(const char *data, uint32_t length);

struct proc_entry {
  const char *name;
  generator_fn generate;
  writer_fn write;
};

struct procfs_file {
  uint32_t length;
  uint32_t position;
  struct ns_common *ns;
  writer_fn write;
  char *data;
};

static struct procfs_file **files;
static uint32_t file_capacity;
static struct process_monitor_info *process_cache;
static uint32_t process_cache_capacity;
static uint32_t process_cache_count;

static int32_t snapshot_processes(struct process_monitor_info **out) {
  uint32_t hint = process_cache_count;
  for (int attempt = 0; attempt < 4; attempt++) {
    if (process_cache_capacity < hint + 32) {
      uint32_t capacity = hint + 64;
      struct process_monitor_info *grown =
          krealloc(process_cache, sizeof(struct process_monitor_info) * capacity);
      if (!grown)
        break;
      process_cache = grown;
      process_cache_capacity = capacity;
    }
    if (!process_lock_try())
      break;
    int32_t count = process_monitor_list(process_cache, process_cache_capacity);
    process_unlock();
    if (count < 0)
      break;
    if ((uint32_t)count <= process_cache_capacity) {
      process_cache_count = (uint32_t)count;
      break;
    }
    hint = (uint32_t)count;
  }
  *out = 0;
  if (process_cache_count) {
    *out = kmemdup(process_cache,
                   sizeof(struct process_monitor_info) * process_cache_count);
    if (!*out)
      return 0;
  }
  return (int32_t)process_cache_count;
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
  if (!out->data)
    return;
  va_list args;
  va_start(args, format);
  va_list again;
  va_copy(again, args);
  int32_t written = kvformat(out->data + out->length,
                             out->capacity - out->length, format, args);
  va_end(args);
  if (written >= 0 && (uint32_t)written >= out->capacity - out->length) {
    uint32_t capacity = out->length + (uint32_t)written + 1 + 256;
    char *grown = krealloc(out->data, capacity);
    if (!grown) {
      out->data[out->length] = '\0';
      va_end(again);
      return;
    }
    out->data = grown;
    out->capacity = capacity;
    written = kvformat(out->data + out->length, out->capacity - out->length,
                       format, again);
  }
  va_end(again);
  if (written > 0)
    out->length += (uint32_t)written;
}

static void emit_raw(struct pbuf *out, const void *data, uint32_t length) {
  if (!out->data)
    return;
  if (out->capacity - out->length <= length) {
    uint32_t capacity = out->length + length + 1;
    char *grown = krealloc(out->data, capacity);
    if (!grown)
      return;
    out->data = grown;
    out->capacity = capacity;
  }
  memcpy(out->data + out->length, data, length);
  out->length += length;
  out->data[out->length] = '\0';
}

static void seq_sink(void *context, const char *text, uint32_t length) {
  emit_raw(context, text, length);
}

static void generate_crashdump(struct pbuf *out, uint32_t pid) {
  (void)pid;
  const struct pm_dump_header *dump = pm_region_last_dump();
  if (dump && process_current_uid() == 0)
    emit_raw(out, dump, (uint32_t)dump->total_size);
}

static int32_t write_crashdump(const char *data, uint32_t length) {
  if (process_current_uid() != 0)
    return FS_ERROR_DENIED;
  if (length >= 5 && memcmp(data, "clear", 5) == 0)
    pm_region_clear_dump();
  return (int32_t)length;
}

static void generate_rootfs(struct pbuf *out, uint32_t pid) {
  (void)pid;
  char text[256];
  uint32_t n = rootfs_describe(text, sizeof(text));
  emit_raw(out, text, n);
}

static void generate_empty(struct pbuf *out, uint32_t pid) {
  (void)out;
  (void)pid;
}

static void generate_version(struct pbuf *out, uint32_t pid) {
  (void)pid;
  emit(out, "%s kernel %s (x86_64)\n", kernel_name, kernel_version);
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
static void generate_swaps(struct pbuf *out, uint32_t pid) {
  (void)pid;
  struct seq_out sink = {seq_sink, out};
  swap_show(&sink);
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
  struct process_monitor_info *list;
  int32_t processes = snapshot_processes(&list);
  uint32_t running = 0;
  for (int32_t i = 0; i < processes; i++)
    if (list[i].state == PROCESS_MONITOR_STATE_RUNNING)
      running++;
  kfree(list);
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
  uint32_t total = block_device_count();
  struct storage_device_info *devices =
      total ? kmalloc(sizeof(struct storage_device_info) * total) : 0;
  int32_t count = devices ? block_device_list(devices, total) : 0;
  emit(out, "name      sectors  sector-size  model\n");
  for (int32_t i = 0; i < count; i++)
    emit(out, "%-8s %8llu %12u  %s\n", devices[i].name, devices[i].sector_count,
         devices[i].sector_size, devices[i].model);
  kfree(devices);
}

static bool find_process(uint32_t pid, struct process_monitor_info *out) {
  struct process_monitor_info *list;
  int32_t count = snapshot_processes(&list);
  bool found = false;
  for (int32_t i = 0; i < count; i++)
    if (list[i].pid == pid) {
      *out = list[i];
      found = true;
      break;
    }
  kfree(list);
  return found;
}

static uint32_t snapshot_kthreads(struct kthread_info **out) {
  uint32_t capacity = 64;
  for (;;) {
    struct kthread_info *list = kmalloc(sizeof(struct kthread_info) * capacity);
    if (!list) {
      *out = 0;
      return 0;
    }
    uint32_t count = scheduler_kthread_list(list, capacity);
    if (count < capacity) {
      *out = list;
      return count;
    }
    kfree(list);
    capacity *= 2;
  }
}

static bool find_kthread(uint32_t pid, struct kthread_info *out) {
  if (pid < PROCESS_KTHREAD_PID_BASE)
    return false;
  struct kthread_info *list;
  uint32_t count = snapshot_kthreads(&list);
  bool found = false;
  for (uint32_t i = 0; i < count; i++)
    if (list[i].tid == pid - PROCESS_KTHREAD_PID_BASE) {
      *out = list[i];
      found = true;
      break;
    }
  kfree(list);
  return found;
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
  struct kthread_info kthread;
  if (find_kthread(pid, &kthread)) {
    generate_kthread_status(out, &kthread, pid);
    return;
  }
  struct process_monitor_info info;
  if (!find_process(pid, &info))
    return;
  const struct process_monitor_info *process = &info;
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
  struct kthread_info kthread;
  if (find_kthread(pid, &kthread)) {
    char name[48];
    kthread_name(&kthread, name, sizeof(name));
    emit(out, "%s\n", name);
    return;
  }
  struct process_monitor_info process;
  if (find_process(pid, &process))
    emit(out, "%s\n", process.name);
}

static void generate_pid_cmdline(struct pbuf *out, uint32_t pid) {
  struct kthread_info kthread;
  if (find_kthread(pid, &kthread)) {
    generate_pid_name(out, pid);
    return;
  }
  struct process_monitor_info process;
  if (!find_process(pid, &process))
    return;
  struct process_proc_info extra;
  if (proc_info(pid, &extra) && extra.command_line[0])
    emit(out, "%s %s\n", process.name, extra.command_line);
  else
    emit(out, "%s\n", process.name);
}

static void generate_pid_cwd(struct pbuf *out, uint32_t pid) {
  struct kthread_info kthread;
  if (find_kthread(pid, &kthread)) {
    emit(out, "/\n");
    return;
  }
  struct process_proc_info extra;
  if (proc_info(pid, &extra))
    emit(out, "%s\n", extra.cwd[0] ? extra.cwd : "/");
}

static void generate_pid_exe(struct pbuf *out, uint32_t pid) {
  char path[PROCESS_EXE_CAPACITY];
  if (process_exe_get(pid, path, sizeof(path)))
    emit(out, "%s", path);
}

/* seq pid родители,через,запятую имя */
static void generate_oom_kills(struct pbuf *out, uint32_t pid) {
  (void)pid;
  struct process_oom_event *events = kmalloc(sizeof(*events) * PROCESS_OOM_EVENTS);
  if (!events)
    return;
  uint32_t count = process_oom_events(events, PROCESS_OOM_EVENTS);
  for (uint32_t i = 0; i < count; i++) {
    emit(out, "%u %u ", events[i].seq, events[i].pid);
    for (uint32_t p = 0; p < PROCESS_OOM_PARENTS && events[i].parents[p]; p++)
      emit(out, p ? ",%u" : "%u", events[i].parents[p]);
    emit(out, "%s %s\n", events[i].parents[0] ? "" : "0", events[i].name);
  }
  kfree(events);
}

static const struct proc_entry root_entries[] = {
    {"version", generate_version},       {"uptime", generate_uptime},
    {"cmdline", generate_cmdline},
    {"meminfo", generate_meminfo},       {"slabinfo", generate_slabinfo}, {"swaps", generate_swaps},       {"cpuinfo", generate_cpuinfo},
    {"stat", generate_stat},             {"oom_kills", generate_oom_kills},
    {"mounts", generate_mounts},         {"interrupts", generate_interrupts},
    {"filesystems", generate_filesystems},
    {"partitions", generate_partitions},
    {"sysrq-trigger", generate_empty, sysrq_trigger},
    {"crashdump", generate_crashdump, write_crashdump},
    {"rootfs", generate_rootfs}};

static const struct proc_entry pid_entries[] = {
    {"mounts", generate_mounts}, {"status", generate_pid_status}, {"name", generate_pid_name},
    {"cmdline", generate_pid_cmdline}, {"cwd", generate_pid_cwd},
    {"exe", generate_pid_exe}};

#define ROOT_COUNT (sizeof(root_entries) / sizeof(root_entries[0]))
#define PID_COUNT (sizeof(pid_entries) / sizeof(pid_entries[0]))

enum node_kind { NODE_NONE, NODE_ROOT, NODE_KERNEL_DIR, NODE_FILE, NODE_PID_DIR, NODE_NS_DIR, NODE_NS_FILE, NODE_SUBDIR, NODE_SUBDIR_FILE };

struct node {
  enum node_kind kind;
  generator_fn generate;
  writer_fn write;
  uint32_t pid;
  uint32_t ns_type;
  bool kernel;
  struct proc_dir *dir;
  struct proc_dir_entry *entry;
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
  struct node node = {.kind = NODE_NONE, .kernel = true};
  if (!name[0]) {
    node.kind = NODE_KERNEL_DIR;
    return node;
  }
  uint32_t pid, digits;
  struct kthread_info kthread;
  if (!parse_pid(name, &pid, &digits) || !find_kthread(pid, &kthread))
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
  struct node node = {.kind = NODE_NONE, .kernel = false};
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
    struct process_monitor_info process;
    if (!find_process(pid, &process))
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
  uint32_t length = 0;
  while (name[length] && name[length] != '/')
    length++;
  struct proc_dir *dir = proc_dir_find(name, length);
  if (dir) {
    struct proc_dir_entry *entry =
        name[length] ? proc_dir_entry_find(dir, name + length + 1) : 0;
    if (entry) {
      node.kind = NODE_SUBDIR_FILE;
      node.entry = entry;
      node.write = entry->write;
    } else if (!name[length]) {
      node.kind = NODE_SUBDIR;
      node.dir = dir;
    }
    return node;
  }
  for (uint32_t i = 0; i < ROOT_COUNT; i++)
    if (strcmp(name, root_entries[i].name) == 0) {
      node.kind = NODE_FILE;
      node.generate = root_entries[i].generate;
      node.write = root_entries[i].write;
      return node;
    }
  return node;
}

static bool exe_link(const char *path, uint32_t *pid) {
  uint32_t digits;
  if (!path || path[0] != '/')
    return false;
  path++;
  if (strncmp(path, "self/", 5) == 0) {
    *pid = (uint32_t)process_current_pid();
    digits = 4;
  } else if (!parse_pid(path, pid, &digits))
    return false;
  return strcmp(path + digits, "/exe") == 0;
}

static int32_t procfs_link_walk(void *context, const char *path, bool follow_last,
                                char *target, uint32_t capacity, uint32_t *consumed) {
  (void)context;
  uint32_t pid;
  if (!follow_last || !exe_link(path, &pid) || !process_exe_get(pid, target, capacity))
    return 0;
  *consumed = (uint32_t)strlen(path);
  return 1;
}

static int32_t procfs_open(void *context, const char *path) {
  (void)context;
  struct node node = lookup(path);
  if (node.kind == NODE_NONE)
    return FS_ERROR_NOT_FOUND;
  if (node.kind != NODE_FILE && node.kind != NODE_NS_FILE && node.kind != NODE_SUBDIR_FILE)
    return FS_ERROR_NOT_FILE;
  if (node.kind == NODE_SUBDIR_FILE && node.entry->root_only &&
      process_current_uid() != 0)
    return FS_ERROR_DENIED;
  struct ns_common *ns = 0;
  if (node.kind == NODE_NS_FILE) {
    ns = proc_ns(node.pid, node.ns_type);
    if (!ns)
      return FS_ERROR_NOT_FOUND;
  }
  struct pbuf out = {kmalloc(256), 256, 0};
  if (!out.data) {
    ns_put(ns);
    return FS_ERROR_NO_SPACE;
  }
  out.data[0] = '\0';
  if (node.kind == NODE_FILE)
    node.generate(&out, node.pid);
  if (node.kind == NODE_SUBDIR_FILE) {
    struct seq_out sink = {seq_sink, &out};
    node.entry->show(&sink);
  }
  uint32_t slot = 0;
  while (slot < file_capacity && files[slot])
    slot++;
  if (slot >= file_capacity) {
    uint32_t capacity = file_capacity ? file_capacity * 2 : 16;
    struct procfs_file **grown = krealloc(files, sizeof(struct procfs_file *) * capacity);
    if (!grown) {
      kfree(out.data);
      ns_put(ns);
      return FS_ERROR_NO_SPACE;
    }
    memset(grown + file_capacity, 0,
           sizeof(struct procfs_file *) * (capacity - file_capacity));
    files = grown;
    file_capacity = capacity;
  }
  struct procfs_file *file = kzalloc(sizeof(*file));
  if (!file) {
    kfree(out.data);
    ns_put(ns);
    return FS_ERROR_NO_SPACE;
  }
  file->data = out.data;
  file->length = out.length;
  file->ns = ns;
  file->write = node.write;
  files[slot] = file;
  return (int32_t)slot;
}

static struct procfs_file *get_file(int32_t descriptor) {
  if (descriptor < 0 || (uint32_t)descriptor >= file_capacity)
    return 0;
  return files[descriptor];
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

static int32_t procfs_pwrite(void *context, int32_t descriptor, uint64_t offset,
                             const void *buffer, uint32_t count) {
  (void)context;
  (void)offset;
  struct procfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  if (!file->write)
    return FS_ERROR_READ_ONLY;
  return file->write((const char *)buffer, count);
}

static int32_t procfs_fsize(void *context, int32_t descriptor, uint64_t *size) {
  (void)context;
  struct procfs_file *file = get_file(descriptor);
  if (!file)
    return FS_ERROR_INVALID;
  *size = file->length;
  return 0;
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
  kfree(file->data);
  kfree(file);
  files[descriptor] = 0;
  return 0;
}

static int32_t procfs_stat(void *context, const char *path,
                           struct file_stat_info *out) {
  (void)context;
  struct node node = lookup(path);
  if (node.kind == NODE_NONE)
    return FS_ERROR_NOT_FOUND;
  out->size = 0;
  out->is_directory = node.kind != NODE_FILE && node.kind != NODE_NS_FILE &&
                      node.kind != NODE_SUBDIR_FILE;
  out->reserved = FS_NODE_FILE;
  return 0;
}

static int32_t procfs_stat_ex(void *context, const char *path,
                              struct file_stat_ex *out) {
  struct file_stat_info info;
  int32_t status = procfs_stat(context, path, &info);
  if (status < 0)
    return status;
  uint32_t pid;
  out->is_directory = info.is_directory;
  out->flags = exe_link(path, &pid) ? FILE_STAT_FLAG_SYMLINK : 0;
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
  if (node.kind == NODE_FILE || node.kind == NODE_NS_FILE || node.kind == NODE_SUBDIR_FILE)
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
    struct process_monitor_info *list;
    int32_t processes = snapshot_processes(&list);
    for (int32_t i = 0; i < processes; i++) {
      kformat(name, sizeof(name), "%u", list[i].pid);
      ADD(name, FS_ATTRIBUTE_DIRECTORY);
    }
    kfree(list);
    ADD("kernel", FS_ATTRIBUTE_DIRECTORY);
    for (struct proc_dir *dir = proc_dir_first(); dir; dir = proc_dir_next(dir))
      ADD(dir->name, FS_ATTRIBUTE_DIRECTORY);
  } else if (node.kind == NODE_SUBDIR) {
    for (struct proc_dir_entry *e = proc_dir_entry_first(node.dir); e;
         e = proc_dir_entry_next(e))
      ADD(e->name, 0);
  } else if (node.kind == NODE_KERNEL_DIR) {
    struct kthread_info *list;
    uint32_t kthreads = snapshot_kthreads(&list);
    for (uint32_t i = 0; i < kthreads; i++) {
      kformat(name, sizeof(name), "%u", PROCESS_KTHREAD_PID_BASE + list[i].tid);
      ADD(name, FS_ATTRIBUTE_DIRECTORY);
    }
    kfree(list);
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
  uint32_t pid;
  if (exe_link(path, &pid))
    return process_exe_get(pid, out, capacity) ? (int32_t)strlen(out) : FS_ERROR_NOT_FOUND;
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
    .pwrite = procfs_pwrite,
    .fsize = procfs_fsize,
    .close = procfs_close,
    .stat = procfs_stat,
    .stat_ex = procfs_stat_ex,
    .list = procfs_list,
    .list_long = procfs_list_long,
    .readlink = procfs_readlink,
    .link_walk = procfs_link_walk,
    .ns_get = procfs_ns_get,
};
