/*
 * Copyright (c) 2026 Yuichi Nakamura (@yunkya2)
 *
 * The MIT License (MIT)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/****************************************************************************
 * Included Files
 ****************************************************************************/

/* MemoLink synthetic FAT32. No on-card FAT sectors are exposed to USB. */
#include "volume.h"
#include "debug_log.h"

#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <strings.h>

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void le16(uint8_t *p, uint16_t n)
{
  p[0] = n;
  p[1] = n >> 8;
}

static void le32(uint8_t *p, uint32_t n)
{
  le16(p, n);
  le16(p + 2, n >> 16);
}

static bool fail(ml_volume *v, const char *why)
{
  snprintf(v->error, sizeof(v->error), "%s", why);
  return false;
}

#ifndef MEMOLINK_NO_SD
static char *trim(char *s)
{
  while (*s && isspace((unsigned char)*s)) {
    ++s;
  }
  size_t n = strlen(s);
  while (n && isspace((unsigned char)s[n - 1])) {
    s[--n] = 0;
  }
  return s;
}

static bool normalize(const char *src, char out[ML_PATH_MAX])
{
  char tmp[ML_PATH_MAX];

  if (strlen(src) >= sizeof(tmp)) {
    return false;
  }

  strcpy(tmp, src);
  for (char *p = tmp; *p; p++) {
    if (*p == '\\') {
      *p = '/';
    }
  }

  out[0] = 0;
  if (tmp[0] != '/') {
    strcpy(out, "/X68000Z");
  }

  char *save = NULL;
  for (char *p = strtok_r(tmp, "/", &save); p; p = strtok_r(NULL, "/", &save)) {
    if (!strcmp(p, ".")) {
      continue;
    }
    if (!strcmp(p, "..")) {
      char *last = strrchr(out, '/');
      if (!last) {
        return false;
      }
      *last = 0;
      continue;
    }

    if (strchr(p, ':') || strlen(out) + strlen(p) + 2 > ML_PATH_MAX) {
      return false;
    }
    strcat(out, "/");
    strcat(out, p);
  }

  return out[0] != 0;
}

#endif

static int add_node(ml_volume *v, int parent, const char name[11],
                    uint8_t lowercase, int backend, uint32_t size)
{
  if (v->count == ML_NODE_MAX) {
    return -1;
  }
  ml_node *n = &v->nodes[v->count];
  memcpy(n->name, name, 11);
  n->lowercase = lowercase;
  n->parent = parent;
  n->backend = backend;
  n->size = size;
  return (int)v->count++;
}

#ifndef MEMOLINK_NO_SD
/* Resolve original SD paths without modifying the card's INI. */
static bool parse(ml_volume *v, const char *ini, size_t len,
                  const char *section_name, char paths[7][ML_PATH_MAX],
                  bool assigned[7], bool native)
{
  bool section = false, seen = false, seen_id[7] = {false};
  size_t pos = 0;
  while (pos < len) {
    size_t start = pos;
    while (pos < len && ini[pos] != '\n') {
      pos++;
    }
    size_t n = pos - start;
    if (pos < len) {
      pos++;
    }
    if (n >= ML_PATH_MAX + 32) {
      return fail(v, "INI line too long");
    }
    char line[ML_PATH_MAX + 32];
    memcpy(line, ini + start, n);
    line[n] = 0;
    char *s = trim(line);
    if (start == 0 && n >= 3 && !memcmp(s, "\xef\xbb\xbf", 3)) {
      s += 3;
    }
    if (!*s || *s == ';' || *s == '#') {
      continue;
    }
    if (*s == '[') {
      section = !strcasecmp(s, section_name);
      if (section && seen) {
        return fail(v, "Duplicate SCSI section");
      }
      seen |= section;
      continue;
    }
    if (!section) {
      continue;
    }
    char *eq = strchr(s, '=');
    if (!eq) {
      continue;
    }
    *eq = 0;
    char *key = trim(s), *val = trim(eq + 1);
    if (strncasecmp(key, "ID", 2)) {
      continue;
    }
    if (strlen(key) != 3 || key[2] < '0' || key[2] > '6') {
      return fail(v, "Invalid SCSI ID (only 0..6)");
    }
    unsigned id = key[2] - '0';
    if (seen_id[id]) {
      return fail(v, "Duplicate SCSI ID");
    }
    seen_id[id] = true;
    if (id == 6) {
      /* ID6 is always the remote image; replace whatever the card specifies. */
      continue;
    }
    if (native) {
      if (strlen(val) >= ML_PATH_MAX) {
        return fail(v, "SCSI value too long");
      }
      strcpy(paths[id], val);
      assigned[id] = val[0] != 0;
      continue;
    }
    size_t vn = strlen(val);
    if (val[0] == '"') {
      if (vn < 2 || val[vn - 1] != '"') {
        return fail(v, "Unclosed path quote");
      }
      val[vn - 1] = 0;
      val++;
    }
    if (!*val) {
      continue;
    }
    if (!normalize(val, paths[id])) {
      return fail(v, "Invalid HDS path");
    }
    assigned[id] = true;
  }
  return seen || fail(v, "Missing SCSI section");
}

#endif

static void dirent(uint8_t *e, const uint8_t name[11], uint32_t cl,
                   uint32_t size, bool dir)
{
  memset(e, 0, 32);
  memcpy(e, name, 11);
  e[11] = dir ? 0x10 : 0x20;
  le16(e + 20, cl >> 16);
  le16(e + 26, cl);
  le32(e + 28, size);
  le16(e + 16, 0x5c21);
  le16(e + 24, 0x5c21); /* 2026-01-01 */
}

#ifndef GIT_REPO_VERSION
#define GIT_REPO_VERSION "unknown"
#endif

/* Only the maintenance and information files need LFN entries. Image names stay 8.3. */
static const char *erase_name(int backend)
{
  return backend == ML_BACKEND_ERASE_CONFIG ? "erase_config.txt" :
         backend == ML_BACKEND_ERASE_ALL ? "erase_all.txt" :
         backend == ML_BACKEND_README ? "README.txt" :
         backend == ML_BACKEND_INDEX ? "index.html" : NULL;
}

static const char *erase_text(int backend)
{
  if (backend == ML_BACKEND_README) {
    return "[X68000 Z MemoLink]\r\n"
           "version: " GIT_REPO_VERSION "\r\n"
           "URL: " ML_PROJECT_URL "\r\n";
  }
  if (backend == ML_BACKEND_INDEX) {
    return "<html><head>"
           "<meta http-equiv=\"refresh\" content=\"0;URL='" ML_PROJECT_URL "'\"/>"
           "</head>"
           "<body>Redirecting to <a href='" ML_PROJECT_URL "'>X68000 Z MemoLink</a></body>"
           "</html>";
  }
  return backend == ML_BACKEND_ERASE_CONFIG ?
      "[erase_config.txt]\r\n"
      "このファイルを上書き保存すると、接続設定をすべて消去して再起動します。\r\n" :
      "[erase_all.txt]\r\n"
      "このファイルを上書き保存すると、Pico Wのフラッシュ全体を消去します。\r\n"
      "ファームウェアも消去され、USB書き込みモードに戻ります。\r\n"
      "再び使用するにはファームウェアを書き込んでください。\r\n";
}

static void long_entry(uint8_t *entry, const ml_node *node, const char *name,
                        unsigned ordinal, bool last)
{
  static const uint8_t offsets[] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
  uint8_t checksum = 0;
  size_t length = strlen(name);

  for (unsigned i = 0; i < 11; i++) {
    checksum = ((checksum >> 1) | (checksum << 7)) + (uint8_t)node->name[i];
  }
  entry[0] = ordinal | (last ? 0x40 : 0);
  entry[11] = 0x0f;
  entry[13] = checksum;
  for (unsigned i = 0; i < 13; i++) {
    size_t pos = (ordinal - 1) * 13 + i;
    le16(entry + offsets[i], pos < length ? (uint8_t)name[pos] :
                               pos == length ? 0 : 0xffff);
  }
}

static void directory(ml_volume *v, unsigned id, uint32_t sector, uint8_t *data)
{
  unsigned index = sector * 16;

  for (unsigned slot = 0; slot < 16; slot++, index++) {
    uint8_t *e = data + slot * 32;
    unsigned x = index;

    if (!id && x == 0) {
      dirent(e, (const uint8_t *)"X68KZREMOTE", 0, 0, false);
      e[11] = 0x08;
      continue;
    }
    if (!id) {
      x--;
    }

    if (id && x < 2) {
      uint8_t name[11];
      memset(name, ' ', 11);
      name[0] = '.';
      if (x) {
        name[1] = '.';
      }
      int target = x ? v->nodes[id].parent : (int)id;
      dirent(e, name, target ? v->nodes[target].first : 0, 0, true);
      continue;
    }
    if (id) {
      x -= 2;
    }

    for (unsigned j = 1; j < v->count; j++) {
      ml_node *n = &v->nodes[j];
      if (n->parent != (int)id) {
        continue;
      }

      const char *long_name = erase_name(n->backend);
      unsigned lfn = long_name ? (strlen(long_name) + 12) / 13 : 0;
      if (x > lfn) {
        x -= lfn + 1;
        continue;
      }
      if (x < lfn) {
        long_entry(e, n, long_name, lfn - x, x == 0);
        break;
      }
      dirent(e, (const uint8_t *)n->name, n->first,
             n->backend == -1 ? 0 : n->size, n->backend == -1);
      e[12] = n->lowercase;
      break;
    }
  }
}

static int node_for(ml_volume *v, uint32_t lba, uint32_t *sector)
{
  if (lba < ML_DATA_START) {
    return -1;
  }
  uint32_t cl = (lba - ML_DATA_START) / 64 + 2;
  for (unsigned i = 0; i < v->count; i++) {
    ml_node *n = &v->nodes[i];
    if (cl >= n->first && cl - n->first < n->clusters) {
      *sector = lba - ML_DATA_START - (n->first - 2) * 64;
      return (int)i;
    }
  }
  return -1;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

static bool ini_line(ml_volume *v, char *out, size_t capacity, size_t *length,
                     unsigned id, const char *value)
{
  size_t available = capacity - *length;
  int n = snprintf(out + *length, available, "ID%u=%s\r\n", id, value);
  if (n < 0 || (size_t)n >= available) {
    return fail(v, "Generated INI too large");
  }
  *length += n;
  return true;
}

#ifndef MEMOLINK_NO_SD
static bool native_extension(ml_volume *v, const char *path, char ext[4])
{
  const char *base = strrchr(path, '/');
  base = base ? base + 1 : path;
  const char *dot = strrchr(base, '.');
  ext[0] = 0;
  if (!dot) {
    return true;
  }
  size_t n = strlen(dot + 1);
  if (!n || n > 3) {
    return fail(v, "SCSI image extension must fit 8.3 names");
  }
  for (size_t i = 0; i < n; i++) {
    unsigned char c = dot[i + 1];
    if (!(isalnum(c) && c < 128)) {
      return fail(v, "SCSI image extension must be ASCII alphanumeric");
    }
    ext[i] = toupper(c);
  }
  ext[n] = 0;
  return true;
}

static bool image_node(ml_volume *v, int parent, unsigned id,
                       const char *extension, uint8_t lowercase,
                       int backend, uint32_t size)
{
  char name[12];
  int n = snprintf(name, sizeof(name), "SCSI%u", id);
  memset(name + n, ' ', 11 - n);
  memcpy(name + 8, extension, strlen(extension));
  return add_node(v, parent, name, lowercase, backend, size) >= 0;
}

#endif

bool ml_volume_init_pair_config_remote_id(ml_volume *v, const char *ini, size_t length,
                         const char *scsi_ini, size_t scsi_length,
                         ml_open_fn open, void *ctx, uint32_t config_size, unsigned remote_id)
{
  memset(v, 0, sizeof(*v));
  v->count = 1;
  v->nodes[0].backend = -1;
  if (length >= ML_INI_MAX || memchr(ini, 0, length) ||
      (scsi_ini && (scsi_length >= ML_INI_MAX ||
                    memchr(scsi_ini, 0, scsi_length)))) {
    return fail(v, "INI too large or contains NUL");
  }
  if (remote_id != 0 && remote_id != 6) {
    return fail(v, "Remote SCSI ID must be 0 or 6");
  }
#ifdef MEMOLINK_NO_SD
  (void)open;
  (void)ctx;
#else
  if (!parse(v, ini, length, "[pscsi]", v->paths, v->assigned, false)) {
    return false;
  }
  if (remote_id == 0 && v->assigned[0]) {
    return fail(v, "ID0 is already assigned to an SD image");
  }
#endif
  int x68dir = add_node(v, 0, "X68000Z    ", 0, -1, 0);
  int pdir = add_node(v, x68dir, "PIMAGE     ", 0x08, -1, 0);
  int sdir = add_node(v, x68dir, "SIMAGE     ", 0x08, -1, 0);
  int pnode = add_node(v, x68dir, "PSCSI   INI", 0x18, -2, 0);
  int snode = add_node(v, x68dir, "SCSI    INI", 0x18, -4, 0);
  if (add_node(v, 0, "LOG     TXT", 0x18, -5, ML_LOG_SIZE) < 0) {
    return fail(v, "Cannot allocate log.txt");
  }
  if (add_node(v, 0, "README  TXT", 0x18, ML_BACKEND_README,
               strlen(erase_text(ML_BACKEND_README))) < 0 ||
      add_node(v, 0, "INDEX   HTM", 0x18, ML_BACKEND_INDEX,
               strlen(erase_text(ML_BACKEND_INDEX))) < 0) {
    return fail(v, "Cannot allocate README.txt and index.html");
  }
  if (config_size) {
    v->config_node = add_node(v, 0, "CONFIG  TXT", 0x18, -6, config_size);
    if (v->config_node < 0) {
      return fail(v, "Cannot allocate config.txt");
    }
    v->config_size = config_size;
  }
  int erase_dir = add_node(v, 0, "ERASE      ", 0x08, -1, 0);
  if (erase_dir < 0 ||
      add_node(v, erase_dir, "ERASECFGTXT", 0x18, ML_BACKEND_ERASE_CONFIG,
               strlen(erase_text(ML_BACKEND_ERASE_CONFIG))) < 0 ||
      add_node(v, erase_dir, "ERASEALLTXT", 0x18, ML_BACKEND_ERASE_ALL,
               strlen(erase_text(ML_BACKEND_ERASE_ALL))) < 0) {
    return fail(v, "Cannot allocate erase files");
  }
  strcpy(v->ini, "[pscsi]\r\n");
  v->ini_size = strlen(v->ini);
  strcpy(v->scsi_ini, "[scsi]\r\n");
  v->scsi_ini_size = strlen(v->scsi_ini);
#ifndef MEMOLINK_NO_SD
  for (unsigned i = 0; i < 6; i++) {
    if (!v->assigned[i]) {
      continue;
    }
    uint32_t size;
    int handle = open(ctx, v->paths[i], &size);
    if (handle < 0 || !size || size % 512 || size > 0xfffffe00u) {
      return fail(v, "Cannot open valid SD HDS");
    }
    if (!image_node(v, pdir, i, "HDS", 0x18, handle, size)) {
      return fail(v, "Too many virtual files");
    }
    char path[40];
    snprintf(path, sizeof(path), "pimage/scsi%u.hds", i);
    if (!ini_line(v, v->ini, sizeof(v->ini), &v->ini_size, i, path)) {
      return false;
    }
    if (!scsi_ini) {
      if (!image_node(v, sdir, i, "HDS", 0x18, handle, size)) {
        return fail(v, "Too many virtual files");
      }
      snprintf(path, sizeof(path), "simage/scsi%u.hds", i);
      if (!ini_line(v, v->scsi_ini, sizeof(v->scsi_ini), &v->scsi_ini_size, i, path)) {
        return false;
      }
    }
  }
  if (scsi_ini) {
    char values[7][ML_PATH_MAX] = {{0}};
    bool assigned[7] = {false};
    if (!parse(v, scsi_ini, scsi_length, "[scsi]", values, assigned, true)) {
      return false;
    }
    if (remote_id == 0 && assigned[0]) {
      return fail(v, "ID0 is already assigned in scsi.ini");
    }
    for (unsigned i = 0; i < 6; i++) {
      if (!assigned[i]) {
        continue;
      }
      char path[ML_PATH_MAX], ext[4];
      char file_name[ML_PATH_MAX];
      strcpy(file_name, values[i]);
      char *file = file_name;
      size_t n = strlen(file);
      if (file[0] == '"') {
        if (n < 2 || file[n - 1] != '"') {
          return fail(v, "Unclosed native SCSI path quote");
        }
        file[n - 1] = 0;
        file++;
      }
      uint32_t size = 0;
      int handle = -2;
      if (file[0] != '[') {
        if (!normalize(file, path)) {
          return fail(v, "Invalid native SCSI path");
        }
        handle = open(ctx, path, &size);
      }
      if (handle == -2) {
        if (!ini_line(v, v->scsi_ini, sizeof(v->scsi_ini), &v->scsi_ini_size, i, values[i])) {
          return false;
        }
        continue;
      }
      if (handle < 0 || size > 0xfffffe00u ||
          !native_extension(v, path, ext)) {
        return fail(v, "Cannot open valid native SCSI image");
      }
      if (!image_node(v, sdir, i, ext, 0x08, handle, size)) {
        return fail(v, "Too many virtual files");
      }
      snprintf(path, sizeof(path), "simage/scsi%u%s%s", i,
               ext[0] ? "." : "", ext);
      if (!ini_line(v, v->scsi_ini, sizeof(v->scsi_ini), &v->scsi_ini_size, i, path)) {
        return false;
      }
    }
  }
#endif
  if (add_node(v, pdir, "SCSIRMT HDS", 0x18, -3, ML_REMOTE_SIZE) < 0 ||
      add_node(v, sdir, "SCSIRMT HDS", 0x18, -3, ML_REMOTE_SIZE) < 0 ||
      !ini_line(v, v->ini, sizeof(v->ini), &v->ini_size, remote_id, "pimage/scsirmt.hds") ||
      !ini_line(v, v->scsi_ini, sizeof(v->scsi_ini), &v->scsi_ini_size, remote_id, "simage/scsirmt.hds")) {
    return fail(v, "Cannot allocate remote images");
  }
  v->nodes[pnode].size = v->ini_size;
  v->nodes[snode].size = v->scsi_ini_size;
  v->remote_enabled = true;
  v->next_cluster = 2;
  for (unsigned i = 0; i < v->count; i++) {
    ml_node *n = &v->nodes[i];
    if (n->backend != -1 && !n->size) {
      n->first = 0;
      n->clusters = 0;
      continue;
    }
    n->first = v->next_cluster;
    n->clusters = n->backend == -1 ? 1 :
        (uint32_t)(((uint64_t)n->size + 32767) / 32768);
    v->next_cluster += n->clusters;
    if (v->next_cluster > 0x100000) {
      return fail(v, "Virtual volume full");
    }
  }
  return true;
}

bool ml_volume_init_pair_remote_id(ml_volume *v, const char *ini, size_t length,
                                   const char *scsi_ini, size_t scsi_length,
                                   ml_open_fn open, void *ctx, unsigned remote_id)
{
  return ml_volume_init_pair_config_remote_id(v, ini, length, scsi_ini,
                                               scsi_length, open, ctx, 0, remote_id);
}

bool ml_volume_init_config_remote_id(ml_volume *v, const char *ini, size_t length,
                                     ml_open_fn open, void *ctx,
                                     uint32_t config_size, unsigned remote_id)
{
  return ml_volume_init_pair_config_remote_id(v, ini, length, NULL, 0,
                                               open, ctx, config_size, remote_id);
}

bool ml_volume_init_config(ml_volume *v, const char *ini, size_t length,
                           ml_open_fn open, void *ctx, uint32_t config_size)
{
  return ml_volume_init_config_remote_id(v, ini, length, open, ctx, config_size, 6);
}

bool ml_volume_init_pair(ml_volume *v, const char *ini, size_t length,
                         const char *scsi_ini, size_t scsi_length,
                         ml_open_fn open, void *ctx)
{
  return ml_volume_init_pair_remote_id(v, ini, length, scsi_ini, scsi_length,
                                       open, ctx, 6);
}

bool ml_volume_init_remote_id(ml_volume *v, const char *ini, size_t length,
                              ml_open_fn open, void *ctx, unsigned remote_id)
{
  return ml_volume_init_pair_remote_id(v, ini, length, NULL, 0,
                                       open, ctx, remote_id);
}

bool ml_volume_init(ml_volume *v, const char *ini, size_t length,
                    ml_open_fn open, void *ctx)
{
  return ml_volume_init_pair(v, ini, length, NULL, 0, open, ctx);
}

bool ml_volume_add_x68000z_file(ml_volume *v, const char name[11],
                                uint8_t lowercase, int handle, uint32_t size)
{
  uint32_t clusters = (uint32_t)(((uint64_t)size + 32767) / 32768);
  if (handle < 0 || v->next_cluster + clusters > 0x100000) {
    return false;
  }

  int id = add_node(v, 1, name, lowercase, handle, size);
  if (id < 0) {
    return false;
  }

  ml_node *n = &v->nodes[id];
  n->first = size ? v->next_cluster : 0;
  n->clusters = size ? clusters : 0;
  v->next_cluster += n->clusters;
  return true;
}

int ml_volume_read(ml_volume *v, uint32_t lba, uint8_t data[512], ml_io_fn io,
                   void *ctx)
{
  memset(data, 0, 512);
  if (lba >= ML_SECTORS) {
    return -1;
  }
  if (lba == 0 || lba == 6) {
    memcpy(data, "\xeb\x58\x90MSWIN4.1", 11);
    le16(data + 11, 512);
    data[13] = 64;
    le16(data + 14, 32);
    data[16] = 2;
    data[21] = 0xf8;
    le16(data + 24, 63);
    le16(data + 26, 255);
    le32(data + 32, ML_SECTORS);
    le32(data + 36, ML_FAT_SECTORS);
    le32(data + 44, 2);
    le16(data + 48, 1);
    le16(data + 50, 6);
    data[64] = 0x80;
    data[66] = 0x29;
    le32(data + 67, 0x4d4c0001);
    memcpy(data + 71, "MEMOLINK   FAT32   ", 19);
    data[510] = 0x55;
    data[511] = 0xaa;
    return 0;
  }
  if (lba == 1 || lba == 7) {
    le32(data, 0x41615252);
    le32(data + 484, 0x61417272);
    le32(data + 488, 0x100000u - v->next_cluster);
    le32(data + 492, v->next_cluster);
    le32(data + 508, 0xaa550000);
    return 0;
  }
  if (lba < 32) {
    return 0;
  }
  if (lba < ML_DATA_START) {
    uint32_t start = ((lba - 32) % ML_FAT_SECTORS) * 128;
    for (unsigned i = 0; i < 128; i++) {
      uint32_t cl = start + i, val = 0;
      if (cl == 0) {
        val = 0x0ffffff8;
      } else if (cl == 1) {
        val = 0x0fffffff;
      } else {
        for (unsigned j = 0; j < v->count; j++) {
          ml_node *n = &v->nodes[j];
          if (cl >= n->first && cl - n->first < n->clusters) {
            val = cl + 1 == n->first + n->clusters ? 0x0fffffff : cl + 1;
            break;
          }
        }
      }
      le32(data + i * 4, val);
    }
    return 0;
  }
  uint32_t sector;
  int id = node_for(v, lba, &sector);
  if (id < 0) {
    return 0;
  }
  ml_node *n = &v->nodes[id];
  if (n->backend == -1) {
    directory(v, id, sector, data);
    return 0;
  }
  uint64_t off = (uint64_t)sector * 512;
  if (off >= n->size) {
    return 0;
  }
  if (erase_name(n->backend)) {
    size_t amount = n->size - off;
    if (amount > 512) {
      amount = 512;
    }
    memcpy(data, erase_text(n->backend) + off, amount);
    return 0;
  }
  if (n->backend == -2 || n->backend == -4) {
    size_t amount = n->size - off;
    if (amount > 512) {
      amount = 512;
    }
    const char *text = n->backend == -2 ? v->ini : v->scsi_ini;
    memcpy(data, text + off, amount);
    return 0;
  }
  return io(ctx, n->backend, sector, data, false);
}

int ml_volume_write(ml_volume *v, uint32_t lba, uint8_t data[512], ml_io_fn io,
                    void *ctx)
{
  if (lba >= ML_SECTORS) {
    return -1;
  }
  uint32_t sector;
  int id = node_for(v, lba, &sector);
  /* The host may overwrite image data, but cannot change the fixed layout. */
  if (id < 0) {
    return 0;
  }
  ml_node *n = &v->nodes[id];
  if (n->backend == -1) {
    if (v->config_node && n == &v->nodes[v->nodes[v->config_node].parent]) {
      for (unsigned i = 0; i < 16; i++) {
        const uint8_t *e = data + i * 32;
        if (!memcmp(e, v->nodes[v->config_node].name, 11) && !(e[11] & 0x10)) {
          v->config_size = e[28] | (e[29] << 8) | (e[30] << 16) |
                           ((uint32_t)e[31] << 24);
        }
      }
    }
    return 0;
  }
  if (n->backend == -2 || n->backend == -4 || n->backend == -5 ||
      n->backend == ML_BACKEND_README || n->backend == ML_BACKEND_INDEX) {
    return 0;
  }
  if (n->backend == -6) {
    return io(ctx, n->backend, sector, data, true);
  }
  if ((uint64_t)sector * 512 >= n->size) {
    return 0;
  }
  return io(ctx, n->backend, sector, data, true);
}
