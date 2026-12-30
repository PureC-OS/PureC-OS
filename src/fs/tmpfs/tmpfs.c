#include "../vfs/vfs_backends.h"
#include <uapi/fs/fs_types.h>
#include <uapi/fs/stat.h>
#include "../../lib/string.h"
#include "../vfs/vfs_path.h"
#include "../../mm/kmalloc.h"
#include "../../mm/pmm.h"

uint32_t wallclock_unix_seconds(void);

#define TMPFS_NAME_MAX VFS_NAME_MAX
#define TMPFS_PAGE 4096u
#define TMPFS_ROOT 0

struct node {
  bool used;
  bool directory;
  bool orphan;
  bool symlink;
  int32_t parent;
  char *name;
  uint8_t *data;
  uint64_t physical;
  uint64_t pages;
  uint32_t size;
  uint32_t atime;
  uint32_t mtime;
  uint32_t ctime;
};

struct handle {
  int32_t node;
  uint32_t position;
};

struct tmpfs {
  struct node **nodes;
  uint32_t node_capacity;
  struct handle **handles;
  uint32_t handle_capacity;
  uint64_t used_pages;
  uint64_t page_limit;
};

static struct node *node_at(struct tmpfs *fs, int32_t index) {
  if (index < 0 || (uint32_t)index >= fs->node_capacity)
    return 0;
  return fs->nodes[index];
}

void *vfs_tmpfs_create(void) {
  struct tmpfs *fs = kzalloc(sizeof(*fs));
  if (!fs)
    return 0;
  fs->nodes = kzalloc(sizeof(struct node *) * 16);
  if (!fs->nodes) {
    kfree(fs);
    return 0;
  }
  fs->node_capacity = 16;
  struct node *root = kzalloc(sizeof(*root));
  if (!root) {
    kfree(fs->nodes);
    kfree(fs);
    return 0;
  }
  root->directory = true;
  root->parent = TMPFS_ROOT;
  fs->nodes[TMPFS_ROOT] = root;
  uint64_t quarter = pmm_total_bytes() / 4 / TMPFS_PAGE;
  uint64_t cap = (64ULL * 1024 * 1024) / TMPFS_PAGE;
  fs->page_limit = quarter < cap ? quarter : cap;
  if (fs->page_limit < 16)
    fs->page_limit = 16;
  return fs;
}

static void release_data(struct tmpfs *fs, struct node *node);

static void free_node(struct tmpfs *fs, int32_t index) {
  struct node *node = fs->nodes[index];
  if (!node)
    return;
  release_data(fs, node);
  kfree(node->name);
  kfree(node);
  fs->nodes[index] = 0;
}

void vfs_tmpfs_destroy(void *instance) {
  struct tmpfs *fs = instance;
  if (!fs)
    return;
  for (uint32_t i = 0; i < fs->handle_capacity; i++)
    kfree(fs->handles[i]);
  kfree(fs->handles);
  for (uint32_t i = 0; i < fs->node_capacity; i++)
    free_node(fs, (int32_t)i);
  kfree(fs->nodes);
  kfree(fs);
}

static int32_t find_child(struct tmpfs *fs, int32_t parent, const char *name, uint32_t length) {
  for (uint32_t i = 1; i < fs->node_capacity; i++) {
    struct node *node = fs->nodes[i];
    if (!node || node->parent != parent)
      continue;
    if (strlen(node->name) == length && memcmp(node->name, name, length) == 0)
      return (int32_t)i;
  }
  return -1;
}

static int32_t lookup(struct tmpfs *fs, const char *path) {
  if (!path || path[0] != '/')
    return FS_ERROR_INVALID;
  int32_t current = TMPFS_ROOT;
  const char *cursor = path;
  while (*cursor) {
    while (*cursor == '/')
      cursor++;
    if (!*cursor)
      break;
    const char *start = cursor;
    while (*cursor && *cursor != '/')
      cursor++;
    if (!fs->nodes[current]->directory)
      return FS_ERROR_NOT_DIR;
    current = find_child(fs, current, start, (uint32_t)(cursor - start));
    if (current < 0)
      return FS_ERROR_NOT_FOUND;
  }
  return current;
}

static int32_t lookup_length(struct tmpfs *fs, const char *path, uint32_t length) {
  char *copy = kmalloc((size_t)length + 1);
  if (!copy)
    return FS_ERROR_NO_SPACE;
  memcpy(copy, path, length);
  copy[length] = '\0';
  int32_t found = lookup(fs, copy);
  kfree(copy);
  return found;
}

static int32_t split_parent(struct tmpfs *fs, const char *path, int32_t *parent, const char **leaf,
                            uint32_t *leaf_length) {
  if (!path || path[0] != '/')
    return FS_ERROR_INVALID;
  uint32_t length = (uint32_t)strlen(path);
  while (length > 1 && path[length - 1] == '/')
    length--;
  uint32_t slash = length;
  while (slash > 0 && path[slash - 1] != '/')
    slash--;
  uint32_t name_length = length - slash;
  if (!name_length)
    return FS_ERROR_INVALID;
  if (name_length > TMPFS_NAME_MAX)
    return FS_ERROR_INVALID;
  uint32_t directory_length = slash > 1 ? slash - 1 : 1;
  int32_t found = lookup_length(fs, path, directory_length);
  if (found < 0)
    return found;
  if (!fs->nodes[found]->directory)
    return FS_ERROR_NOT_DIR;
  *parent = found;
  *leaf = path + slash;
  *leaf_length = name_length;
  return 0;
}

static int32_t allocate_node(struct tmpfs *fs, int32_t parent, const char *name, uint32_t length,
                             bool directory) {
  uint32_t slot = 1;
  while (slot < fs->node_capacity && fs->nodes[slot])
    slot++;
  if (slot >= fs->node_capacity) {
    uint32_t capacity = fs->node_capacity * 2;
    struct node **grown = krealloc(fs->nodes, sizeof(struct node *) * capacity);
    if (!grown)
      return FS_ERROR_NO_SPACE;
    memset(grown + fs->node_capacity, 0,
           sizeof(struct node *) * (capacity - fs->node_capacity));
    fs->nodes = grown;
    fs->node_capacity = capacity;
  }
  struct node *node = kzalloc(sizeof(*node));
  if (!node)
    return FS_ERROR_NO_SPACE;
  node->name = kstrndup(name, length);
  if (!node->name) {
    kfree(node);
    return FS_ERROR_NO_SPACE;
  }
  node->directory = directory;
  node->parent = parent;
  node->atime = node->mtime = node->ctime = wallclock_unix_seconds();
  fs->nodes[slot] = node;
  return (int32_t)slot;
}

static void release_data(struct tmpfs *fs, struct node *node) {
  if (node->physical)
    pmm_free_contiguous(node->physical, node->pages);
  fs->used_pages -= node->pages;
  node->data = 0;
  node->physical = 0;
  node->pages = 0;
  node->size = 0;
}

static int32_t reserve(struct tmpfs *fs, struct node *node, uint32_t needed) {
  uint64_t pages = ((uint64_t)needed + TMPFS_PAGE - 1) / TMPFS_PAGE;
  if (pages <= node->pages)
    return 0;
  if (fs->used_pages - node->pages + pages > fs->page_limit)
    return FS_ERROR_NO_SPACE;
  uint64_t physical = pmm_allocate_contiguous(pages);
  if (!physical)
    return FS_ERROR_NO_SPACE;
  uint8_t *data = pmm_physical_to_virtual(physical);
  memset(data, 0, (size_t)(pages * TMPFS_PAGE));
  if (node->size)
    memcpy(data, node->data, node->size);
  if (node->physical)
    pmm_free_contiguous(node->physical, node->pages);
  fs->used_pages = fs->used_pages - node->pages + pages;
  node->data = data;
  node->physical = physical;
  node->pages = pages;
  return 0;
}

static bool is_open(struct tmpfs *fs, int32_t node) {
  for (uint32_t i = 0; i < fs->handle_capacity; i++)
    if (fs->handles[i] && fs->handles[i]->node == node)
      return true;
  return false;
}

static int32_t tmpfs_open(void *context, const char *path) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  if (node < 0)
    return node;
  if (fs->nodes[node]->directory)
    return FS_ERROR_NOT_FILE;
  uint32_t slot = 0;
  while (slot < fs->handle_capacity && fs->handles[slot])
    slot++;
  if (slot >= fs->handle_capacity) {
    uint32_t capacity = fs->handle_capacity ? fs->handle_capacity * 2 : 16;
    struct handle **grown = krealloc(fs->handles, sizeof(struct handle *) * capacity);
    if (!grown)
      return FS_ERROR_NO_SPACE;
    memset(grown + fs->handle_capacity, 0,
           sizeof(struct handle *) * (capacity - fs->handle_capacity));
    fs->handles = grown;
    fs->handle_capacity = capacity;
  }
  struct handle *handle = kzalloc(sizeof(*handle));
  if (!handle)
    return FS_ERROR_NO_SPACE;
  handle->node = node;
  fs->handles[slot] = handle;
  return (int32_t)slot;
}

static struct handle *get_handle(struct tmpfs *fs, int32_t descriptor) {
  if (descriptor < 0 || (uint32_t)descriptor >= fs->handle_capacity)
    return 0;
  return fs->handles[descriptor];
}

static int32_t tmpfs_read(void *context, int32_t descriptor, void *buffer,
                          uint32_t count) {
  struct tmpfs *fs = context;
  struct handle *handle = get_handle(fs, descriptor);
  if (!handle)
    return FS_ERROR_INVALID;
  struct node *node = fs->nodes[handle->node];
  if (handle->position >= node->size)
    return 0;
  uint32_t remaining = node->size - handle->position;
  uint32_t amount = count < remaining ? count : remaining;
  memcpy(buffer, node->data + handle->position, amount);
  handle->position += amount;
  return (int32_t)amount;
}

static int64_t tmpfs_seek(void *context, int32_t descriptor, int64_t offset,
                          uint32_t whence) {
  struct tmpfs *fs = context;
  struct handle *handle = get_handle(fs, descriptor);
  if (!handle)
    return FS_ERROR_INVALID;
  int64_t base = whence == SEEK_CUR   ? (int64_t)handle->position
                 : whence == SEEK_END ? (int64_t)fs->nodes[handle->node]->size
                                      : 0;
  int64_t target = base + offset;
  if (target < 0)
    return FS_ERROR_INVALID;
  if (target > (int64_t)fs->nodes[handle->node]->size)
    target = fs->nodes[handle->node]->size;
  handle->position = (uint32_t)target;
  return target;
}

static int32_t tmpfs_close(void *context, int32_t descriptor) {
  struct tmpfs *fs = context;
  struct handle *handle = get_handle(fs, descriptor);
  if (!handle)
    return FS_ERROR_INVALID;
  int32_t node = handle->node;
  kfree(handle);
  fs->handles[descriptor] = 0;
  if (fs->nodes[node]->orphan && !is_open(fs, node))
    free_node(fs, node);
  return 0;
}

static int32_t tmpfs_pwrite(void *context, int32_t descriptor, uint64_t offset,
                            const void *buffer, uint32_t count) {
  struct tmpfs *fs = context;
  struct handle *handle = get_handle(fs, descriptor);
  if (!handle || (!buffer && count))
    return FS_ERROR_INVALID;
  if (!count)
    return 0;
  if (offset + count > 0xFFFFFFFFull)
    return FS_ERROR_NO_SPACE;
  struct node *node = fs->nodes[handle->node];
  uint32_t end = (uint32_t)offset + count;
  int32_t status = reserve(fs, node, end > node->size ? end : node->size);
  if (status < 0)
    return status;
  if (offset > node->size)
    memset(node->data + node->size, 0, (size_t)(offset - node->size));
  memcpy(node->data + offset, buffer, count);
  if (end > node->size)
    node->size = end;
  node->mtime = node->ctime = wallclock_unix_seconds();
  return (int32_t)count;
}

static int32_t tmpfs_ftruncate(void *context, int32_t descriptor,
                               uint64_t length) {
  struct tmpfs *fs = context;
  struct handle *handle = get_handle(fs, descriptor);
  if (!handle)
    return FS_ERROR_INVALID;
  if (length > 0xFFFFFFFFull)
    return FS_ERROR_NO_SPACE;
  struct node *node = fs->nodes[handle->node];
  if (length > node->size) {
    int32_t status = reserve(fs, node, (uint32_t)length);
    if (status < 0)
      return status;
    memset(node->data + node->size, 0, (size_t)(length - node->size));
  } else if (node->data && length < node->size) {
    memset(node->data + length, 0, (size_t)(node->size - length));
  }
  node->size = (uint32_t)length;
  node->mtime = node->ctime = wallclock_unix_seconds();
  return 0;
}

static int32_t tmpfs_fsize(void *context, int32_t descriptor, uint64_t *size) {
  struct tmpfs *fs = context;
  struct handle *handle = get_handle(fs, descriptor);
  if (!handle || !size)
    return FS_ERROR_INVALID;
  *size = fs->nodes[handle->node]->size;
  return 0;
}

static int32_t tmpfs_stat(void *context, const char *path,
                          struct file_stat_info *out) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  if (node < 0)
    return node;
  out->size = fs->nodes[node]->size;
  out->is_directory = fs->nodes[node]->directory ? 1 : 0;
  out->reserved = FS_NODE_FILE;
  return 0;
}

static int32_t list_directory(struct tmpfs *fs, const char *path, void *entries,
                              uint32_t capacity, bool long_names) {
  int32_t directory = lookup(fs, path);
  if (directory < 0)
    return directory;
  if (!fs->nodes[directory]->directory)
    return FS_ERROR_NOT_DIR;
  uint32_t count = 0;
  for (uint32_t i = 1; i < fs->node_capacity && count < capacity; i++) {
    if (!fs->nodes[i] || fs->nodes[i]->parent != directory)
      continue;
    uint8_t attributes = fs->nodes[i]->directory ? FS_ATTRIBUTE_DIRECTORY : 0;
    if (long_names) {
      struct fs_directory_entry_long *entry = &((struct fs_directory_entry_long *)entries)[count];
      strncpy(entry->name, fs->nodes[i]->name, FS_LONG_NAME_CAPACITY - 1);
      entry->name[FS_LONG_NAME_CAPACITY - 1] = '\0';
      entry->size = fs->nodes[i]->size;
      entry->attributes = attributes;
      memset(entry->reserved, 0, sizeof(entry->reserved));
    } else {
      struct fs_directory_entry *entry = &((struct fs_directory_entry *)entries)[count];
      strncpy(entry->name, fs->nodes[i]->name, FS_DIRECTORY_NAME_CAPACITY - 1);
      entry->name[FS_DIRECTORY_NAME_CAPACITY - 1] = '\0';
      entry->size = fs->nodes[i]->size;
      entry->attributes = attributes;
    }
    count++;
  }
  return (int32_t)count;
}

static int32_t tmpfs_stat_ex(void *context, const char *path,
                             struct file_stat_ex *out) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  if (node < 0)
    return node;
  memset(out, 0, sizeof(*out));
  out->size = fs->nodes[node]->size;
  out->is_directory = fs->nodes[node]->directory ? 1 : 0;
  out->flags = fs->nodes[node]->symlink ? FILE_STAT_FLAG_SYMLINK : 0;
  out->atime = fs->nodes[node]->atime;
  out->mtime = fs->nodes[node]->mtime;
  out->ctime = fs->nodes[node]->ctime;
  return 0;
}

static int32_t tmpfs_set_times(void *context, const char *path,
                                uint32_t atime, uint32_t mtime) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  if (node < 0)
    return node;
  fs->nodes[node]->atime = atime;
  fs->nodes[node]->mtime = mtime;
  fs->nodes[node]->ctime = wallclock_unix_seconds();
  return 0;
}

static int32_t tmpfs_list(void *context, const char *path,
                          struct fs_directory_entry *entries, uint32_t capacity) {
  struct tmpfs *fs = context;
  return list_directory(fs, path, entries, capacity, false);
}

static int32_t tmpfs_list_long(void *context, const char *path,
                               struct fs_directory_entry_long *entries,
                               uint32_t capacity) {
  struct tmpfs *fs = context;
  return list_directory(fs, path, entries, capacity, true);
}

static int32_t create_entry(struct tmpfs *fs, const char *path, bool directory) {
  int32_t parent;
  const char *leaf;
  uint32_t length;
  int32_t status = split_parent(fs, path, &parent, &leaf, &length);
  if (status < 0)
    return status;
  if (find_child(fs, parent, leaf, length) >= 0)
    return FS_ERROR_EXISTS;
  status = allocate_node(fs, parent, leaf, length, directory);
  return status < 0 ? status : 0;
}

static int32_t tmpfs_symlink(void *context, const char *path,
                             const char *target) {
  struct tmpfs *fs = context;
  uint32_t length = target ? (uint32_t)strlen(target) : 0;
  if (!length || length > 4095)
    return FS_ERROR_INVALID;
  int32_t parent;
  const char *leaf;
  uint32_t leaf_length;
  int32_t status = split_parent(fs, path, &parent, &leaf, &leaf_length);
  if (status < 0)
    return status;
  if (find_child(fs, parent, leaf, leaf_length) >= 0)
    return FS_ERROR_EXISTS;
  int32_t node = allocate_node(fs, parent, leaf, leaf_length, false);
  if (node < 0)
    return node;
  status = reserve(fs, fs->nodes[node], length);
  if (status < 0) {
    free_node(fs, node);
    return status;
  }
  memcpy(fs->nodes[node]->data, target, length);
  fs->nodes[node]->size = length;
  fs->nodes[node]->symlink = true;
  return 0;
}

static int32_t tmpfs_readlink(void *context, const char *path, char *out,
                              uint32_t capacity) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  if (node < 0)
    return node;
  if (!fs->nodes[node]->symlink)
    return FS_ERROR_INVALID;
  uint32_t length = fs->nodes[node]->size;
  if (length + 1 > capacity)
    return FS_ERROR_INVALID;
  memcpy(out, fs->nodes[node]->data, length);
  out[length] = '\0';
  return (int32_t)length;
}

static int32_t tmpfs_link_walk(void *context, const char *path,
                               bool follow_last, char *target,
                               uint32_t capacity, uint32_t *consumed) {
  struct tmpfs *fs = context;
  if (!path || path[0] != '/')
    return 0;
  int32_t current = TMPFS_ROOT;
  const char *cursor = path;
  while (*cursor) {
    while (*cursor == '/')
      cursor++;
    if (!*cursor)
      return 0;
    const char *start = cursor;
    while (*cursor && *cursor != '/')
      cursor++;
    if (!fs->nodes[current]->directory)
      return 0;
    current = find_child(fs, current, start, (uint32_t)(cursor - start));
    if (current < 0)
      return 0;
    const char *rest = cursor;
    while (*rest == '/')
      rest++;
    bool last = !*rest;
    struct node *node = fs->nodes[current];
    if (node->symlink && (!last || follow_last)) {
      if (node->size + 1 > capacity)
        return FS_ERROR_INVALID;
      memcpy(target, node->data, node->size);
      target[node->size] = '\0';
      *consumed = (uint32_t)(cursor - path);
      return 1;
    }
  }
  return 0;
}

static int32_t tmpfs_create_file(void *context, const char *path) {
  struct tmpfs *fs = context;
  return create_entry(fs, path, false);
}

static int32_t tmpfs_create_directory(void *context, const char *path) {
  struct tmpfs *fs = context;
  return create_entry(fs, path, true);
}

static bool has_children(struct tmpfs *fs, int32_t directory) {
  for (uint32_t i = 1; i < fs->node_capacity; i++)
    if (fs->nodes[i] && fs->nodes[i]->parent == directory)
      return true;
  return false;
}

static int32_t tmpfs_unlink(void *context, const char *path) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  if (node < 0)
    return node;
  if (node == TMPFS_ROOT)
    return FS_ERROR_BUSY;
  if (fs->nodes[node]->directory && has_children(fs, node))
    return FS_ERROR_NOT_BLANK;
  if (!fs->nodes[node]->directory && is_open(fs, node)) {
    fs->nodes[node]->orphan = true;
    fs->nodes[node]->parent = -1;
    fs->nodes[node]->name[0] = '\0';
    return 0;
  }
  free_node(fs, node);
  return 0;
}

static bool valid_name(const char *name) {
  uint32_t length = (uint32_t)strlen(name);
  if (!length || length > TMPFS_NAME_MAX)
    return false;
  for (uint32_t i = 0; i < length; i++)
    if (name[i] == '/')
      return false;
  return true;
}

static int32_t tmpfs_rename(void *context, const char *path, const char *new_name) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  if (node < 0)
    return node;
  if (node == TMPFS_ROOT)
    return FS_ERROR_BUSY;
  if (!valid_name(new_name))
    return FS_ERROR_INVALID;
  uint32_t length = (uint32_t)strlen(new_name);
  int32_t existing = find_child(fs, fs->nodes[node]->parent, new_name, length);
  if (existing >= 0 && existing != node)
    return FS_ERROR_EXISTS;
  char *name = kstrndup(new_name, length);
  if (!name)
    return FS_ERROR_NO_SPACE;
  kfree(fs->nodes[node]->name);
  fs->nodes[node]->name = name;
  return 0;
}

static bool is_ancestor(struct tmpfs *fs, int32_t ancestor, int32_t node) {
  for (int32_t current = node; current != TMPFS_ROOT; current = fs->nodes[current]->parent)
    if (current == ancestor)
      return true;
  return ancestor == TMPFS_ROOT;
}

static int32_t tmpfs_move(void *context, const char *path, const char *destination) {
  struct tmpfs *fs = context;
  int32_t node = lookup(fs, path);
  int32_t directory = lookup(fs, destination);
  if (node < 0)
    return node;
  if (directory < 0)
    return directory;
  if (node == TMPFS_ROOT)
    return FS_ERROR_BUSY;
  if (!fs->nodes[directory]->directory)
    return FS_ERROR_NOT_DIR;
  if (fs->nodes[node]->directory && is_ancestor(fs, node, directory))
    return FS_ERROR_INVALID;
  uint32_t length = (uint32_t)strlen(fs->nodes[node]->name);
  int32_t existing = find_child(fs, directory, fs->nodes[node]->name, length);
  if (existing >= 0 && existing != node)
    return FS_ERROR_EXISTS;
  fs->nodes[node]->parent = directory;
  return 0;
}

static int32_t obtain_file(struct tmpfs *fs, const char *path, int32_t *node) {
  int32_t found = lookup(fs, path);
  if (found == FS_ERROR_NOT_FOUND) {
    int32_t status = create_entry(fs, path, false);
    if (status < 0)
      return status;
    found = lookup(fs, path);
  }
  if (found < 0)
    return found;
  if (fs->nodes[found]->directory)
    return FS_ERROR_NOT_FILE;
  *node = found;
  return 0;
}

static int32_t tmpfs_write_file(void *context, const char *path, const void *buffer,
                                uint32_t count) {
  struct tmpfs *fs = context;
  int32_t node;
  int32_t status = obtain_file(fs, path, &node);
  if (status < 0)
    return status;
  status = reserve(fs, fs->nodes[node], count);
  if (status < 0)
    return status;
  if (count)
    memcpy(fs->nodes[node]->data, buffer, count);
  fs->nodes[node]->size = count;
  fs->nodes[node]->mtime = fs->nodes[node]->ctime = wallclock_unix_seconds();
  return (int32_t)count;
}

static int32_t tmpfs_append_file(void *context, const char *path, const void *buffer,
                                 uint32_t count) {
  struct tmpfs *fs = context;
  int32_t node;
  int32_t status = obtain_file(fs, path, &node);
  if (status < 0)
    return status;
  if (fs->nodes[node]->size + (uint64_t)count > 0xFFFFFFFFull)
    return FS_ERROR_NO_SPACE;
  status = reserve(fs, fs->nodes[node], fs->nodes[node]->size + count);
  if (status < 0)
    return status;
  if (count)
    memcpy(fs->nodes[node]->data + fs->nodes[node]->size, buffer, count);
  fs->nodes[node]->size += count;
  fs->nodes[node]->mtime = fs->nodes[node]->ctime = wallclock_unix_seconds();
  return (int32_t)count;
}

const struct vfs_fs_ops vfs_tmpfs_ops = {
    .name = "tmpfs",
    .open = tmpfs_open,
    .read = tmpfs_read,
    .seek = tmpfs_seek,
    .close = tmpfs_close,
    .stat = tmpfs_stat,
    .stat_ex = tmpfs_stat_ex,
    .set_times = tmpfs_set_times,
    .list = tmpfs_list,
    .list_long = tmpfs_list_long,
    .create_file = tmpfs_create_file,
    .create_directory = tmpfs_create_directory,
    .unlink = tmpfs_unlink,
    .rename = tmpfs_rename,
    .move = tmpfs_move,
    .write_file = tmpfs_write_file,
    .append_file = tmpfs_append_file,
    .pwrite = tmpfs_pwrite,
    .symlink = tmpfs_symlink,
    .readlink = tmpfs_readlink,
    .link_walk = tmpfs_link_walk,
    .ftruncate = tmpfs_ftruncate,
    .fsize = tmpfs_fsize,
};
