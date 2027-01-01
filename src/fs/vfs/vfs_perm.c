// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (C) 2026 pablaofficeal, PureC OS
 *
 * Права и владельцы для файловых систем, которые сами их не хранят, в первую
 * очередь tmpfs. Ключ это полный путь.
 * Раньше тут была таблица на 512 путей на всю систему. Кончилась она, и новый
 * файл в /tmp молча становился рутовым и читаемым для всех, даже если его
 * создали с правами 600. Поэтому никаких потолков, пока есть память.
 */
#include "vfs_perm.h"
#include "../../kernel/sync/mutex.h"
#include "../../lib/string.h"
#include "../../mm/kmalloc.h"
#include <uapi/fs/fs_types.h>

#define PERM_BUCKETS_INITIAL 64u

struct perm_entry {
  struct perm_entry *next;
  uint32_t hash;
  struct vfs_perm_meta meta;
  char path[];
};

static mutex_t perm_mutex;
static struct perm_entry **buckets;
static uint32_t bucket_count; /* всегда степень двойки */
static uint32_t entry_count;

static uint32_t text_length(const char *text) {
  uint32_t length = 0;
  while (text[length])
    length++;
  return length;
}

static bool text_equal(const char *left, const char *right) {
  while (*left && *left == *right) {
    left++;
    right++;
  }
  return *left == *right;
}

static bool path_has_prefix(const char *path, const char *prefix) {
  uint32_t length = text_length(prefix);
  for (uint32_t i = 0; i < length; i++)
    if (path[i] != prefix[i])
      return false;
  return path[length] == '\0' || path[length] == '/';
}

static uint32_t hash_path(const char *path) {
  uint32_t hash = 2166136261u;
  for (; *path; path++)
    hash = (hash ^ (uint8_t)*path) * 16777619u;
  return hash;
}

static void link_entry(struct perm_entry *entry) {
  struct perm_entry **bucket = &buckets[entry->hash & (bucket_count - 1)];
  entry->next = *bucket;
  *bucket = entry;
}

/* Не хватило памяти на рост, не страшно: цепочки станут длиннее, и всё. */
static bool make_room(void) {
  if (buckets && entry_count < bucket_count)
    return true;
  uint32_t old_count = bucket_count;
  struct perm_entry **old = buckets;
  uint32_t grown_count = old_count ? old_count * 2 : PERM_BUCKETS_INITIAL;
  struct perm_entry **grown = kcalloc(grown_count, sizeof(*grown));
  if (!grown)
    return old != 0;
  buckets = grown;
  bucket_count = grown_count;
  for (uint32_t i = 0; i < old_count; i++)
    while (old[i]) {
      struct perm_entry *entry = old[i];
      old[i] = entry->next;
      link_entry(entry);
    }
  kfree(old);
  return true;
}

static struct perm_entry *find_entry(const char *path) {
  if (!buckets)
    return 0;
  uint32_t hash = hash_path(path);
  for (struct perm_entry *entry = buckets[hash & (bucket_count - 1)]; entry;
       entry = entry->next)
    if (entry->hash == hash && text_equal(entry->path, path))
      return entry;
  return 0;
}

/* Путь из двух кусков: при переименовании к новому началу цепляется старый
 * хвост. */
static struct perm_entry *add_entry(const char *head, const char *tail,
                                    const struct vfs_perm_meta *meta) {
  if (!make_room())
    return 0;
  uint32_t head_length = text_length(head);
  uint32_t tail_length = text_length(tail);
  struct perm_entry *entry =
      kmalloc(sizeof(*entry) + head_length + tail_length + 1);
  if (!entry)
    return 0;
  memcpy(entry->path, head, head_length);
  memcpy(entry->path + head_length, tail, tail_length + 1);
  entry->hash = hash_path(entry->path);
  entry->meta = *meta;
  link_entry(entry);
  entry_count++;
  return entry;
}

/* Вынуть path и всё, что под ним. Вернётся списком, освобождает вызывающий. */
static struct perm_entry *take_subtree(const char *path) {
  struct perm_entry *taken = 0;
  for (uint32_t i = 0; i < bucket_count; i++)
    for (struct perm_entry **link = &buckets[i]; *link;) {
      struct perm_entry *entry = *link;
      if (!path_has_prefix(entry->path, path)) {
        link = &entry->next;
        continue;
      }
      *link = entry->next;
      entry->next = taken;
      taken = entry;
      entry_count--;
    }
  return taken;
}

bool vfs_perm_allowed(uint32_t uid, uint32_t gid,
                      const struct vfs_perm_meta *meta, uint32_t want) {
  if (uid == 0)
    return true;
  uint32_t bits;
  if (uid == meta->uid)
    bits = (meta->mode >> 6) & 7u;
  else if (gid == meta->gid)
    bits = (meta->mode >> 3) & 7u;
  else
    bits = meta->mode & 7u;
  return (bits & want) == (want & 7u);
}

void vfs_perm_default(struct vfs_perm_meta *meta, bool directory) {
  meta->mode = directory ? VFS_MODE_DEFAULT_DIR : VFS_MODE_DEFAULT_FILE;
  meta->uid = 0;
  meta->gid = 0;
}

int32_t vfs_perm_set(const char *path, const struct vfs_perm_meta *meta) {
  if (!path || !meta)
    return FS_ERROR_INVALID;
  MUTEX_SCOPE(&perm_mutex);
  struct perm_entry *entry = find_entry(path);
  if (entry)
    entry->meta = *meta;
  else
    entry = add_entry(path, "", meta);
  if (!entry)
    return FS_ERROR_NO_SPACE;
  entry->meta.mode &= VFS_MODE_MASK;
  return 0;
}

bool vfs_perm_get(const char *path, struct vfs_perm_meta *meta) {
  MUTEX_SCOPE(&perm_mutex);
  const struct perm_entry *entry = find_entry(path);
  if (!entry)
    return false;
  *meta = entry->meta;
  return true;
}

int32_t vfs_perm_chmod(const char *path, uint16_t mode) {
  struct vfs_perm_meta meta;
  if (!vfs_perm_get(path, &meta))
    vfs_perm_default(&meta, false);
  meta.mode = mode & VFS_MODE_MASK;
  return vfs_perm_set(path, &meta);
}

int32_t vfs_perm_chown(const char *path, uint32_t uid, uint32_t gid) {
  struct vfs_perm_meta meta;
  if (!vfs_perm_get(path, &meta))
    vfs_perm_default(&meta, false);
  if (uid != USER_ID_NONE)
    meta.uid = uid;
  if (gid != USER_ID_NONE)
    meta.gid = gid;
  return vfs_perm_set(path, &meta);
}

static void free_list(struct perm_entry *entry) {
  while (entry) {
    struct perm_entry *next = entry->next;
    kfree(entry);
    entry = next;
  }
}

void vfs_perm_forget(const char *path) {
  MUTEX_SCOPE(&perm_mutex);
  free_list(take_subtree(path));
}

void vfs_perm_rename(const char *from, const char *to) {
  if (text_equal(from, to))
    return;
  MUTEX_SCOPE(&perm_mutex);
  uint32_t from_length = text_length(from);
  struct perm_entry *entry = take_subtree(from);
  /* На этом месте мог лежать другой файл, его права новому ни к чему. */
  free_list(take_subtree(to));
  while (entry) {
    struct perm_entry *next = entry->next;
    (void)add_entry(to, entry->path + from_length, &entry->meta);
    kfree(entry);
    entry = next;
  }
}

void vfs_perm_reset(void) {
  vfs_perm_forget("");
}

static bool next_field(const char **cursor, char *out, uint32_t capacity) {
  const char *p = *cursor;
  uint32_t length = 0;
  while (*p && *p != ':' && *p != '\n' && *p != '\r') {
    if (length + 1 >= capacity)
      return false;
    out[length++] = *p++;
  }
  out[length] = '\0';
  *cursor = p;
  return true;
}

static bool skip_colon(const char **cursor) {
  if (**cursor != ':')
    return false;
  (*cursor)++;
  return true;
}

static bool parse_number(const char *text, uint32_t *value) {
  if (!*text)
    return false;
  uint64_t result = 0;
  for (; *text; text++) {
    if (*text < '0' || *text > '9')
      return false;
    result = result * 10 + (uint64_t)(*text - '0');
    if (result >= USER_ID_NONE)
      return false;
  }
  *value = (uint32_t)result;
  return true;
}

bool user_parse_line(const char *line, struct user_entry *out) {
  if (!line || !out || !*line || *line == '#')
    return false;
  const char *p = line;
  char password[8];
  char number[16];
  if (!next_field(&p, out->name, sizeof(out->name)) || !out->name[0])
    return false;
  if (!skip_colon(&p) || !next_field(&p, password, sizeof(password)))
    return false;
  if (!skip_colon(&p) || !next_field(&p, number, sizeof(number)) ||
      !parse_number(number, &out->uid))
    return false;
  if (!skip_colon(&p) || !next_field(&p, number, sizeof(number)) ||
      !parse_number(number, &out->gid))
    return false;
  if (!skip_colon(&p) || !next_field(&p, out->gecos, sizeof(out->gecos)))
    return false;
  if (!skip_colon(&p) || !next_field(&p, out->home, sizeof(out->home)))
    return false;
  if (!skip_colon(&p) || !next_field(&p, out->shell, sizeof(out->shell)))
    return false;
  return true;
}

static bool scan_users(const char *text, const char *name, uint32_t uid,
                       bool by_name, struct user_entry *out) {
  if (!text || !out)
    return false;
  const char *p = text;
  while (*p) {
    struct user_entry entry;
    if (user_parse_line(p, &entry) &&
        (by_name ? text_equal(entry.name, name) : entry.uid == uid)) {
      *out = entry;
      return true;
    }
    while (*p && *p != '\n')
      p++;
    if (*p == '\n')
      p++;
  }
  return false;
}

bool user_lookup_name(const char *text, const char *name,
                      struct user_entry *out) {
  return name && scan_users(text, name, 0, true, out);
}

bool user_lookup_uid(const char *text, uint32_t uid, struct user_entry *out) {
  return scan_users(text, 0, uid, false, out);
}

static bool put_text(char *out, uint32_t capacity, uint32_t *position,
                     const char *text) {
  uint32_t length = text_length(text);
  if (*position + length >= capacity)
    return false;
  for (uint32_t i = 0; i < length; i++)
    out[(*position)++] = text[i];
  out[*position] = '\0';
  return true;
}

static bool put_number(char *out, uint32_t capacity, uint32_t *position,
                       uint32_t value) {
  char digits[12];
  uint32_t count = 0;
  do {
    digits[count++] = (char)('0' + value % 10u);
    value /= 10u;
  } while (value);
  char text[12];
  for (uint32_t i = 0; i < count; i++)
    text[i] = digits[count - 1 - i];
  text[count] = '\0';
  return put_text(out, capacity, position, text);
}

int32_t user_format_line(const struct user_entry *entry, char *out,
                         uint32_t capacity) {
  if (!entry || !out || !capacity)
    return FS_ERROR_INVALID;
  uint32_t position = 0;
  out[0] = '\0';
  if (!put_text(out, capacity, &position, entry->name) ||
      !put_text(out, capacity, &position, ":x:") ||
      !put_number(out, capacity, &position, entry->uid) ||
      !put_text(out, capacity, &position, ":") ||
      !put_number(out, capacity, &position, entry->gid) ||
      !put_text(out, capacity, &position, ":") ||
      !put_text(out, capacity, &position, entry->gecos) ||
      !put_text(out, capacity, &position, ":") ||
      !put_text(out, capacity, &position, entry->home) ||
      !put_text(out, capacity, &position, ":") ||
      !put_text(out, capacity, &position, entry->shell) ||
      !put_text(out, capacity, &position, "\n"))
    return FS_ERROR_NO_SPACE;
  return (int32_t)position;
}
