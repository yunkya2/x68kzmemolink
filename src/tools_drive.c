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

#include <stdbool.h>
#include <string.h>
#include <ctype.h>

#include "config.h"
#include "x68kremote.h"
#include "tools_drive.h"

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

#define TOOLS_HANDLES 16
#define TOOLS_SEARCHES 8
#define TOOLS_LABEL "MemoLinkZTools"
#define TOOLS_DATE ((2026 - 1980) << 9 | 1 << 5 | 1)

struct tool_file {
  const char *name;
  const uint8_t *data;
  size_t size;
};

struct tool_handle {
  bool used;
  uint32_t fcb;
  unsigned file;
};

struct tool_search {
  bool used;
  uint32_t id;
  unsigned next;
  uint8_t attr;
  uint8_t pattern[21];
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

#include "tools_files.inc"

static struct tool_handle handles[TOOLS_HANDLES];
static struct tool_search searches[TOOLS_SEARCHES];

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static uint32_t get32(const void *p)
{
  const uint8_t *b = p;

  return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 |
         (uint32_t)b[2] << 8 | b[3];
}

static unsigned get16(const void *p)
{
  const uint8_t *b = p;

  return (unsigned)b[0] << 8 | b[1];
}

static void put16(void *p, unsigned value)
{
  uint8_t *b = p;

  b[0] = value >> 8;
  b[1] = value;
}

static void put32(void *p, uint32_t value)
{
  uint8_t *b = p;

  b[0] = value >> 24;
  b[1] = value >> 16;
  b[2] = value >> 8;
  b[3] = value;
}

static bool root_path(const dos_namebuf *name)
{
  for (unsigned i = 0; i < sizeof(name->path); i++) {
    uint8_t c = name->path[i];

    if (!c) {
      return true;
    }
    if (c != 9 && c != '/' && c != '\\') {
      return false;
    }
  }
  return false;
}

/* Human68k uses a split 18.3 name and expands '*' to '?'. A trailing
 * wildcard in name1 also covers name2, as in the imported SMB service.
 */
static void name_pattern(const dos_namebuf *name, uint8_t pattern[21], bool wild)
{
  memcpy(pattern, name->name1, 8);
  memcpy(pattern + 8, name->name2, 10);
  if (wild && name->name1[7] == '?' && !name->name2[0]) {
    memset(pattern + 8, '?', 10);
  }
  for (int i = 17; i >= 0 && (!pattern[i] || pattern[i] == ' '); i--) {
    pattern[i] = 0;
  }
  memcpy(pattern + 18, name->ext, 3);
  for (int i = 20; i >= 18 && (!pattern[i] || pattern[i] == ' '); i--) {
    pattern[i] = 0;
  }
  for (unsigned i = 0; i < 21; i++) {
    pattern[i] = toupper(pattern[i]);
  }
}

static bool matches(const uint8_t pattern[21], const char *name)
{
  uint8_t value[21] = {0};
  const char *dot = strrchr(name, '.');
  size_t base = dot ? (size_t)(dot - name) : strlen(name);

  if (base > 18) {
    return false;
  }
  memcpy(value, name, base);
  if (dot) {
    memcpy(value + 18, dot + 1, strlen(dot + 1));
  }
  for (unsigned i = 0; i < 21; i++) {
    if (pattern[i] != '?' && pattern[i] != toupper(value[i])) {
      return false;
    }
  }
  return true;
}

static struct tool_handle *find_handle(uint32_t fcb)
{
  for (unsigned i = 0; i < TOOLS_HANDLES; i++) {
    if (handles[i].used && handles[i].fcb == fcb) {
      return &handles[i];
    }
  }
  return NULL;
}

static struct tool_search *find_search(uint32_t id, bool create)
{
  struct tool_search *empty = NULL;

  for (unsigned i = 0; i < TOOLS_SEARCHES; i++) {
    if (searches[i].used && searches[i].id == id) {
      return &searches[i];
    }
    if (!searches[i].used && !empty) {
      empty = &searches[i];
    }
  }
  return create ? empty : NULL;
}

static void file_info(struct dos_filesinfo *info, const struct tool_file *file)
{
  memset(info, 0, sizeof(*info));
  info->atr = file ? 0x21 : 0x08;
  put16(&info->date, file ? TOOLS_DATE : 0);
  put32(&info->filelen, file ? file->size : 0);
  strcpy(info->name, file ? file->name : TOOLS_LABEL);
}

static int read_search(struct tool_search *search, unsigned count, uint8_t *out)
{
  struct res_files *res = (struct res_files *)out;

  memset(res, 0, sizeof(*res));
  if (!search || !count || count > CONFIG_NFILEINFO) {
    res->res = search ? _DOSE_ILGPARM : _DOSE_NOMORE;
    if (search) {
      search->used = false;
    }
    return sizeof(*res);
  }
  while (res->num < count && search->next <= sizeof(tool_files) / sizeof(tool_files[0])) {
    unsigned index = search->next++;

    if (!index) {
      if ((search->attr & 0x08) && matches(search->pattern, "MEMOLINKZTOOLS")) {
        struct dos_filesinfo info;

        file_info(&info, NULL);
        memcpy(out + offsetof(struct res_files, file) + res->num++ * sizeof(info), &info, sizeof(info));
      }
    } else {
      const struct tool_file *file = &tool_files[index - 1];

      if ((search->attr & 0x21) && matches(search->pattern, file->name)) {
        struct dos_filesinfo info;

        file_info(&info, file);
        memcpy(out + offsetof(struct res_files, file) + res->num++ * sizeof(info), &info, sizeof(info));
      }
    }
  }
  if (search->next > sizeof(tool_files) / sizeof(tool_files[0])) {
    search->used = false;
  }
  res->res = res->num ? 0 : _DOSE_NOMORE;
  return sizeof(*res);
}

static int open_file(struct cmd_open *cmd, uint8_t *out)
{
  struct res_open *res = (struct res_open *)out;
  struct tool_handle *handle = find_handle(get32(&cmd->fcb));
  uint8_t pattern[21];

  memset(res, 0, sizeof(*res));
  if (cmd->mode) {
    res->res = cmd->mode <= 2 ? _DOSE_RDONLY : _DOSE_ILGARG;
    return sizeof(*res);
  }
  if (!root_path(&cmd->path)) {
    res->res = _DOSE_NODIR;
    return sizeof(*res);
  }
  name_pattern(&cmd->path, pattern, false);
  for (unsigned i = 0; i < sizeof(tool_files) / sizeof(tool_files[0]); i++) {
    if (!matches(pattern, tool_files[i].name)) {
      continue;
    }
    if (!handle) {
      for (unsigned h = 0; h < TOOLS_HANDLES; h++) {
        if (!handles[h].used) {
          handle = &handles[h];
          break;
        }
      }
    }
    if (!handle) {
      res->res = _DOSE_MFILE;
      return sizeof(*res);
    }
    handle->used = true;
    handle->fcb = get32(&cmd->fcb);
    handle->file = i;
    put32(&res->size, tool_files[i].size);
    return sizeof(*res);
  }
  res->res = _DOSE_NOENT;
  return sizeof(*res);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_tools_drive_reset(void)
{
  memset(handles, 0, sizeof(handles));
  memset(searches, 0, sizeof(searches));
}

int ml_tools_drive_service(uint8_t *in, size_t length, uint8_t *out)
{
  if (!length) {
    out[0] = (uint8_t)_DOSE_ILGPARM;
    return 1;
  }

  unsigned op = in[0] & 31;
  size_t need;

  switch (op) {
  case 0:
  case 16:
    need = 1;
    break;
  case 1:
  case 2:
  case 3:
  case 5:
    need = sizeof(struct cmd_dirop);
    break;
  case 4:
    need = sizeof(struct cmd_rename);
    break;
  case 6:
    need = sizeof(struct cmd_chmod);
    break;
  case 7:
    need = sizeof(struct cmd_files);
    break;
  case 8:
    need = sizeof(struct cmd_nfiles);
    break;
  case 9:
    need = sizeof(struct cmd_create);
    break;
  case 10:
    need = sizeof(struct cmd_open);
    break;
  case 11:
    need = sizeof(struct cmd_close);
    break;
  case 12:
    need = sizeof(struct cmd_read);
    break;
  case 13:
    need = offsetof(struct cmd_write, data);
    break;
  case 15:
    need = sizeof(struct cmd_filedate);
    break;
  default:
    out[0] = (uint8_t)_DOSE_ILGFNC;
    return 1;
  }
  if (length < need) {
    out[0] = (uint8_t)_DOSE_ILGPARM;
    return 1;
  }

  out[0] = 0;
  switch (op) {
  case 0:
    ml_tools_drive_reset();
    return 1;
  case 1: {
    struct cmd_dirop *cmd = (struct cmd_dirop *)in;

    out[0] = root_path(&cmd->path) ? 0 : (uint8_t)_DOSE_NODIR;
    return 1;
  }
  case 2:
  case 3:
  case 4:
  case 5:
  case 9:
    out[0] = (uint8_t)_DOSE_RDONLY;
    return 1;
  case 6: {
    struct cmd_chmod *cmd = (struct cmd_chmod *)in;
    uint8_t pattern[21];

    if (cmd->attr != 0xff) {
      out[0] = (uint8_t)_DOSE_RDONLY;
      return 1;
    }
    name_pattern(&cmd->path, pattern, false);
    out[0] = (uint8_t)_DOSE_NOENT;
    if (root_path(&cmd->path)) {
      for (unsigned i = 0; i < sizeof(tool_files) / sizeof(tool_files[0]); i++) {
        if (matches(pattern, tool_files[i].name)) {
          out[0] = 0x21;
          break;
        }
      }
    }
    return 1;
  }
  case 7: {
    struct cmd_files *cmd = (struct cmd_files *)in;
    struct tool_search *search = find_search(get32(&cmd->filep), true);

    if (!root_path(&cmd->path) || !search) {
      memset(out, 0, sizeof(struct res_files));
      out[0] = (uint8_t)(search ? _DOSE_NODIR : _DOSE_NOMEM);
      return sizeof(struct res_files);
    }
    search->used = true;
    search->id = get32(&cmd->filep);
    search->next = 0;
    search->attr = cmd->attr;
    name_pattern(&cmd->path, search->pattern, true);
    return read_search(search, cmd->num, out);
  }
  case 8: {
    struct cmd_nfiles *cmd = (struct cmd_nfiles *)in;

    return read_search(find_search(get32(&cmd->filep), false), cmd->num, out);
  }
  case 10:
    return open_file((struct cmd_open *)in, out);
  case 11: {
    struct cmd_close *cmd = (struct cmd_close *)in;
    struct tool_handle *handle = find_handle(get32(&cmd->fcb));

    if (handle) {
      handle->used = false;
    } else {
      out[0] = (uint8_t)_DOSE_BADF;
    }
    return 1;
  }
  case 12: {
    struct cmd_read *cmd = (struct cmd_read *)in;
    struct tool_handle *handle = find_handle(get32(&cmd->fcb));
    struct res_read *res = (struct res_read *)out;
    unsigned count = get16(&cmd->len);
    uint32_t pos = get32(&cmd->pos);

    if (!handle || count > CONFIG_DATASIZE) {
      put16(&res->len, handle ? _DOSE_ILGPARM : _DOSE_BADF);
      return sizeof(res->len);
    }
    const struct tool_file *file = &tool_files[handle->file];
    size_t available = pos < file->size ? file->size - pos : 0;

    if (count > available) {
      count = available;
    }
    put16(&res->len, count);
    if (count) {
      memcpy(res->data, file->data + pos, count);
    }
    return sizeof(res->len) + count;
  }
  case 13:
    put16(out, _DOSE_RDONLY);
    return sizeof(struct res_write);
  case 15: {
    struct cmd_filedate *cmd = (struct cmd_filedate *)in;
    struct res_filedate *res = (struct res_filedate *)out;
    bool exists = find_handle(get32(&cmd->fcb)) != NULL;
    bool write = get16(&cmd->date) || get16(&cmd->time);

    put16(&res->date, !exists || write ? 0xffff : TOOLS_DATE);
    put16(&res->time, !exists ? _DOSE_BADF : write ? _DOSE_RDONLY : 0);
    return sizeof(*res);
  }
  case 16: {
    struct res_dskfre *res = (struct res_dskfre *)out;
    size_t bytes = 0;

    for (unsigned i = 0; i < sizeof(tool_files) / sizeof(tool_files[0]); i++) {
      bytes += (tool_files[i].size + 511) / 512 * 512;
    }
    memset(res, 0, sizeof(*res));
    put16(&res->totalclu, (bytes + 511) / 512);
    put16(&res->clusect, 1);
    put16(&res->sectsize, 512);
    return sizeof(*res);
  }
  }
  return 1;
}
