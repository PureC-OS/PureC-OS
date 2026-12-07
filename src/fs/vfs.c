#include "../kernel/sync/mutex.h"
static mutex_t vfs_mutex;
#include "../io/storage/block_device.h"
#include "../kernel/diagnostics/klog.h"
#include "../kernel/ns/mnt.h"
#include "../kernel/process/process.h"
#include "../kernel/process/scheduler.h"
#include "../kernel/syscall/syscall.h"
#include "../kernel/time/wallclock.h"
#include "../lib/string.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "fs_registry.h"
#include "initramfs.h"
#include "vfs.h"
#include "vfs_alias.h"
#include "vfs_backends.h"
#include "vfs_mount.h"
#include "vfs_path.h"
#include "vfs_perm.h"

#define VFS_HANDLE_INITIAL 32
#define VFS_KLOG_WINDOW (8 * 1024 * 1024)

enum vfs_handle_type {
  VFS_HANDLE_NONE,
  VFS_HANDLE_BACKEND,
  VFS_HANDLE_MEMORY,
  VFS_HANDLE_KLOG,
  VFS_HANDLE_WRITABLE
};

static uint8_t vfs_active_fs = VFS_FS_EXT2;
static struct fs_instance *root_instance;
static bool mounts_ready;

struct vfs_handle {
  enum vfs_handle_type type;
  int32_t backend_descriptor;
  struct vfs_mount *mount;
  const char *data;
  uint32_t size;
  uint32_t position;
  uint64_t klog_cursor;
  bool klog_data_lost;
  uint32_t refs;
  uint32_t wflags;
  char path[VFS_PATH_MAX];
};

struct vfs_resolved {
  struct vfs_mount *mount;
  const char *relative;
  const char *rest;
  uint32_t root_length;
  char path[VFS_PATH_MAX];
  char rel[VFS_PATH_MAX];
};

static struct vfs_handle *handles;

static bool path_equals(const char *left, const char *right) {
  return left && right && strcmp(left, right) == 0;
}

static void copy_name(char destination[FS_DIRECTORY_NAME_CAPACITY],
                      const char *source) {
  uint32_t i = 0;
  while (source[i] && i + 1 < FS_DIRECTORY_NAME_CAPACITY) {
    destination[i] = source[i];
    i++;
  }
  destination[i] = '\0';
}

static void copy_name_long(char destination[FS_LONG_NAME_CAPACITY],
                           const char *source) {
  uint32_t i = 0;
  while (source[i] && i + 1 < FS_LONG_NAME_CAPACITY) {
    destination[i] = source[i];
    i++;
  }
  destination[i] = '\0';
}

static void log_mount(const char *path);

static bool live_mode;
static bool tmpfs_synced;

static void mount_tmpfs(const char *path, const char *const *seed) {
  if (vfs_mount_at_in(&init_mnt_ns, path))
    return;
  void *instance = vfs_tmpfs_create();
  if (!instance)
    return;
  struct vfs_super *super =
      vfs_super_create(&vfs_tmpfs_ops, instance, "tmpfs", vfs_tmpfs_destroy);
  if (!super) {
    vfs_tmpfs_destroy(instance);
    return;
  }
  int32_t added = vfs_mount_add_super(&init_mnt_ns, path, super, 0, 0);
  vfs_super_put(super);
  if (added < 0)
    return;
  for (uint32_t i = 0; seed && seed[i]; i++)
    (void)vfs_tmpfs_ops.create_directory(instance, seed[i]);
  log_mount(path);
  if (path_equals(path, "/tmp") || path_equals(path, "/run")) {
    struct vfs_perm_meta shared = {01777, 0, 0};
    (void)vfs_perm_set(path, &shared);
  }
}

static void unmount_live_tmpfs(const char *path) {
  const struct vfs_mount *mount = vfs_mount_at_in(&init_mnt_ns, path);
  if (mount && mount->ops == &vfs_tmpfs_ops)
    (void)vfs_mount_remove(path);
}

static void sync_tmpfs_mounts(void) {
  if (tmpfs_synced || !pmm_is_ready())
    return;
  tmpfs_synced = true;
  mount_tmpfs("/tmp", 0);
  mount_tmpfs("/run", 0);
  if (live_mode) {
    static const char *const var_seed[] = {"/log", "/tmp", "/cache", 0};
    mount_tmpfs("/var", var_seed);
    mount_tmpfs("/home", 0);
    mount_tmpfs("/root", 0);
  } else {
    unmount_live_tmpfs("/var");
    unmount_live_tmpfs("/home");
    unmount_live_tmpfs("/root");
  }
}

static void ensure_mounts(void) {
  if (mounts_ready) {
    sync_tmpfs_mounts();
    return;
  }
  mounts_ready = true;
  (void)vfs_mount_replace("/", &vfs_initramfs_ops, 0, "initramfs",
                          VFS_MOUNT_READ_ONLY);
  (void)vfs_mount_replace("/kernel", &vfs_kernelfs_ops, 0, "kernelfs",
                          VFS_MOUNT_READ_ONLY);
  (void)vfs_mount_replace("/dev", &vfs_devfs_ops, 0, "devfs", 0);
  (void)vfs_mount_replace("/proc", &vfs_procfs_ops, 0, "proc",
                          VFS_MOUNT_READ_ONLY);
  (void)vfs_mount_replace("/sys", &vfs_sysfs_ops, 0, "sysfs",
                          VFS_MOUNT_READ_ONLY);
  log_mount("/kernel");
  log_mount("/dev");
  log_mount("/proc");
  log_mount("/sys");
  sync_tmpfs_mounts();
}

static void log_mount(const char *path) {
  const struct vfs_mount *mount = vfs_mount_at_in(&init_mnt_ns, path);
  if (mount)
    klogf(KLOG_INFO, "vfs: %s on %s type %s%s", mount->super->source, mount->path,
          mount->ops->name,
          (mount->flags & VFS_MOUNT_READ_ONLY) ? " (ro)" : "");
}

static void instance_release(void *owner) { fs_instance_put(owner); }

static struct vfs_super *super_of_instance(struct fs_instance *instance,
                                           const char *source) {
  struct vfs_super *super =
      vfs_super_create(instance->driver->ops, instance->context,
                       source ? source : instance->source.device, 0);
  if (!super)
    return 0;
  vfs_super_set_owner(super, fs_instance_ref(instance), instance_release);
  return super;
}

static int32_t mount_instance_at(const char *path, struct fs_instance *instance,
                                 uint32_t flags) {
  struct vfs_super *super = super_of_instance(instance, 0);
  if (!super)
    return FS_ERROR_NO_SPACE;
  int32_t status = vfs_mount_replace_super(path, super, flags);
  vfs_super_put(super);
  return status;
}

static void set_root_ops(uint8_t fs_type) {
  ensure_mounts();
  vfs_active_fs = fs_type;
  live_mode = fs_type == VFS_FS_INITRAMFS;
  tmpfs_synced = false;
  if (fs_type == VFS_FS_INITRAMFS)
    (void)vfs_mount_replace("/", &vfs_initramfs_ops, 0, "initramfs",
                            VFS_MOUNT_READ_ONLY);
  else if (root_instance)
    (void)mount_instance_at("/", root_instance, 0);
  log_mount("/");
  sync_tmpfs_mounts();
}

static bool mount_ready(const struct vfs_mount *mount);

static int32_t splice_link(const struct vfs_resolved *resolved,
                           uint32_t consumed, const char *target, char *out,
                           uint32_t capacity) {
  char joined[VFS_PATH_MAX * 2];
  uint32_t prefix = (uint32_t)(resolved->rest - resolved->path);
  const char *rest = resolved->relative + consumed;
  consumed = consumed > resolved->root_length ? consumed - resolved->root_length
                                              : 0;
  uint32_t length = 0;
  if (target[0] != '/') {
    uint32_t base = prefix + consumed;
    while (base > 0 && resolved->path[base - 1] == '/')
      base--;
    while (base > 0 && resolved->path[base - 1] != '/')
      base--;
    if (base + 1 > sizeof(joined))
      return FS_ERROR_INVALID;
    memcpy(joined, resolved->path, base);
    length = base;
    if (!length)
      joined[length++] = '/';
  }
  uint32_t target_length = (uint32_t)strlen(target);
  uint32_t rest_length = (uint32_t)strlen(rest);
  if (length + target_length + rest_length + 2 > sizeof(joined))
    return FS_ERROR_INVALID;
  memcpy(joined + length, target, target_length);
  length += target_length;
  if (rest_length && rest[0] != '/')
    joined[length++] = '/';
  memcpy(joined + length, rest, rest_length);
  length += rest_length;
  joined[length] = '\0';
  return vfs_path_normalize(joined, out, capacity) < 0 ? FS_ERROR_INVALID : 0;
}

static int32_t resolve_mode(const char *input, struct vfs_resolved *resolved,
                            bool follow_last) {
  ensure_mounts();
  if (!input || !input[0])
    return FS_ERROR_INVALID;
  char current[VFS_PATH_MAX];
  if (input[0] != '/') {
    if (strlen(input) + 2 > sizeof(current))
      return FS_ERROR_INVALID;
    current[0] = '/';
    strcpy(current + 1, input);
  } else {
    if (strlen(input) + 1 > sizeof(current))
      return FS_ERROR_INVALID;
    strcpy(current, input);
  }
  for (uint32_t hops = 0;; hops++) {
    if (vfs_alias_resolve(current, resolved->path, sizeof(resolved->path)) < 0)
      return FS_ERROR_INVALID;
    resolved->mount = vfs_mount_find(
        resolved->path, &resolved->relative, resolved->rel,
        sizeof(resolved->rel), &resolved->rest, &resolved->root_length);
    if (!resolved->mount)
      return FS_ERROR_NOT_FOUND;
    const struct vfs_fs_ops *ops = resolved->mount->ops;
    if (!ops->link_walk || (!resolved->rest[0] && !resolved->root_length) ||
        !mount_ready(resolved->mount))
      return 0;
    char target[VFS_PATH_MAX];
    uint32_t consumed = 0;
    int32_t found = ops->link_walk(resolved->mount->context,
                                   resolved->relative, follow_last, target,
                                   sizeof(target), &consumed);
    if (found < 0)
      return found;
    if (!found)
      return 0;
    if (hops + 1 > FS_SYMLINK_HOPS_MAX)
      return FS_ERROR_LOOP;
    int32_t status = splice_link(resolved, consumed, target, current,
                                 sizeof(current));
    if (status < 0)
      return status;
  }
}

static int32_t resolve(const char *input, struct vfs_resolved *resolved) {
  return resolve_mode(input, resolved, true);
}

static int32_t resolve_nofollow(const char *input,
                                struct vfs_resolved *resolved) {
  return resolve_mode(input, resolved, false);
}

static const char *const virtual_dirs[] = {"/mnt", "/opt", "/srv", "/usr/local",
                                           "/usr/local/bin", "/lost+found"};

#define VIRTUAL_DIR_COUNT (sizeof(virtual_dirs) / sizeof(virtual_dirs[0]))

static const char *child_name(const char *directory, uint32_t mount_children,
                              const char *const *virtual_names, uint32_t index) {
  if (index < mount_children)
    return vfs_mount_child_name(directory, index);
  return virtual_names[index - mount_children];
}

static bool is_virtual_dir(const char *path) {
  if (!live_mode)
    return false;
  for (uint32_t i = 0; i < VIRTUAL_DIR_COUNT; i++)
    if (strcmp(path, virtual_dirs[i]) == 0)
      return true;
  return false;
}

static uint32_t virtual_children(const char *directory, const char **names,
                                 uint32_t capacity) {
  uint32_t found = 0;
  if (!live_mode)
    return 0;
  char parent[VFS_PATH_MAX];
  for (uint32_t i = 0; i < VIRTUAL_DIR_COUNT && found < capacity; i++) {
    if (vfs_path_parent(virtual_dirs[i], parent, sizeof(parent)) < 0)
      continue;
    if (strcmp(parent, directory) == 0)
      names[found++] = vfs_path_basename(virtual_dirs[i]);
  }
  return found;
}

static bool mount_ready(const struct vfs_mount *mount);

static void parent_of(const char *path, char *out, uint32_t capacity) {
  uint32_t length = (uint32_t)strlen(path);
  if (length >= capacity)
    length = capacity - 1;
  memcpy(out, path, length);
  out[length] = '\0';
  while (length > 1 && out[length - 1] == '/')
    out[--length] = '\0';
  while (length > 1 && out[length - 1] != '/')
    length--;
  if (length > 1)
    length--;
  out[length] = '\0';
  if (!out[0]) {
    out[0] = '/';
    out[1] = '\0';
  }
}

static struct vfs_mount *meta_mount(const char *path, const char **relative,
                                    char *buffer, uint32_t capacity) {
  struct vfs_mount *mount = vfs_mount_find(path, relative, buffer, capacity, 0, 0);
  if (!mount || !mount->ops->get_meta || !mount->ops->set_meta ||
      !mount_ready(mount))
    return 0;
  return mount;
}

static bool overlay_file_meta(const char *path, struct vfs_perm_meta *meta) {
  const void *data = 0;
  uint32_t size = 0;
  if (!initramfs_is_mounted() || !initramfs_find(path, &data, &size))
    return false;
  const char *relative;
  char buffer[VFS_PATH_MAX];
  struct vfs_mount *mount = meta_mount(path, &relative, buffer, sizeof(buffer));
  if ((vfs_root_on_disk() || strncmp(path, "/etc/", 5) == 0) && mount &&
      mount->ops->get_meta(mount->context, relative, meta) >= 0)
    return true;
  if (vfs_perm_get(path, meta))
    return true;
  uint32_t cpio_mode, cpio_uid, cpio_gid;
  if (initramfs_find_meta(path, &cpio_mode, &cpio_uid, &cpio_gid) &&
      cpio_mode != 0644u) {
    meta->mode = (uint16_t)cpio_mode;
    meta->uid = cpio_uid;
    meta->gid = cpio_gid;
    return true;
  }
  const uint8_t *bytes = (const uint8_t *)data;
  bool elf = size >= 4 && bytes[0] == 0x7F && bytes[1] == 'E' &&
             bytes[2] == 'L' && bytes[3] == 'F';
  bool script = size >= 2 && bytes[0] == '#' && bytes[1] == '!';
  meta->mode = (elf || script) ? 0755u : 0644u;
  meta->uid = 0;
  meta->gid = 0;
  return true;
}

static void effective_meta(const char *path, bool directory,
                           struct vfs_perm_meta *meta) {
  if (!directory && overlay_file_meta(path, meta))
    return;
  const char *relative;
  char buffer[VFS_PATH_MAX];
  struct vfs_mount *mount = meta_mount(path, &relative, buffer, sizeof(buffer));
  if (mount && mount->ops->get_meta(mount->context, relative, meta) >= 0)
    return;
  if (!vfs_perm_get(path, meta))
    vfs_perm_default(meta, directory);
}

static int32_t store_meta(const char *path, const struct vfs_perm_meta *meta) {
  const char *relative;
  char buffer[VFS_PATH_MAX];
  struct vfs_mount *mount = meta_mount(path, &relative, buffer, sizeof(buffer));
  if (mount && !(mount->flags & VFS_MOUNT_READ_ONLY))
    return mount->ops->set_meta(mount->context, relative, meta);
  return vfs_perm_set(path, meta);
}

static int32_t check_traverse(const char *path) {
  uint32_t uid = process_current_uid();
  if (uid == 0 || !path || path[0] != '/')
    return 0;
  char prefix[VFS_PATH_MAX];
  uint32_t gid = process_current_gid();
  for (uint32_t i = 1; path[i] && i < sizeof(prefix); i++) {
    if (path[i] != '/')
      continue;
    memcpy(prefix, path, i);
    prefix[i] = '\0';
    struct vfs_perm_meta meta;
    effective_meta(prefix, true, &meta);
    if (!vfs_perm_allowed(uid, gid, &meta, VFS_PERM_X))
      return FS_ERROR_DENIED;
  }
  return 0;
}

static int32_t check_access(const char *path, bool directory, uint32_t want) {
  uint32_t uid = process_current_uid();
  if (uid == 0)
    return 0;
  int32_t walk = check_traverse(path);
  if (walk < 0)
    return walk;
  struct vfs_perm_meta meta;
  effective_meta(path, directory, &meta);
  return vfs_perm_allowed(uid, process_current_gid(), &meta, want)
             ? 0
             : FS_ERROR_DENIED;
}

static bool is_virtual_dir(const char *path);
static bool overlay_dir(const char *path);

static bool directory_exists(const char *path) {
  struct vfs_resolved resolved;
  if (resolve(path, &resolved) < 0)
    return false;
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  struct file_stat_info info;
  if (ops->stat && mount_ready(resolved.mount) &&
      ops->stat(resolved.mount->context, resolved.relative, &info) >= 0)
    return info.is_directory != 0;
  return is_virtual_dir(resolved.path) || overlay_dir(resolved.path);
}

static int32_t check_parent_write(const char *path) {
  char parent[VFS_PATH_MAX];
  parent_of(path, parent, sizeof(parent));
  if (process_current_uid() != 0 && !directory_exists(parent))
    return FS_ERROR_NOT_FOUND;
  return check_access(parent, true, VFS_PERM_W);
}

static bool path_exists(const struct vfs_resolved *resolved) {
  struct file_stat_info info;
  const struct vfs_fs_ops *ops = resolved->mount->ops;
  return ops->stat && mount_ready(resolved->mount) &&
         ops->stat(resolved->mount->context, resolved->relative, &info) >= 0;
}

static void own_created(const char *path, bool directory) {
  uint32_t uid = process_current_uid();
  if (uid == 0)
    return;
  struct vfs_perm_meta meta;
  vfs_perm_default(&meta, directory);
  meta.uid = uid;
  meta.gid = process_current_gid();
  (void)store_meta(path, &meta);
}

static int32_t check_write_target(const struct vfs_resolved *resolved,
                                  bool *created) {
  *created = false;
  if (process_current_uid() == 0)
    return 0;
  if (path_exists(resolved))
    return check_access(resolved->path, false, VFS_PERM_W);
  *created = true;
  return check_parent_write(resolved->path);
}

static bool mount_ready(const struct vfs_mount *mount) {
  return !mount->ops->is_ready || mount->ops->is_ready(mount->context);
}

static int32_t check_mutation(const struct vfs_mount *mount, const void *op) {
  if (mount->flags & VFS_MOUNT_READ_ONLY)
    return FS_ERROR_READ_ONLY;
  if (!op || !mount_ready(mount))
    return FS_ERROR_UNSUPPORTED;
  return 0;
}

static bool is_klog_path(const char *path) {
  return path &&
         (strcmp(path, "/kernel.log") == 0 || strcmp(path, "/dmesg.txt") == 0);
}

static bool overlay_find(const char *path, const void **data, uint32_t *size) {
  return initramfs_is_mounted() && initramfs_find(path, data, size);
}

bool vfs_root_on_disk(void) { return !live_mode; }

static bool overlay_take(const struct vfs_resolved *resolved, const void **data,
                         uint32_t *size) {
  if (!overlay_find(resolved->path, data, size))
    return false;
  if (live_mode)
    return true;
  const struct vfs_fs_ops *ops = resolved->mount->ops;
  struct file_stat_info info;
  if (ops->stat && mount_ready(resolved->mount) &&
      ops->stat(resolved->mount->context, resolved->relative, &info) >= 0 &&
      !info.is_directory)
    return false;
  return true;
}

static uint32_t klog_visible_size(void) {
  uint64_t total = klog_total_bytes();
  return total > VFS_KLOG_WINDOW ? VFS_KLOG_WINDOW : (uint32_t)total;
}

static uint32_t handles_capacity;
static uint64_t handles_phys;
static uint64_t handles_pages;

static bool handles_ensure(uint32_t want) {
  if (want < handles_capacity)
    return true;
  uint32_t grown = handles_capacity ? handles_capacity * 2 : VFS_HANDLE_INITIAL;
  if (grown < want)
    grown = want;
  if (grown > (1u << 20))
    return false;
  uint64_t pages = ((uint64_t)grown * sizeof(struct vfs_handle) + 4095) / 4096;
  uint64_t phys = pmm_allocate_contiguous(pages);
  if (!phys)
    return false;
  struct vfs_handle *tab = (struct vfs_handle *)pmm_physical_to_virtual(phys);
  memset(tab, 0, (size_t)(pages * 4096));
  if (handles && handles_capacity)
    memcpy(tab, handles, (size_t)handles_capacity * sizeof(struct vfs_handle));
  if (handles_phys)
    pmm_free_contiguous(handles_phys, handles_pages);
  handles = tab;
  handles_capacity = (uint32_t)((pages * 4096) / sizeof(struct vfs_handle));
  handles_phys = phys;
  handles_pages = pages;
  return true;
}

static int32_t allocate_handle(void) {
  for (uint32_t i = 0; i < handles_capacity; i++)
    if (handles[i].type == VFS_HANDLE_NONE)
      return (int32_t)i;
  uint32_t at = handles_capacity;
  if (!handles_ensure(at + 1))
    return FS_ERROR_NO_SPACE;
  return (int32_t)at;
}

static struct vfs_handle *get_handle(int32_t descriptor) {
  int32_t idx = descriptor - VFS_FD_BASE;
  if (idx < 0 || (uint32_t)idx >= handles_capacity)
    return 0;
  if (!handles || handles[idx].type == VFS_HANDLE_NONE)
    return 0;
  return &handles[idx];
}

const char *vfs_fs_type_name(uint8_t fs_type) {
  MUTEX_SCOPE(&vfs_mutex);
  if (fs_type == VFS_FS_EXT2)
    return root_instance ? root_instance->driver->name : "ext2";
  if (fs_type == VFS_FS_INITRAMFS)
    return "initramfs";
  return "unknown";
}

uint8_t vfs_root_fs_type(void) {
  MUTEX_SCOPE(&vfs_mutex);
  return vfs_active_fs;
}

void vfs_set_active_fs(uint8_t fs_type) {
  MUTEX_SCOPE(&vfs_mutex);
  set_root_ops(fs_type);
}

bool vfs_root_release_device(const char *device) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!root_instance || strcmp(root_instance->source.device, device) != 0 ||
      !initramfs_is_mounted())
    return false;
  struct fs_instance *previous = root_instance;
  root_instance = 0;
  set_root_ops(VFS_FS_INITRAMFS);
  fs_instance_put(previous);
  return true;
}

bool vfs_root_adopt(struct fs_instance *instance) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!instance)
    return false;
  struct fs_instance *previous = root_instance;
  root_instance = fs_instance_ref(instance);
  set_root_ops(VFS_FS_EXT2);
  fs_instance_put(previous);
  return true;
}

bool vfs_mount_boot(int32_t device) {
  MUTEX_SCOPE(&vfs_mutex);
  struct fs_driver *driver = fs_driver_request("fat32");
  if (!driver) {
    klog(KLOG_INFO, "vfs: fat32 driver unavailable, /boot not mounted");
    return false;
  }
  struct fs_instance *instance = fs_instance_get_esp(driver, device);
  if (!instance) {
    klog(KLOG_INFO, "vfs: no mountable EFI system partition found");
    return false;
  }
  int32_t status = mount_instance_at("/boot", instance, 0);
  klogf(status < 0 ? KLOG_WARN : KLOG_OK, "vfs: ESP %s lba %u on /boot: %s",
        instance->source.device, instance->source.lba,
        status < 0 ? "failed" : "mounted (rw)");
  fs_instance_put(instance);
  return status >= 0;
}

bool vfs_mount_root(void) {
  MUTEX_SCOPE(&vfs_mutex);
  return vfs_mount_root_with_fs(VFS_FS_AUTO);
}

bool vfs_mount_initramfs(void) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!initramfs_mount())
    return false;
  set_root_ops(VFS_FS_INITRAMFS);
  return true;
}

bool vfs_mount_root_with_fs(uint8_t fs_type) {
  MUTEX_SCOPE(&vfs_mutex);
  if (fs_type != VFS_FS_EXT2 && fs_type != VFS_FS_AUTO)
    return false;
  if (root_instance) {
    set_root_ops(VFS_FS_EXT2);
    return true;
  }
  struct fs_instance *found = fs_instance_probe_root();
  if (!found)
    return false;
  root_instance = found;
  set_root_ops(VFS_FS_EXT2);
  return true;
}

bool vfs_is_root_mounted(void) {
  MUTEX_SCOPE(&vfs_mutex);
  if (vfs_active_fs == VFS_FS_INITRAMFS)
    return initramfs_is_mounted();
  return root_instance != 0;
}

const char *vfs_root_device_name(void) {
  MUTEX_SCOPE(&vfs_mutex);
  if (vfs_active_fs == VFS_FS_INITRAMFS)
    return "initramfs";
  return root_instance ? root_instance->source.device : "none";
}

static int32_t vfs_open_checked(const char *path, bool check) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  if (check) {
    status = check_access(resolved.path, false, VFS_PERM_R);
    if (status < 0)
      return status;
  }
  int32_t idx = allocate_handle();
  if (idx < 0)
    return idx;
  struct vfs_handle *h = &handles[idx];
  memset(h, 0, sizeof(*h));
  h->refs = 1;
  h->backend_descriptor = -1;
  strncpy(h->path, resolved.path, sizeof(h->path) - 1);
  if (is_klog_path(resolved.path)) {
    h->type = VFS_HANDLE_KLOG;
    uint64_t total = klog_total_bytes();
    h->klog_cursor = total > VFS_KLOG_WINDOW ? total - VFS_KLOG_WINDOW : 0;
    return VFS_FD_BASE + idx;
  }
  const void *data = 0;
  uint32_t size = 0;
  if (overlay_take(&resolved, &data, &size)) {
    h->type = VFS_HANDLE_MEMORY;
    h->data = data;
    h->size = size;
    return VFS_FD_BASE + idx;
  }
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  if (ops->map && ops->map(resolved.mount->context, resolved.relative, &data,
                           &size) == 0) {
    h->type = VFS_HANDLE_MEMORY;
    h->data = data;
    h->size = size;
    return VFS_FD_BASE + idx;
  }
  int32_t backend = FS_ERROR_NOT_FOUND;
  if (ops->open && mount_ready(resolved.mount))
    backend = ops->open(resolved.mount->context, resolved.relative);
  if (backend < 0) {
    memset(h, 0, sizeof(*h));
    return backend;
  }
  h->type = VFS_HANDLE_BACKEND;
  h->backend_descriptor = backend;
  h->mount = vfs_mount_ref(resolved.mount);
  return VFS_FD_BASE + idx;
}

int32_t vfs_open(const char *path) { return vfs_open_checked(path, true); }

int32_t vfs_open_trusted(const char *path) {
  return vfs_open_checked(path, false);
}

int32_t vfs_read(int32_t descriptor, void *buffer, uint32_t count) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!buffer && count)
    return FS_ERROR_INVALID;
  struct vfs_handle *h = get_handle(descriptor);
  if (!h)
    return FS_ERROR_INVALID;
  if (h->type == VFS_HANDLE_WRITABLE && h->backend_descriptor >= 0) {
    if (!(h->wflags & 2U))
      return FS_ERROR_UNSUPPORTED;
    const struct vfs_fs_ops *ops = h->mount->ops;
    if (ops->seek(h->mount->context, h->backend_descriptor,
                  (int64_t)h->position, SEEK_SET) < 0)
      return 0;
    int32_t got = ops->read(h->mount->context, h->backend_descriptor, buffer,
                            count);
    if (got > 0)
      h->position += (uint32_t)got;
    return got;
  }
  if (h->type == VFS_HANDLE_WRITABLE) {
    if (!(h->wflags & 2U))
      return FS_ERROR_UNSUPPORTED;
    char path[VFS_PATH_MAX];
    strncpy(path, h->path, sizeof(path) - 1);
    path[sizeof(path) - 1] = '\0';
    uint32_t position = h->position;
    int32_t temporary = vfs_open(path);
    if (temporary < 0)
      return temporary;
    (void)vfs_seek(temporary, (int64_t)position, SEEK_SET);
    int32_t got = vfs_read(temporary, buffer, count);
    vfs_close(temporary);
    if (got > 0) {
      h = get_handle(descriptor);
      if (h)
        h->position += (uint32_t)got;
    }
    return got;
  }
  if (h->type == VFS_HANDLE_BACKEND) {
    if (!h->mount->ops->read)
      return FS_ERROR_UNSUPPORTED;
    return h->mount->ops->read(h->mount->context, h->backend_descriptor,
                               buffer, count);
  }
  if (h->type == VFS_HANDLE_KLOG) {
    uint32_t a = klog_read_since(&h->klog_cursor, (char *)buffer, count,
                                 &h->klog_data_lost);
    return (int32_t)a;
  }
  if (h->position >= h->size)
    return 0;
  uint32_t rem = h->size - h->position;
  uint32_t amt = count < rem ? count : rem;
  if (amt)
    memcpy(buffer, h->data + h->position, amt);
  h->position += amt;
  return (int32_t)amt;
}

int32_t vfs_open_flags(const char *path, uint32_t flags) {
  if (flags & 0400000U) {
    struct file_stat_ex link_info;
    if (vfs_lstat_ex(path, &link_info) >= 0 &&
        (link_info.flags & FILE_STAT_FLAG_SYMLINK))
      return FS_ERROR_LOOP;
  }
  uint32_t access = flags & 3U;
  bool create = (flags & 0100U) != 0;
  bool exclusive = (flags & 0200U) != 0;
  bool truncate = (flags & 01000U) != 0;
  if (access == 0 && !truncate)
    return vfs_open(path);
  struct file_stat_info info;
  bool exists = vfs_stat(path, &info) >= 0;
  if (exists && create && exclusive)
    return FS_ERROR_EXISTS;
  if (exists && info.is_directory)
    return FS_ERROR_INVALID;
  if (!exists) {
    if (!create)
      return FS_ERROR_NOT_FOUND;
    int32_t created = vfs_create_file(path);
    if (created < 0)
      return created;
  } else if (truncate) {
    int32_t cleared = vfs_write_file(path, "", 0);
    if (cleared < 0)
      return cleared;
  }
  if (access == 0)
    return vfs_open(path);
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  status = check_access(resolved.path, false, VFS_PERM_W);
  if (status < 0)
    return status;
  int32_t idx = allocate_handle();
  if (idx < 0)
    return idx;
  struct vfs_handle *h = &handles[idx];
  memset(h, 0, sizeof(*h));
  h->refs = 1;
  h->backend_descriptor = -1;
  h->type = VFS_HANDLE_WRITABLE;
  h->wflags = ((flags & 02000U) ? 1U : 0U) | (access == 2 ? 2U : 0U);
  strncpy(h->path, resolved.path, sizeof(h->path) - 1);
  const struct vfs_fs_ops *wops = resolved.mount->ops;
  if (wops->pwrite && wops->open && wops->fsize &&
      mount_ready(resolved.mount) && !is_klog_path(resolved.path) &&
      !overlay_find(resolved.path, &(const void *){0}, &(uint32_t){0})) {
    int32_t backend = wops->open(resolved.mount->context, resolved.relative);
    if (backend >= 0) {
      h->backend_descriptor = backend;
      h->mount = vfs_mount_ref(resolved.mount);
    }
  }
  if (h->backend_descriptor >= 0) {
    uint64_t end = 0;
    if ((h->wflags & 1U) &&
        h->mount->ops->fsize(h->mount->context, h->backend_descriptor, &end) >= 0)
      h->position = (uint32_t)end;
  } else if (h->wflags & 1U) {
    struct file_stat_info end_info;
    if (vfs_stat(h->path, &end_info) >= 0)
      h->position = (uint32_t)end_info.size;
  }
  return VFS_FD_BASE + idx;
}

#define VFS_RMW_LIMIT (64ULL * 1024ULL * 1024ULL)

static int32_t file_size_of(const char *path, uint64_t *size) {
  struct file_stat_info info;
  int32_t status = vfs_stat(path, &info);
  if (status < 0)
    return status;
  *size = info.size;
  return 0;
}

static int32_t load_prefix(const char *path, uint8_t *buffer, uint64_t length) {
  if (!length)
    return 0;
  int32_t fd = vfs_open(path);
  if (fd < 0)
    return fd;
  uint64_t done = 0;
  while (done < length) {
    uint64_t left = length - done;
    int32_t got = vfs_read(fd, buffer + done, left > 1048576 ? 1048576 : (uint32_t)left);
    if (got <= 0)
      break;
    done += (uint64_t)got;
  }
  vfs_close(fd);
  return 0;
}

static int32_t rewrite_file(const char *path, uint64_t offset, const void *data,
                            uint32_t count, uint64_t new_length) {
  uint64_t size = 0;
  (void)file_size_of(path, &size);
  uint64_t final_length = new_length;
  if (offset + count > final_length)
    final_length = offset + count;
  if (final_length > VFS_RMW_LIMIT)
    return FS_ERROR_NO_SPACE;
  uint64_t pages = (final_length + 4095) / 4096;
  uint64_t phys = pages ? pmm_allocate_contiguous(pages) : 0;
  if (pages && !phys)
    return FS_ERROR_NO_SPACE;
  uint8_t *buffer = phys ? (uint8_t *)pmm_physical_to_virtual(phys) : 0;
  uint64_t keep = size < final_length ? size : final_length;
  int32_t status = load_prefix(path, buffer, keep);
  if (status >= 0) {
    if (count)
      memcpy(buffer + offset, data, count);
    status = vfs_write_file(path, buffer ? (const void *)buffer : (const void *)"",
                            (uint32_t)final_length);
  }
  if (phys)
    pmm_free_contiguous(phys, pages);
  return status;
}

int32_t vfs_write(int32_t descriptor, const void *buffer, uint32_t count) {
  char path[VFS_PATH_MAX];
  uint64_t position;
  uint32_t wflags;
  {
    MUTEX_SCOPE(&vfs_mutex);
    struct vfs_handle *h = get_handle(descriptor);
    if (!h)
      return FS_ERROR_INVALID;
    if (h->type != VFS_HANDLE_WRITABLE)
      return FS_ERROR_UNSUPPORTED;
    if (h->backend_descriptor >= 0) {
      const struct vfs_fs_ops *ops = h->mount->ops;
      uint64_t at = h->position;
      if (h->wflags & 1U) {
        uint64_t end = 0;
        if (ops->fsize(h->mount->context, h->backend_descriptor, &end) >= 0)
          at = end;
      }
      if (!count) {
        h->position = (uint32_t)at;
        return 0;
      }
      int32_t written = ops->pwrite(h->mount->context, h->backend_descriptor,
                                    at, buffer, count);
      if (written > 0)
        h->position = (uint32_t)(at + (uint32_t)written);
      return written;
    }
    strncpy(path, h->path, sizeof(path) - 1);
    path[sizeof(path) - 1] = '\0';
    position = h->position;
    wflags = h->wflags;
  }
  if (!count)
    return 0;
  uint64_t size = 0;
  (void)file_size_of(path, &size);
  int32_t status;
  if ((wflags & 1U) || position == size) {
    status = vfs_append_file(path, buffer, count);
    position = size + count;
  } else {
    status = rewrite_file(path, position, buffer, count, size);
    if (status >= 0)
      position += count;
  }
  if (status < 0)
    return status;
  {
    MUTEX_SCOPE(&vfs_mutex);
    struct vfs_handle *h = get_handle(descriptor);
    if (h)
      h->position = (uint32_t)position;
  }
  return (int32_t)count;
}

int32_t vfs_handle_truncate(int32_t descriptor, uint64_t length) {
  char path[VFS_PATH_MAX];
  {
    MUTEX_SCOPE(&vfs_mutex);
    struct vfs_handle *h = get_handle(descriptor);
    if (!h || h->type != VFS_HANDLE_WRITABLE)
      return FS_ERROR_INVALID;
    if (h->backend_descriptor >= 0)
      return h->mount->ops->ftruncate(h->mount->context, h->backend_descriptor,
                                      length) < 0
                 ? FS_ERROR_NO_SPACE
                 : 0;
    strncpy(path, h->path, sizeof(path) - 1);
    path[sizeof(path) - 1] = '\0';
  }
  uint64_t size = 0;
  (void)file_size_of(path, &size);
  if (length == size)
    return 0;
  if (length == 0)
    return vfs_write_file(path, "", 0);
  return rewrite_file(path, 0, 0, 0, length) < 0 ? FS_ERROR_NO_SPACE : 0;
}

struct ns_common *vfs_handle_ns(int32_t descriptor) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_handle *h = get_handle(descriptor);
  if (!h || h->type != VFS_HANDLE_BACKEND || !h->mount ||
      !h->mount->ops->ns_get)
    return NULL;
  return h->mount->ops->ns_get(h->mount->context, h->backend_descriptor);
}

int32_t vfs_handle_stat(int32_t descriptor, struct file_stat_info *out) {
  char path[VFS_PATH_MAX];
  {
    MUTEX_SCOPE(&vfs_mutex);
    struct vfs_handle *h = get_handle(descriptor);
    if (!h || !h->path[0])
      return FS_ERROR_INVALID;
    if ((h->type == VFS_HANDLE_WRITABLE || h->type == VFS_HANDLE_BACKEND) &&
        h->backend_descriptor >= 0 && h->mount && h->mount->ops->fsize) {
      uint64_t size = 0;
      if (h->mount->ops->fsize(h->mount->context, h->backend_descriptor,
                               &size) >= 0) {
        memset(out, 0, sizeof(*out));
        out->size = size;
        out->is_directory = 0;
        out->reserved = FS_NODE_FILE;
        return 0;
      }
    }
    strncpy(path, h->path, sizeof(path) - 1);
    path[sizeof(path) - 1] = '\0';
  }
  return vfs_stat(path, out);
}

int32_t vfs_handle_path(int32_t descriptor, char *out, uint32_t capacity) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_handle *h = get_handle(descriptor);
  if (!h || !h->path[0] || !out || !capacity)
    return FS_ERROR_INVALID;
  size_t length = strlen(h->path);
  if (length + 1 > capacity)
    return FS_ERROR_INVALID;
  memcpy(out, h->path, length + 1);
  return (int32_t)length;
}

int32_t vfs_ref(int32_t descriptor) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_handle *h = get_handle(descriptor);
  if (!h || h->refs == UINT32_MAX)
    return FS_ERROR_INVALID;
  h->refs++;
  return 0;
}

int32_t vfs_close(int32_t descriptor) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_handle *h = get_handle(descriptor);
  if (!h)
    return FS_ERROR_INVALID;
  if (h->refs > 1) {
    h->refs--;
    return 0;
  }
  int32_t r = 0;
  bool writable = h->type == VFS_HANDLE_WRITABLE;
  if ((h->type == VFS_HANDLE_BACKEND ||
       (writable && h->backend_descriptor >= 0)) &&
      h->mount && h->mount->ops->close)
    r = h->mount->ops->close(h->mount->context, h->backend_descriptor);
  vfs_mount_unref(h->mount);
  memset(h, 0, sizeof(*h));
  (void)writable;
  return r;
}

int64_t vfs_seek(int32_t descriptor, int64_t offset, uint32_t whence) {
  MUTEX_SCOPE(&vfs_mutex);
  if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END)
    return FS_ERROR_INVALID;
  struct vfs_handle *h = get_handle(descriptor);
  if (!h)
    return FS_ERROR_INVALID;
  if (h->type == VFS_HANDLE_WRITABLE) {
    int64_t base = 0;
    if (whence == SEEK_CUR) {
      base = (int64_t)h->position;
    } else if (whence == SEEK_END && h->backend_descriptor >= 0) {
      uint64_t end = 0;
      if (h->mount->ops->fsize(h->mount->context, h->backend_descriptor,
                               &end) >= 0)
        base = (int64_t)end;
    } else if (whence == SEEK_END) {
      char path[VFS_PATH_MAX];
      strncpy(path, h->path, sizeof(path) - 1);
      path[sizeof(path) - 1] = '\0';
      struct file_stat_info info;
      if (vfs_stat(path, &info) >= 0)
        base = (int64_t)info.size;
      h = get_handle(descriptor);
      if (!h)
        return FS_ERROR_INVALID;
    }
    int64_t target = base + offset;
    if (target < 0)
      return FS_ERROR_INVALID;
    h->position = (uint32_t)(target > 0xFFFFFFFFLL ? 0xFFFFFFFFLL : target);
    return (int64_t)h->position;
  }
  if (h->type == VFS_HANDLE_BACKEND) {
    if (!h->mount->ops->seek)
      return FS_ERROR_UNSUPPORTED;
    return h->mount->ops->seek(h->mount->context, h->backend_descriptor,
                               offset, whence);
  }
  if (h->type == VFS_HANDLE_KLOG) {
    uint64_t total = klog_total_bytes();
    int64_t base = 0;
    if (whence == SEEK_CUR)
      base = (int64_t)h->klog_cursor;
    else if (whence == SEEK_END)
      base = (int64_t)total;
    int64_t target = base + offset;
    if (target < 0)
      target = 0;
    if ((uint64_t)target > total)
      target = (int64_t)total;
    h->klog_cursor = (uint64_t)target;
    return target;
  }
  int64_t base = 0;
  if (whence == SEEK_CUR)
    base = (int64_t)h->position;
  else if (whence == SEEK_END)
    base = (int64_t)h->size;
  int64_t target = base + offset;
  if (target < 0)
    return FS_ERROR_INVALID;
  h->position = (uint32_t)(target > 0xFFFFFFFFLL ? 0xFFFFFFFFLL : target);
  return (int64_t)h->position;
}


#define VFS_OVERLAY_MAX 512
static struct fs_directory_entry_long overlay_entries[VFS_OVERLAY_MAX];

static bool overlay_dir(const char *path) {
  return !live_mode && initramfs_is_mounted() && initramfs_directory_exists(path);
}

static int32_t overlay_list(const char *path) {
  if (live_mode || !initramfs_is_mounted())
    return 0;
  char directory[VFS_PATH_MAX];
  uint32_t length = (uint32_t)strlen(path);
  if (length + 2 > sizeof(directory))
    return 0;
  memcpy(directory, path, length);
  if (!length || directory[length - 1] != '/')
    directory[length++] = '/';
  directory[length] = 0;
  int32_t n = initramfs_list_long(directory, overlay_entries, VFS_OVERLAY_MAX);
  return n > 0 ? n : 0;
}

int32_t vfs_access_dir(const char *path) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  return check_access(resolved.path, true, VFS_PERM_X);
}

int32_t vfs_stat(const char *path, struct file_stat_info *out) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!out)
    return FS_ERROR_INVALID;
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  status = check_traverse(resolved.path);
  if (status < 0)
    return status;
  out->reserved = 0;
  if (is_klog_path(resolved.path)) {
    out->size = klog_total_bytes();
    out->is_directory = 0;
    return 0;
  }
  const void *data = 0;
  uint32_t size = 0;
  if (overlay_take(&resolved, &data, &size)) {
    out->size = size;
    out->is_directory = 0;
    return 0;
  }
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  int32_t result = FS_ERROR_NOT_FOUND;
  if (ops->stat && mount_ready(resolved.mount))
    result = ops->stat(resolved.mount->context, resolved.relative, out);
  if (result < 0 && (is_virtual_dir(resolved.path) || overlay_dir(resolved.path))) {
    out->size = 0;
    out->is_directory = 1;
    out->reserved = FS_NODE_FILE;
    return 0;
  }
  return result;
}

int32_t vfs_delete(const char *path) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve_nofollow(path, &resolved);
  if (status < 0)
    return status;
  if (vfs_mount_at(resolved.path))
    return FS_ERROR_BUSY;
  status = check_mutation(resolved.mount, resolved.mount->ops->unlink);
  if (status < 0)
    return status;
  status = check_parent_write(resolved.path);
  if (status < 0)
    return status;
  status = resolved.mount->ops->unlink(resolved.mount->context,
                                       resolved.relative);
  if (status >= 0)
    vfs_perm_forget(resolved.path);
  return status;
}

int32_t vfs_rename(const char *path, const char *new_name) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve_nofollow(path, &resolved);
  if (status < 0)
    return status;
  if (vfs_mount_at(resolved.path))
    return FS_ERROR_BUSY;
  status = check_mutation(resolved.mount, resolved.mount->ops->rename);
  if (status < 0)
    return status;
  status = check_parent_write(resolved.path);
  if (status < 0)
    return status;
  status = resolved.mount->ops->rename(resolved.mount->context,
                                       resolved.relative, new_name);
  if (status >= 0) {
    char parent[VFS_PATH_MAX];
    char renamed[VFS_PATH_MAX];
    parent_of(resolved.path, parent, sizeof(parent));
    uint32_t length = (uint32_t)strlen(parent);
    if (length + strlen(new_name) + 2 <= sizeof(renamed)) {
      memcpy(renamed, parent, length);
      if (length > 1)
        renamed[length++] = '/';
      strcpy(renamed + length, new_name);
      vfs_perm_rename(resolved.path, renamed);
    }
  }
  return status;
}

static const char *base_name(const char *path) {
  const char *base = path;
  for (const char *c = path; *c; c++)
    if (*c == '/' && c[1])
      base = c + 1;
  return base;
}

static void join_path(char *out, uint32_t capacity, const char *dir,
                      const char *name) {
  uint32_t length = (uint32_t)strlen(dir);
  if (length >= capacity)
    length = capacity - 1;
  memcpy(out, dir, length);
  if (length > 1 && length + 1 < capacity)
    out[length++] = '/';
  else if (length == 1 && dir[0] != '/' && length + 1 < capacity)
    out[length++] = '/';
  uint32_t rest = (uint32_t)strlen(name);
  if (length + rest >= capacity)
    rest = capacity - 1 - length;
  memcpy(out + length, name, rest);
  out[length + rest] = '\0';
}

int32_t vfs_rename_path(const char *from, const char *to) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved src;
  struct vfs_resolved dst;
  int32_t status = resolve_nofollow(from, &src);
  if (status < 0)
    return status;
  status = resolve_nofollow(to, &dst);
  if (status < 0)
    return status;
  if (src.mount != dst.mount)
    return FS_ERROR_UNSUPPORTED;
  if (strcmp(src.path, dst.path) == 0)
    return 0;
  if (vfs_mount_at(src.path) || vfs_mount_at(dst.path))
    return FS_ERROR_BUSY;
  const struct vfs_fs_ops *ops = src.mount->ops;
  void *ctx = src.mount->context;
  status = check_mutation(src.mount, ops->rename);
  if (status < 0)
    return status;
  if (!ops->stat || !mount_ready(src.mount))
    return FS_ERROR_UNSUPPORTED;
  uint32_t src_length = (uint32_t)strlen(src.path);
  if (strncmp(dst.path, src.path, src_length) == 0 && dst.path[src_length] == '/')
    return FS_ERROR_INVALID;
  status = check_parent_write(src.path);
  if (status < 0)
    return status;
  status = check_parent_write(dst.path);
  if (status < 0)
    return status;
  struct file_stat_info source_info;
  struct file_stat_info target_info;
  if (ops->stat(ctx, src.relative, &source_info) < 0)
    return FS_ERROR_NOT_FOUND;
  char src_parent_rel[VFS_PATH_MAX];
  char dst_parent_rel[VFS_PATH_MAX];
  parent_of(src.relative, src_parent_rel, sizeof(src_parent_rel));
  parent_of(dst.relative, dst_parent_rel, sizeof(dst_parent_rel));
  struct file_stat_info parent_info;
  if (ops->stat(ctx, dst_parent_rel, &parent_info) < 0)
    return FS_ERROR_NOT_FOUND;
  if (!parent_info.is_directory)
    return FS_ERROR_NOT_DIR;
  bool same_parent = strcmp(src_parent_rel, dst_parent_rel) == 0;
  const char *src_base = base_name(src.relative);
  const char *dst_base = base_name(dst.relative);
  bool same_base = strcmp(src_base, dst_base) == 0;
  if (!same_parent) {
    status = check_mutation(src.mount, ops->move);
    if (status < 0)
      return status;
  }
  if (ops->stat(ctx, dst.relative, &target_info) >= 0) {
    if (target_info.is_directory && !source_info.is_directory)
      return FS_ERROR_NOT_FILE;
    if (!target_info.is_directory && source_info.is_directory)
      return FS_ERROR_NOT_DIR;
    status = check_mutation(src.mount, ops->unlink);
    if (status < 0)
      return status;
    status = ops->unlink(ctx, dst.relative);
    if (status < 0)
      return status;
    vfs_perm_forget(dst.path);
  }
  if (same_parent) {
    status = ops->rename(ctx, src.relative, dst_base);
  } else if (same_base) {
    status = ops->move(ctx, src.relative, dst_parent_rel);
  } else {
    static uint32_t rename_serial;
    char temp_name[40];
    char temp_rel[VFS_PATH_MAX];
    char moved_rel[VFS_PATH_MAX];
    uint32_t serial = ++rename_serial;
    char digits[12];
    uint32_t n = 0;
    do {
      digits[n++] = (char)('0' + serial % 10);
      serial /= 10;
    } while (serial && n < sizeof(digits));
    strcpy(temp_name, ".vfs-rename-");
    uint32_t t = (uint32_t)strlen(temp_name);
    while (n)
      temp_name[t++] = digits[--n];
    temp_name[t] = '\0';
    status = ops->rename(ctx, src.relative, temp_name);
    if (status < 0)
      return status;
    join_path(temp_rel, sizeof(temp_rel), src_parent_rel, temp_name);
    status = ops->move(ctx, temp_rel, dst_parent_rel);
    if (status < 0) {
      (void)ops->rename(ctx, temp_rel, src_base);
      return status;
    }
    join_path(moved_rel, sizeof(moved_rel), dst_parent_rel, temp_name);
    status = ops->rename(ctx, moved_rel, dst_base);
    if (status < 0)
      return status;
  }
  if (status >= 0)
    vfs_perm_rename(src.path, dst.path);
  return status;
}

int32_t vfs_move(const char *path, const char *dest) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved source;
  struct vfs_resolved target;
  int32_t status = resolve_nofollow(path, &source);
  if (status < 0)
    return status;
  status = resolve(dest, &target);
  if (status < 0)
    return status;
  if (vfs_mount_at(source.path))
    return FS_ERROR_BUSY;
  if (source.mount != target.mount)
    return FS_ERROR_UNSUPPORTED;
  status = check_mutation(source.mount, source.mount->ops->move);
  if (status < 0)
    return status;
  status = check_parent_write(source.path);
  if (status < 0)
    return status;
  status = check_access(target.path, true, VFS_PERM_W);
  if (status < 0)
    return status;
  status = source.mount->ops->move(source.mount->context, source.relative,
                                   target.relative);
  if (status >= 0) {
    const char *base = source.path;
    for (const char *c = source.path; *c; c++)
      if (*c == '/')
        base = c + 1;
    char moved[VFS_PATH_MAX];
    uint32_t length = (uint32_t)strlen(target.path);
    if (length + strlen(base) + 2 <= sizeof(moved)) {
      memcpy(moved, target.path, length);
      if (length > 1)
        moved[length++] = '/';
      strcpy(moved + length, base);
      vfs_perm_rename(source.path, moved);
    }
  }
  return status;
}

static bool short_has(const struct fs_directory_entry *entries, uint32_t count,
                      const char *name) {
  char clipped[FS_DIRECTORY_NAME_CAPACITY];
  copy_name(clipped, name);
  for (uint32_t i = 0; i < count; i++)
    if (strcmp(entries[i].name, clipped) == 0)
      return true;
  return false;
}

static bool long_has(const struct fs_directory_entry_long *entries,
                     uint32_t count, const char *name) {
  for (uint32_t i = 0; i < count; i++)
    if (strcmp(entries[i].name, name) == 0)
      return true;
  return false;
}

int32_t vfs_list(const char *path, struct fs_directory_entry *entries,
                 uint32_t capacity) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!entries || capacity == 0)
    return FS_ERROR_INVALID;
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  status = check_access(resolved.path, true, VFS_PERM_R);
  if (status < 0)
    return status;
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  int32_t backend = FS_ERROR_UNSUPPORTED;
  if (ops->list && mount_ready(resolved.mount))
    backend = ops->list(resolved.mount->context, resolved.relative, entries,
                        capacity);
  const char *virtual_names[VIRTUAL_DIR_COUNT];
  uint32_t mount_children = vfs_mount_child_count(resolved.path);
  uint32_t child_count = mount_children + virtual_children(
      resolved.path, virtual_names, VIRTUAL_DIR_COUNT);
  bool is_root = path_equals(resolved.path, "/");
  bool extra = overlay_dir(resolved.path);
  if (backend < 0 && !is_root && !child_count && !extra && !is_virtual_dir(resolved.path))
    return backend;
  uint32_t count = backend > 0 ? (uint32_t)backend : 0;
  int32_t overlay_count = extra || is_root ? overlay_list(resolved.path) : 0;
  for (int32_t i = 0; i < overlay_count && count < capacity; i++) {
    if ((is_root && !(overlay_entries[i].attributes & FS_ATTRIBUTE_DIRECTORY)) || short_has(entries, count, overlay_entries[i].name))
      continue;
    copy_name(entries[count].name, overlay_entries[i].name);
    entries[count].size = overlay_entries[i].size;
    entries[count].attributes = overlay_entries[i].attributes;
    count++;
  }
  for (uint32_t i = 0; i < child_count && count < capacity; i++) {
    if (short_has(entries, count, child_name(resolved.path, mount_children, virtual_names, i)))
      continue;
    copy_name(entries[count].name, child_name(resolved.path, mount_children, virtual_names, i));
    entries[count].size = 0;
    entries[count].attributes = FS_ATTRIBUTE_DIRECTORY;
    count++;
  }
  if (is_root) {
    static const char *const log_names[] = {"dmesg.txt", "kernel.log"};
    for (uint32_t i = 0; i < 2 && count < capacity; i++) {
      if (short_has(entries, count, log_names[i]))
        continue;
      copy_name(entries[count].name, log_names[i]);
      entries[count].size = klog_visible_size();
      entries[count].attributes = 0;
      count++;
    }
  }
  return (int32_t)count;
}

int32_t vfs_list_long(const char *path, struct fs_directory_entry_long *entries,
                      uint32_t capacity) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!entries || capacity == 0)
    return FS_ERROR_INVALID;
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  status = check_access(resolved.path, true, VFS_PERM_R);
  if (status < 0)
    return status;
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  int32_t backend = FS_ERROR_UNSUPPORTED;
  if (ops->list_long && mount_ready(resolved.mount))
    backend = ops->list_long(resolved.mount->context, resolved.relative,
                             entries, capacity);
  const char *virtual_names[VIRTUAL_DIR_COUNT];
  uint32_t mount_children = vfs_mount_child_count(resolved.path);
  uint32_t child_count = mount_children + virtual_children(
      resolved.path, virtual_names, VIRTUAL_DIR_COUNT);
  bool is_root = path_equals(resolved.path, "/");
  bool extra = overlay_dir(resolved.path);
  if (backend < 0 && !is_root && !child_count && !extra && !is_virtual_dir(resolved.path))
    return backend;
  uint32_t count = backend > 0 ? (uint32_t)backend : 0;
  int32_t overlay_count = extra || is_root ? overlay_list(resolved.path) : 0;
  for (int32_t i = 0; i < overlay_count && count < capacity; i++) {
    if ((is_root && !(overlay_entries[i].attributes & FS_ATTRIBUTE_DIRECTORY)) || long_has(entries, count, overlay_entries[i].name))
      continue;
    entries[count] = overlay_entries[i];
    count++;
  }
  for (uint32_t i = 0; i < child_count && count < capacity; i++) {
    if (long_has(entries, count, child_name(resolved.path, mount_children, virtual_names, i)))
      continue;
    copy_name_long(entries[count].name, child_name(resolved.path, mount_children, virtual_names, i));
    entries[count].size = 0;
    entries[count].attributes = FS_ATTRIBUTE_DIRECTORY;
    count++;
  }
  if (is_root) {
    static const char *const log_names[] = {"dmesg.txt", "kernel.log"};
    for (uint32_t i = 0; i < 2 && count < capacity; i++) {
      if (long_has(entries, count, log_names[i]))
        continue;
      copy_name_long(entries[count].name, log_names[i]);
      entries[count].size = klog_visible_size();
      entries[count].attributes = 0;
      count++;
    }
  }
  return (int32_t)count;
}

int32_t vfs_create_file(const char *path) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  if (is_klog_path(resolved.path))
    return 0;
  if (vfs_mount_at(resolved.path))
    return FS_ERROR_EXISTS;
  status = check_mutation(resolved.mount, resolved.mount->ops->create_file);
  if (status < 0)
    return status;
  status = check_parent_write(resolved.path);
  if (status < 0)
    return status;
  status = resolved.mount->ops->create_file(resolved.mount->context,
                                            resolved.relative);
  if (status >= 0)
    own_created(resolved.path, false);
  return status;
}

static uint32_t raw_log_base_lba;
static uint32_t raw_log_next_sector;
static bool raw_log_inited;
static int32_t raw_log_write(const void *buffer, uint32_t count);
static int32_t raw_log_truncate(void);

int32_t vfs_write_file(const char *path, const void *buffer, uint32_t count) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  if (is_klog_path(resolved.path)) {
    if (count == 0)
      raw_log_truncate();
    int32_t r = root_instance && root_instance->driver->ops->write_file
                    ? root_instance->driver->ops->write_file(
                          root_instance->context, resolved.path, buffer, count)
                    : FS_ERROR_NOT_FOUND;
    if (r >= 0) {
      (void)raw_log_write(buffer, count);
      return r;
    }
    (void)raw_log_write(buffer, count);
    return (int32_t)count;
  }
  status = check_mutation(resolved.mount, resolved.mount->ops->write_file);
  if (status < 0)
    return status;
  bool created;
  status = check_write_target(&resolved, &created);
  if (status < 0)
    return status;
  status = resolved.mount->ops->write_file(resolved.mount->context,
                                           resolved.relative, buffer, count);
  if (status >= 0 && created)
    own_created(resolved.path, false);
  return status;
}

int32_t vfs_append_file(const char *path, const void *buffer, uint32_t count) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  if (is_klog_path(resolved.path)) {
    int32_t r = root_instance && root_instance->driver->ops->append_file
                    ? root_instance->driver->ops->append_file(
                          root_instance->context, resolved.path, buffer, count)
                    : FS_ERROR_NOT_FOUND;
    if (r >= 0) {
      (void)raw_log_write(buffer, count);
      return (int32_t)count;
    }
    (void)raw_log_write(buffer, count);
    return (int32_t)count;
  }
  status = check_mutation(resolved.mount, resolved.mount->ops->append_file);
  if (status < 0)
    return status;
  bool created;
  status = check_write_target(&resolved, &created);
  if (status < 0)
    return status;
  int32_t appended = resolved.mount->ops->append_file(
      resolved.mount->context, resolved.relative, buffer, count);
  if (appended >= 0 && created)
    own_created(resolved.path, false);
  return appended >= 0 ? (int32_t)count : appended;
}

int32_t vfs_create_directory(const char *path) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  int32_t status = resolve(path, &resolved);
  if (status < 0)
    return status;
  if (vfs_mount_at(resolved.path))
    return FS_ERROR_EXISTS;
  status = check_mutation(resolved.mount, resolved.mount->ops->create_directory);
  if (status < 0)
    return status;
  status = check_parent_write(resolved.path);
  if (status < 0)
    return status;
  status = resolved.mount->ops->create_directory(resolved.mount->context,
                                                 resolved.relative);
  if (status >= 0)
    own_created(resolved.path, true);
  return status;
}

static int32_t resolve_existing(const char *path, struct vfs_resolved *resolved,
                                bool *directory) {
  int32_t status = resolve(path, resolved);
  if (status < 0)
    return status;
  struct file_stat_info info;
  const struct vfs_fs_ops *ops = resolved->mount->ops;
  if (!ops->stat || !mount_ready(resolved->mount) ||
      ops->stat(resolved->mount->context, resolved->relative, &info) < 0) {
    const void *data = 0;
    uint32_t size = 0;
    if (!live_mode && initramfs_is_mounted() &&
        initramfs_find(resolved->path, &data, &size)) {
      *directory = false;
      return 0;
    }
    if (!is_virtual_dir(resolved->path))
      return FS_ERROR_NOT_FOUND;
    *directory = true;
    return 0;
  }
  *directory = info.is_directory != 0;
  return 0;
}

static int32_t stat_ex_mode(const char *path, struct file_stat_ex *out,
                            bool follow) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!out)
    return FS_ERROR_INVALID;
  struct vfs_resolved resolved;
  int32_t status = resolve_mode(path, &resolved, follow);
  if (status < 0)
    return status;
  status = check_traverse(resolved.path);
  if (status < 0)
    return status;
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  memset(out, 0, sizeof(*out));
  bool filled = false;
  if (ops->stat_ex && mount_ready(resolved.mount) &&
      !is_klog_path(resolved.path)) {
    status = ops->stat_ex(resolved.mount->context, resolved.relative, out);
    const void *probe = 0;
    uint32_t probe_size = 0;
    if (status < 0 && !is_virtual_dir(resolved.path) &&
        !overlay_find(resolved.path, &probe, &probe_size) && !overlay_dir(resolved.path))
      return status;
    if (status < 0)
      memset(out, 0, sizeof(*out));
    filled = status >= 0;
  }
  if (!filled) {
    struct file_stat_info info;
    if (is_klog_path(resolved.path)) {
      out->size = klog_total_bytes();
    } else {
      const void *data = 0;
      uint32_t size = 0;
      if (overlay_find(resolved.path, &data, &size)) {
        out->size = size;
      } else if (ops->stat && mount_ready(resolved.mount) &&
                 ops->stat(resolved.mount->context, resolved.relative,
                           &info) >= 0) {
        out->size = info.size;
        out->is_directory = info.is_directory;
      } else if (is_virtual_dir(resolved.path) || overlay_dir(resolved.path)) {
        out->is_directory = 1;
      } else {
        return FS_ERROR_NOT_FOUND;
      }
    }
  }
  struct vfs_perm_meta meta;
  effective_meta(resolved.path, out->is_directory != 0, &meta);
  out->mode = (out->flags & FILE_STAT_FLAG_SYMLINK) ? 0777 : meta.mode;
  out->uid = meta.uid;
  out->gid = meta.gid;
  return 0;
}

int32_t vfs_stat_ex(const char *path, struct file_stat_ex *out) {
  return stat_ex_mode(path, out, true);
}

int32_t vfs_lstat_ex(const char *path, struct file_stat_ex *out) {
  return stat_ex_mode(path, out, false);
}

int32_t vfs_readlink(const char *path, char *out, uint32_t capacity) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!out || capacity < 2)
    return FS_ERROR_INVALID;
  struct vfs_resolved resolved;
  int32_t status = resolve_nofollow(path, &resolved);
  if (status < 0)
    return status;
  status = check_traverse(resolved.path);
  if (status < 0)
    return status;
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  if (!ops->readlink || !mount_ready(resolved.mount))
    return FS_ERROR_INVALID;
  return ops->readlink(resolved.mount->context, resolved.relative, out,
                       capacity);
}

int32_t vfs_symlink(const char *target, const char *path) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!target || !target[0] || strlen(target) >= VFS_PATH_MAX)
    return FS_ERROR_INVALID;
  struct vfs_resolved resolved;
  int32_t status = resolve_nofollow(path, &resolved);
  if (status < 0)
    return status;
  if (vfs_mount_at(resolved.path))
    return FS_ERROR_EXISTS;
  status = check_mutation(resolved.mount, resolved.mount->ops->symlink);
  if (status < 0)
    return status;
  status = check_parent_write(resolved.path);
  if (status < 0)
    return status;
  status = resolved.mount->ops->symlink(resolved.mount->context,
                                        resolved.relative, target);
  if (status < 0)
    return status;
  uint32_t uid = process_current_uid();
  if (uid != 0) {
    struct vfs_perm_meta meta;
    vfs_perm_default(&meta, false);
    meta.mode = 0777;
    meta.uid = uid;
    meta.gid = process_current_gid();
    (void)store_meta(resolved.path, &meta);
  }
  return 0;
}

int32_t vfs_chmod(const char *path, uint16_t mode) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  bool directory;
  int32_t status = resolve_existing(path, &resolved, &directory);
  if (status < 0)
    return status;
  if (resolved.mount->flags & VFS_MOUNT_READ_ONLY)
    return FS_ERROR_READ_ONLY;
  struct vfs_perm_meta meta;
  effective_meta(resolved.path, directory, &meta);
  uint32_t uid = process_current_uid();
  if (uid != 0 && uid != meta.uid)
    return FS_ERROR_DENIED;
  meta.mode = mode & VFS_MODE_MASK;
  return store_meta(resolved.path, &meta);
}

int32_t vfs_utimes(const char *path, uint32_t atime, uint32_t mtime) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  bool directory;
  int32_t status = resolve_existing(path, &resolved, &directory);
  if (status < 0)
    return status;
  if (resolved.mount->flags & VFS_MOUNT_READ_ONLY)
    return FS_ERROR_READ_ONLY;
  const struct vfs_fs_ops *ops = resolved.mount->ops;
  if (!ops->set_times || !mount_ready(resolved.mount))
    return FS_ERROR_UNSUPPORTED;
  bool now = atime == 0xFFFFFFFFu && mtime == 0xFFFFFFFFu;
  struct vfs_perm_meta meta;
  effective_meta(resolved.path, directory, &meta);
  uint32_t uid = process_current_uid();
  if (uid != 0 && uid != meta.uid) {
    if (!now)
      return FS_ERROR_DENIED;
    status = check_access(resolved.path, directory, VFS_PERM_W);
    if (status < 0)
      return status;
  }
  if (now)
    atime = mtime = wallclock_unix_seconds();
  return ops->set_times(resolved.mount->context, resolved.relative, atime,
                        mtime);
}

int32_t vfs_chown(const char *path, uint32_t uid, uint32_t gid) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  bool directory;
  int32_t status = resolve_existing(path, &resolved, &directory);
  if (status < 0)
    return status;
  if (resolved.mount->flags & VFS_MOUNT_READ_ONLY)
    return FS_ERROR_READ_ONLY;
  if (process_current_uid() != 0)
    return FS_ERROR_DENIED;
  struct vfs_perm_meta meta;
  effective_meta(resolved.path, directory, &meta);
  if (uid != USER_ID_NONE)
    meta.uid = uid;
  if (gid != USER_ID_NONE)
    meta.gid = gid;
  if (!directory)
    meta.mode &= (uint16_t)~06000u;
  return store_meta(resolved.path, &meta);
}

int32_t vfs_get_perm(const char *path, struct file_perm_info *out) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!out)
    return FS_ERROR_INVALID;
  struct vfs_resolved resolved;
  bool directory;
  int32_t status = resolve_existing(path, &resolved, &directory);
  if (status < 0)
    return status;
  struct vfs_perm_meta meta;
  effective_meta(resolved.path, directory, &meta);
  out->mode = meta.mode;
  out->uid = meta.uid;
  out->gid = meta.gid;
  out->reserved = directory ? 1 : 0;
  return 0;
}

int32_t vfs_user_lookup(const char *name, uint32_t uid,
                        struct user_info *out) {
  if (!out)
    return FS_ERROR_INVALID;
  int32_t handle = vfs_open("/etc/passwd");
  if (handle < 0)
    return handle;
  static char passwd_text[4096];
  int32_t total = 0;
  for (;;) {
    int32_t got = vfs_read(handle, passwd_text + total,
                           (uint32_t)(sizeof(passwd_text) - 1 - total));
    if (got <= 0)
      break;
    total += got;
    if ((uint32_t)total >= sizeof(passwd_text) - 1)
      break;
  }
  vfs_close(handle);
  passwd_text[total] = '\0';
  struct user_entry entry;
  bool found = name ? user_lookup_name(passwd_text, name, &entry)
                    : user_lookup_uid(passwd_text, uid, &entry);
  if (!found)
    return FS_ERROR_NOT_FOUND;
  memset(out, 0, sizeof(*out));
  strncpy(out->name, entry.name, sizeof(out->name) - 1);
  strncpy(out->home, entry.home, sizeof(out->home) - 1);
  strncpy(out->shell, entry.shell, sizeof(out->shell) - 1);
  out->uid = entry.uid;
  out->gid = entry.gid;
  return 0;
}

struct mounts_dump {
  vfs_mounts_fn emit;
  void *arg;
};

static void dump_mount(const struct vfs_mount *mount, void *arg) {
  struct mounts_dump *dump = arg;
  const char *type = mount->ops->name;
  if (strcmp(type, "fat32") == 0)
    type = "vfat";
  dump->emit(mount->super->source, mount->path, type,
             (mount->flags & VFS_MOUNT_READ_ONLY) != 0, dump->arg);
}

int32_t vfs_mounts_visit(uint32_t pid, vfs_mounts_fn emit, void *arg) {
  MUTEX_SCOPE(&vfs_mutex);
  ensure_mounts();
  struct mnt_namespace *ns = 0;
  struct ns_common *held = 0;
  if (pid && pid != (uint32_t)process_current_pid()) {
    held = process_ns_get(pid, NS_TYPE_MNT);
    ns = (struct mnt_namespace *)held;
  } else {
    ns = mnt_ns_current();
  }
  if (!ns)
    return FS_ERROR_NOT_FOUND;
  struct mounts_dump dump = {emit, arg};
  vfs_mount_foreach(ns, dump_mount, &dump);
  ns_put(held);
  return 0;
}

void vfs_mounts_sync(void) {
  MUTEX_SCOPE(&vfs_mutex);
  ensure_mounts();
}

static int32_t mount_errno(int32_t status) {
  switch (status) {
  case FS_ERROR_NOT_FOUND:
    return -KERR_NOENT;
  case FS_ERROR_INVALID:
    return -KERR_INVAL;
  case FS_ERROR_NO_SPACE:
    return -KERR_NOMEM;
  case FS_ERROR_EXISTS:
    return -KERR_EXIST;
  case FS_ERROR_NOT_DIR:
    return -KERR_NOTDIR;
  case FS_ERROR_BUSY:
    return -KERR_BUSY;
  case FS_ERROR_DENIED:
    return -KERR_ACCES;
  case FS_ERROR_LOOP:
    return -KERR_LOOP;
  default:
    return -KERR_IO;
  }
}

#define MS_RDONLY 1U
#define MS_REMOUNT 32U
#define MS_BIND 4096U
#define MS_MOVE 8192U
#define MS_REC 16384U
#define MS_UNBINDABLE (1U << 17)
#define MS_PRIVATE (1U << 18)
#define MS_SLAVE (1U << 19)
#define MS_SHARED (1U << 20)
#define MS_PROPAGATION (MS_UNBINDABLE | MS_PRIVATE | MS_SLAVE | MS_SHARED)
#define MNT_DETACH 2U
#define MNT_EXPIRE 4U
#define MNT_FORCE 1U
#define UMOUNT_NOFOLLOW 8U

static int32_t existing_directory(const char *path, char *canonical,
                                  uint32_t capacity, struct vfs_resolved *out) {
  int32_t status = resolve(path, out);
  if (status < 0)
    return mount_errno(status);
  struct file_stat_info info;
  status = vfs_stat(out->path, &info);
  if (status < 0)
    return mount_errno(status);
  if (!info.is_directory)
    return -KERR_NOTDIR;
  if (strlen(out->path) + 1 > capacity)
    return -KERR_NAMETOOLONG;
  strcpy(canonical, out->path);
  return 0;
}

static const char *device_basename(const char *source) {
  if (strncmp(source, "/dev/", 5) == 0)
    return source + 5;
  return source;
}

static int32_t make_super(const char *source, const char *fstype,
                          uint32_t *flags, struct vfs_super **out) {
  const struct vfs_fs_ops *ops = 0;
  void *context = 0;
  void (*destroy)(void *) = 0;
  if (strcmp(fstype, "tmpfs") == 0) {
    context = vfs_tmpfs_create();
    if (!context)
      return -KERR_NOMEM;
    ops = &vfs_tmpfs_ops;
    destroy = vfs_tmpfs_destroy;
  } else if (strcmp(fstype, "proc") == 0 || strcmp(fstype, "procfs") == 0) {
    ops = &vfs_procfs_ops;
    *flags |= VFS_MOUNT_READ_ONLY;
  } else if (strcmp(fstype, "sysfs") == 0) {
    ops = &vfs_sysfs_ops;
    *flags |= VFS_MOUNT_READ_ONLY;
  } else if (strcmp(fstype, "kernelfs") == 0) {
    ops = &vfs_kernelfs_ops;
    *flags |= VFS_MOUNT_READ_ONLY;
  } else if (strcmp(fstype, "devtmpfs") == 0 || strcmp(fstype, "devfs") == 0) {
    ops = &vfs_devfs_ops;
  } else {
    struct fs_driver *driver = fs_driver_request(fstype);
    if (!driver)
      return -KERR_NODEV;
    if (driver->mount) {
      struct fs_instance *instance =
          fs_instance_get_device(driver, source, 0);
      if (!instance)
        return -KERR_NODEV;
      struct vfs_super *owned = super_of_instance(instance, source);
      fs_instance_put(instance);
      if (!owned)
        return -KERR_NOMEM;
      *out = owned;
      return 0;
    }
    return -KERR_NODEV;
  }
  struct vfs_super *super = vfs_super_create(ops, context, source, destroy);
  if (!super) {
    if (destroy)
      destroy(context);
    return -KERR_NOMEM;
  }
  *out = super;
  return 0;
}

int32_t vfs_mount_syscall(const char *source, const char *target,
                          const char *fstype, uint32_t flags,
                          const char *data) {
  (void)data;
  MUTEX_SCOPE(&vfs_mutex);
  ensure_mounts();
  struct mnt_namespace *ns = mnt_ns_current();
  struct vfs_resolved resolved;
  char path[VFS_PATH_MAX];
  int32_t status = existing_directory(target, path, sizeof(path), &resolved);
  if (status < 0)
    return status;
  uint32_t mount_flags = (flags & MS_RDONLY) ? VFS_MOUNT_READ_ONLY : 0;
  if (flags & MS_MOVE)
    return -KERR_INVAL;
  if (flags & MS_REMOUNT) {
    struct vfs_mount *mount = vfs_mount_at_in(ns, path);
    if (!mount)
      return -KERR_INVAL;
    mount->flags = mount_flags;
    return 0;
  }
  if (flags & MS_BIND) {
    if (!source)
      return -KERR_INVAL;
    struct vfs_resolved from;
    char from_path[VFS_PATH_MAX];
    status = existing_directory(source, from_path, sizeof(from_path), &from);
    if (status < 0)
      return status;
    const char *root = strcmp(from.relative, "/") == 0 ? "" : from.relative;
    status = vfs_mount_bind(ns, from.mount, from_path, root, path,
                            (flags & MS_REC) != 0);
    if (status < 0)
      return mount_errno(status);
    struct vfs_mount *bound = vfs_mount_at_in(ns, path);
    if (bound && (flags & MS_RDONLY))
      bound->flags |= VFS_MOUNT_READ_ONLY;
    return 0;
  }
  if (flags & MS_PROPAGATION)
    return vfs_mount_at_in(ns, path) ? 0 : -KERR_INVAL;
  if (!fstype)
    return -KERR_INVAL;
  if (strcmp(path, "/") == 0)
    return -KERR_BUSY;
  struct vfs_super *super = 0;
  status = make_super(source ? source : fstype, fstype, &mount_flags, &super);
  if (status < 0)
    return status;
  status = vfs_mount_add_super(ns, path, super, 0, mount_flags);
  vfs_super_put(super);
  return status < 0 ? mount_errno(status) : 0;
}

int32_t vfs_umount_syscall(const char *target, uint32_t flags) {
  if (flags & ~(MNT_FORCE | MNT_DETACH | MNT_EXPIRE | UMOUNT_NOFOLLOW))
    return -KERR_INVAL;
  if ((flags & MNT_EXPIRE) && (flags & (MNT_FORCE | MNT_DETACH)))
    return -KERR_INVAL;
  if (flags & MNT_EXPIRE)
    return -KERR_INVAL;
  MUTEX_SCOPE(&vfs_mutex);
  ensure_mounts();
  struct mnt_namespace *ns = mnt_ns_current();
  struct vfs_resolved resolved;
  char path[VFS_PATH_MAX];
  int32_t status = existing_directory(target, path, sizeof(path), &resolved);
  if (status < 0)
    return status;
  struct vfs_mount *mounted = vfs_mount_at_in(ns, path);
  if (!mounted)
    return -KERR_INVAL;
  if (!(flags & MNT_DETACH) && mounted->super->owner &&
      __atomic_load_n(&mounted->super->refcount, __ATOMIC_ACQUIRE) == 1 &&
      fs_instance_busy(mounted->super->owner))
    return -KERR_BUSY;
  status = vfs_mount_detach(ns, path, (flags & MNT_DETACH) != 0);
  return status < 0 ? mount_errno(status) : 0;
}

int32_t vfs_format_device(const char *device_name,
                          const char *serial_confirmation,
                          const char *erase_confirmation) {
  MUTEX_SCOPE(&vfs_mutex);
  return vfs_format_device_ex(device_name, serial_confirmation,
                              erase_confirmation, VFS_FS_EXT2);
}

int32_t vfs_format_device_force(const char *device_name,
                                const char *serial_confirmation) {
  MUTEX_SCOPE(&vfs_mutex);
  return vfs_format_device_ex(device_name, serial_confirmation, "ERASE",
                              VFS_FS_EXT2);
}

int32_t vfs_format_device_ex(const char *device_name,
                             const char *serial_confirmation,
                             const char *erase_confirmation, uint8_t fs_type) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!device_name || !device_name[0])
    return FS_ERROR_INVALID;
  if (fs_type != VFS_FS_EXT2)
    return FS_ERROR_UNSUPPORTED;
  struct fs_driver *format = fs_driver_request("ext2");
  if (!format || !format->format)
    return FS_ERROR_UNSUPPORTED;
  uint32_t length = (uint32_t)strlen(device_name);
  uint32_t digits = 0;
  while (digits < length && device_name[length - 1 - digits] >= '0' &&
         device_name[length - 1 - digits] <= '9')
    digits++;
  if (digits && digits < length && digits <= 3 && block_device_find(device_name) < 0) {
    char disk[32];
    uint32_t base = length - digits;
    if (base >= sizeof(disk))
      return FS_ERROR_INVALID;
    memcpy(disk, device_name, base);
    disk[base] = '\0';
    uint32_t number = 0;
    for (uint32_t i = base; i < length; i++)
      number = number * 10 + (uint32_t)(device_name[i] - '0');
    return fs_driver_format_partition(format, disk, number, serial_confirmation,
                                      erase_confirmation);
  }
  return fs_driver_format_device(format, device_name, serial_confirmation,
                                 erase_confirmation);
}

int32_t vfs_install_device(const char *device_name,
                           const char *serial_confirmation,
                           install_progress_callback callback) {
  MUTEX_SCOPE(&vfs_mutex);
  return installer_install_device(device_name, serial_confirmation, callback);
}

static bool raw_log_init(void) {
  if (raw_log_inited)
    return true;
  uint32_t n = block_device_count();
  if (n == 0)
    return false;
  struct storage_device_info info;
  bool found = false;
  for (uint32_t i = 0; i < n; i++)
    if (block_device_get_info(i, &info) && info.selected) {
      found = true;
      break;
    }
  if (!found)
    if (!block_device_get_info(0, &info))
      return false;
  if (info.sector_count < 4096)
    return false;
  raw_log_base_lba = 1024;
  if (raw_log_base_lba + 2048 > info.sector_count)
    raw_log_base_lba = info.sector_count - 2048;
  raw_log_next_sector = 1;
  raw_log_inited = true;
  uint8_t hdr[512];
  hdr[0] = 'K';
  hdr[1] = 'L';
  hdr[2] = 'O';
  hdr[3] = 'G';
  hdr[4] = 0;
  hdr[5] = 0;
  hdr[6] = 0;
  hdr[7] = 0;
  for (uint32_t i = 8; i < 512; i++)
    hdr[i] = 0;
  (void)block_device_write(raw_log_base_lba, hdr);
  return true;
}

static int32_t raw_log_truncate(void) {
  if (!raw_log_init())
    return FS_ERROR_INVALID;
  raw_log_next_sector = 1;
  uint8_t hdr[512];
  hdr[0] = 'K';
  hdr[1] = 'L';
  hdr[2] = 'O';
  hdr[3] = 'G';
  for (uint32_t i = 4; i < 512; i++)
    hdr[i] = 0;
  if (!block_device_write(raw_log_base_lba, hdr))
    return FS_ERROR_IO;
  return 0;
}

static int32_t raw_log_write(const void *buffer, uint32_t count) {
  if (!buffer && count)
    return FS_ERROR_INVALID;
  if (count == 0)
    return 0;
  if (!raw_log_init())
    return FS_ERROR_INVALID;
  const uint8_t *src = (const uint8_t *)buffer;
  uint32_t written = 0;
  uint8_t sector[512];
  while (count > 0) {
    if (raw_log_next_sector >= 2048)
      break;
    uint32_t to_copy = count > 512 ? 512 : count;
    memset(sector, 0, 512);
    memcpy(sector, src, to_copy);
    if (!block_device_write(raw_log_base_lba + raw_log_next_sector, sector))
      break;
    raw_log_next_sector++;
    src += to_copy;
    count -= to_copy;
    written += to_copy;
    if (count == 0) {
      uint8_t hdr[512];
      if (block_device_read(raw_log_base_lba, hdr)) {
        hdr[4] = (uint8_t)(raw_log_next_sector & 0xFF);
        hdr[5] = (uint8_t)((raw_log_next_sector >> 8) & 0xFF);
        hdr[6] = (uint8_t)((raw_log_next_sector >> 16) & 0xFF);
        hdr[7] = (uint8_t)((raw_log_next_sector >> 24) & 0xFF);
        (void)block_device_write(raw_log_base_lba, hdr);
      }
    }
  }
  return written ? (int32_t)written : FS_ERROR_IO;
}

int32_t vfs_save_klog_to_device(const char *device, const char *path) {
  MUTEX_SCOPE(&vfs_mutex);
  if (!device || !device[0] || !path || !path[0])
    return FS_ERROR_INVALID;
  int32_t dev_idx = block_device_find(device);
  if (dev_idx < 0)
    return FS_ERROR_NOT_FOUND;
  struct storage_device_info info;
  if (!block_device_get_info((uint32_t)dev_idx, &info))
    return FS_ERROR_INVALID;
  if (!info.operational || !info.writable)
    return FS_ERROR_READ_ONLY;
  struct fs_driver *driver = fs_driver_request("ext2");
  struct fs_instance *instance =
      driver ? fs_instance_get_device(driver, device, 0) : 0;
  if (!instance)
    return FS_ERROR_IO;
  const struct vfs_fs_ops *ops = instance->driver->ops;
  void *context = instance->context;
  uint64_t total = klog_total_bytes();
  uint64_t cursor = total > (8 * 1024 * 1024) ? total - 8 * 1024 * 1024 : 0;
  uint64_t write_cursor = cursor;
  int32_t result = 0;
  char *log_buffer = kmalloc(64 * 1024);
  if (!log_buffer || !ops->write_file || !ops->append_file) {
    result = FS_ERROR_NO_SPACE;
  } else {
    if (ops->unlink)
      (void)ops->unlink(context, path);
    int32_t created = ops->write_file(context, path, "", 0);
    if (created < 0)
      result = created;
  }
  uint32_t total_written = 0;
  bool data_lost = false;
  while (result == 0 && write_cursor < total) {
    uint32_t to_read = 64 * 1024;
    if (write_cursor + to_read > total)
      to_read = (uint32_t)(total - write_cursor);
    uint32_t got =
        klog_read_since(&write_cursor, log_buffer, to_read, &data_lost);
    if (got == 0)
      break;
    int32_t wr = ops->append_file(context, path, log_buffer, got);
    if (wr < 0) {
      wr = ops->write_file(context, path, log_buffer, got);
      if (wr < 0)
        break;
    }
    total_written += got;
    if (data_lost)
      break;
  }
  kfree(log_buffer);
  (void)fs_instance_sync(instance);
  fs_instance_put(instance);
  if (result < 0)
    return result;
  if (total_written == 0)
    return FS_ERROR_IO;
  return (int32_t)total_written;
}

static struct fs_instance *query_instance(const char *path,
                                           struct vfs_resolved *resolved,
                                           const char **relative) {
  struct vfs_mount *mount;
  if (path) {
    if (resolve(path, resolved) < 0)
      return 0;
    mount = resolved->mount;
    *relative = resolved->relative;
  } else {
    mount = vfs_mount_at_in(mnt_ns_current(), "/");
    *relative = 0;
  }
  if (!mount || !mount->super->owner)
    return 0;
  struct fs_instance *instance = mount->super->owner;
  return instance->driver->query ? instance : 0;
}

static int32_t instance_query(uint32_t kind, const char *path, uint32_t ino,
                              void *out) {
  MUTEX_SCOPE(&vfs_mutex);
  struct vfs_resolved resolved;
  const char *relative;
  struct fs_instance *instance = query_instance(path, &resolved, &relative);
  if (!instance)
    return FS_ERROR_UNSUPPORTED;
  return instance->driver->query(instance->context, kind, relative, ino, out);
}

int32_t vfs_ext2_stat(const char *path, struct ext2_stat_info *out) {
  return instance_query(FS_QUERY_STAT_PATH, path, 0, out);
}
int32_t vfs_ext2_inode(uint32_t ino, struct ext2_stat_info *out) {
  return instance_query(FS_QUERY_STAT_INODE, 0, ino, out);
}
int32_t vfs_ext2_super(struct ext2_super_info *out) {
  return instance_query(FS_QUERY_SUPER, 0, 0, out);
}
int32_t vfs_ext2_blocks(const char *path, struct ext2_blocks_info *out) {
  return instance_query(FS_QUERY_BLOCKS_PATH, path, 0, out);
}
int32_t vfs_ext2_inode_blocks(uint32_t ino, struct ext2_blocks_info *out) {
  return instance_query(FS_QUERY_BLOCKS_INODE, 0, ino, out);
}

static bool selftest_stat(const char *path, bool directory) {
  struct file_stat_info info;
  if (vfs_stat(path, &info) < 0) {
    klogf(KLOG_WARN, "vfs: selftest %s missing", path);
    return false;
  }
  if ((info.is_directory != 0) != directory) {
    klogf(KLOG_WARN, "vfs: selftest %s wrong type", path);
    return false;
  }
  return true;
}

static bool selftest_read(const char *path, const char *expected_prefix) {
  int32_t fd = vfs_open(path);
  if (fd < 0) {
    klogf(KLOG_WARN, "vfs: selftest open %s failed %d", path, fd);
    return false;
  }
  char buffer[64];
  int32_t count = vfs_read(fd, buffer, sizeof(buffer) - 1);
  (void)vfs_close(fd);
  if (count < 0) {
    klogf(KLOG_WARN, "vfs: selftest read %s failed %d", path, count);
    return false;
  }
  buffer[count] = '\0';
  if (expected_prefix && strncmp(buffer, expected_prefix, strlen(expected_prefix)) != 0) {
    klogf(KLOG_WARN, "vfs: selftest %s content mismatch", path);
    return false;
  }
  return true;
}

static bool selftest_tmp(void) {
  const char *path = "/tmp/.vfs-selftest";
  if (vfs_write_file(path, "purec", 5) != 5) {
    klog(KLOG_WARN, "vfs: selftest /tmp write failed");
    return false;
  }
  bool ok = selftest_read(path, "purec");
  (void)vfs_delete(path);
  return ok;
}

void vfs_selftest(void) {
  uint32_t failed = 0;
  failed += !selftest_stat("/", true);
  failed += !selftest_stat("/bin/ls", false);
  failed += !selftest_stat("/bin/sh", false);
  failed += !selftest_stat("/sbin/getty", false);
  failed += !selftest_stat("/sbin/init", false);
  failed += !selftest_stat("/etc/hostname", false);
  failed += !selftest_stat("/etc", true);
  failed += !selftest_stat("/dev", true);
  failed += !selftest_stat("/dev/null", false);
  failed += !selftest_stat("/proc", true);
  failed += !selftest_stat("/sys", true);
  failed += !selftest_read("/sys/kernel/version", "PureC OS");
  failed += !selftest_stat("/tmp", true);
  failed += !selftest_stat("/home", true);
  failed += !selftest_stat("/var/log", true);
  failed += !selftest_stat("/mnt", true);
  failed += !selftest_read("/proc/version", "PureC OS");
  failed += !selftest_read("/etc/hostname", "purec");
  failed += !selftest_read("/dev/zero", 0);
  failed += !selftest_tmp();
  static struct fs_directory_entry_long entries[64];
  int32_t count = vfs_list_long("/", entries, 64);
  if (count < 10) {
    klogf(KLOG_WARN, "vfs: selftest root listing only %d entries", count);
    failed++;
  }
  if (failed)
    klogf(KLOG_WARN, "vfs: selftest FAILED checks=%u", failed);
  else
    klog(KLOG_OK, "vfs: selftest passed");
}

int32_t vfs_sync(void) {
  MUTEX_SCOPE(&vfs_mutex);
  return fs_instances_sync() ? 0 : FS_ERROR_IO;
}

static void vfs_writeback_thread(void *arg) {
  (void)arg;
  for (;;) {
    scheduler_sleep(1000);
    MUTEX_SCOPE(&vfs_mutex);
    fs_instances_tick();
  }
}

void vfs_writeback_start(void) {
  int tid = scheduler_create_thread(vfs_writeback_thread, 0, "fs-writeback", 3, -1);
  if (tid < 0)
    klog(KLOG_WARN, "vfs: writeback thread not started, dirty blocks flush on pressure only");
}
