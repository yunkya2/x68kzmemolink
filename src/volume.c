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

/* Resolve original SD paths without modifying the card's INI. */
static bool parse(ml_volume *v, const char *ini, size_t len)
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
      section = !strcasecmp(s, "[pscsi]");
      if (section && seen) {
        return fail(v, "Duplicate [pscsi] section");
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
    if (!normalize(val, v->paths[id])) {
      return fail(v, "Invalid HDS path");
    }
    v->assigned[id] = true;
  }
  return seen || fail(v, "Missing [pscsi] section");
}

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

      if (x) {
        x--;
        continue;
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

bool ml_volume_init_remote_id(ml_volume *v, const char *ini, size_t length,
                              ml_open_fn open, void *ctx, unsigned remote_id)
{
  memset(v, 0, sizeof(*v));
  v->count = 1;
  v->nodes[0].backend = -1;
  v->nodes[0].parent = 0;
  if (length >= ML_INI_MAX || memchr(ini, 0, length)) {
    return fail(v, "INI too large or contains NUL");
  }
  if (remote_id != 0 && remote_id != 6) {
    return fail(v, "Remote SCSI ID must be 0 or 6");
  }
  if (!parse(v, ini, length)) {
    return false;
  }
  if (remote_id == 0 && v->assigned[0]) {
    return fail(v, "ID0 is already assigned to an SD image");
  }
  int x68dir = add_node(v, 0, "X68000Z    ", 0, -1, 0);
  int image_dir = add_node(v, x68dir, "IMAGE      ", 0x08, -1, 0);
  int ini_node = add_node(v, x68dir, "PSCSI   INI", 0x18, -2, 0);
  char mappings[256];
  size_t used = 0;
  for (unsigned i = 0; i < 7; i++) {
    if (i < 6 && !v->assigned[i]) {
      continue;
    }
    uint32_t size = ML_REMOTE_SIZE;
    int handle = -3;
    if (i < 6) {
      handle = open(ctx, v->paths[i], &size);
      if (handle < 0) {
        return fail(v, "Cannot open HDS (see UART path)");
      }
      if (!size || size % 512 || size > 0xfffffe00u) {
        return fail(v, "HDS size must be nonzero, aligned and <4GiB");
      }
    }
    char name[12];
    if (i == 6) {
      memcpy(name, "SCSIRMT HDS", 12);
    } else {
      snprintf(name, sizeof(name), "SCSI%u   HDS", i);
    }
    if (add_node(v, image_dir, name, 0x18, handle, size) < 0) {
      return fail(v, "Too many virtual files");
    }
    if (i == 6) {
      used += snprintf(mappings + used, sizeof(mappings) - used,
                       "ID%u=image/scsirmt.hds\r\n", remote_id);
    } else {
      used += snprintf(mappings + used, sizeof(mappings) - used,
                       "ID%u=image/scsi%u.hds\r\n", i, i);
    }
  }

  /* Preserve other sections and settings; replace only the SCSI mappings. */
  size_t pos = 0, out = 0;
  bool section = false, inserted = false;
  while (pos < length) {
    size_t start = pos;
    while (pos < length && ini[pos] != '\n') {
      pos++;
    }
    if (pos < length) {
      pos++;
    }
    char line[ML_PATH_MAX + 32];
    size_t n = pos - start;
    if (n >= sizeof(line)) {
      return fail(v, "INI line too long");
    }
    memcpy(line, ini + start, n);
    line[n] = 0;
    char *text = trim(line);
    if (start == 0 && n >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) {
      text += 3;
    }
    if (*text == '[') {
      if (section && !inserted) {
        if (out + used + 2 >= sizeof(v->ini)) {
          return fail(v, "Merged INI too large");
        }
        memcpy(v->ini + out, "\r\n", 2);
        out += 2;
        memcpy(v->ini + out, mappings, used);
        out += used;
        inserted = true;
      }
      section = !strcasecmp(text, "[pscsi]");
    }
    char *eq = strchr(text, '=');
    if (section && eq && !strncasecmp(text, "ID", 2)) {
      *eq = 0;
      char *key = trim(text);
      if (strlen(key) == 3 && key[2] >= '0' && key[2] <= '6') {
        continue;
      }
    }
    if (out + n >= sizeof(v->ini)) {
      return fail(v, "Merged INI too large");
    }
    memcpy(v->ini + out, ini + start, n);
    out += n;
  }
  if (!inserted) {
    if (out + used + 2 >= sizeof(v->ini)) {
      return fail(v, "Merged INI too large");
    }
    memcpy(v->ini + out, "\r\n", 2);
    out += 2;
    memcpy(v->ini + out, mappings, used);
    out += used;
  }
  v->ini_size = out;
  v->nodes[ini_node].size = out;
  v->remote_enabled = true;
  v->next_cluster = 2;
  for (unsigned i = 0; i < v->count; i++) {
    ml_node *n = &v->nodes[i];
    n->first = v->next_cluster;
    n->clusters =
        n->backend == -1 ? 1 : (uint32_t)(((uint64_t)n->size + 32767) / 32768);
    v->next_cluster += n->clusters;
    if (v->next_cluster > 0x100000) {
      return fail(v, "Virtual volume full");
    }
  }
  return true;
}

bool ml_volume_init(ml_volume *v, const char *ini, size_t length,
                    ml_open_fn open, void *ctx)
{
  return ml_volume_init_remote_id(v, ini, length, open, ctx, 6);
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
  if (n->backend == -2) {
    size_t amount = n->size - off;
    if (amount > 512) {
      amount = 512;
    }
    memcpy(data, v->ini + off, amount);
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
    return 0;
  }
  if (n->backend == -2) {
    return 0;
  }
  if ((uint64_t)sector * 512 >= n->size) {
    return 0;
  }
  return io(ctx, n->backend, sector, data, true);
}
