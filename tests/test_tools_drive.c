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

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "x68kremote.h"
#include "config_store.h"
#include "remote_disk.h"
#include "tools_drive.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static struct ml_config cfg;
static unsigned smb_calls;
static bool has_zinetd;
static uint8_t output[ML_PAGE_DATA * ML_REMOTE_PAGES];

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void put16(void *p, unsigned n)
{
  uint8_t *b = p;

  b[0] = n >> 8;
  b[1] = n;
}

static void put32(void *p, uint32_t n)
{
  uint8_t *b = p;

  b[0] = n >> 24;
  b[1] = n >> 16;
  b[2] = n >> 8;
  b[3] = n;
}

static uint32_t get32(const void *p)
{
  const uint8_t *b = p;

  return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (unsigned)b[2] << 8 | b[3];
}

static int get16(const void *p)
{
  const uint8_t *b = p;

  return (int16_t)((unsigned)b[0] << 8 | b[1]);
}

static int dispatch(void *cmd, size_t size)
{
  ((uint8_t *)cmd)[0] = (((uint8_t *)cmd)[0] & 31) | (ml_remote_smb_units() << 5);
  memset(output, 0xa5, sizeof(output));
  return ml_remote_drive_service(cmd, size, output);
}

static void set_name(dos_namebuf *path, const char *name)
{
  const char *dot = strchr(name, '.');
  size_t n = dot ? (size_t)(dot - name) : strlen(name);

  memset(path, 0, sizeof(*path));
  memset(path->name1, ' ', sizeof(path->name1));
  memset(path->ext, ' ', sizeof(path->ext));
  memcpy(path->name1, name, n > 8 ? 8 : n);
  if (n > 8) {
    memcpy(path->name2, name + 8, n - 8);
  }
  if (dot) {
    memcpy(path->ext, dot + 1, strlen(dot + 1));
  }
}

static void reset_tools(void)
{
  struct cmd_init cmd = {0};

  assert(dispatch(&cmd, sizeof(cmd)) == 1 && !output[0]);
}

static void test_topology(void)
{
  for (unsigned count = 0; count <= 8; count++) {
    for (unsigned tools = 0; tools <= 1; tools++) {
      cfg.remote_units[0] = '0' + count;
      cfg.tools_drive[0] = '0' + tools;
      unsigned smb = count == 8 && tools ? 7 : count;

      assert(ml_config_units(&cfg) == count);
      assert(ml_remote_smb_units() == smb);
      assert(ml_remote_units() == smb + tools);
      for (unsigned unit = 0; unit < 8; unit++) {
        struct cmd_init cmd = {unit << 5};
        unsigned previous = smb_calls;

        assert(ml_remote_drive_service((uint8_t *)&cmd, sizeof(cmd), output) > 0);
        if (unit < smb) {
          assert(smb_calls == previous + 1);
        } else {
          assert(smb_calls == previous);
          assert((int8_t)output[0] == (tools && unit == smb ? 0 : _DOSE_ILGDRV));
        }
      }
    }
  }
  memset(&cfg, 0, sizeof(cfg));
  strcpy(cfg.remote[7], "share/hidden");
  strcpy(cfg.remote_units, "8");
  assert(ml_remote_smb_units() == 7);
  strcpy(cfg.tools_drive, "0");
  assert(ml_remote_smb_units() == 8 && !strcmp(cfg.remote[7], "share/hidden"));
  for (unsigned i = 0; i < ML_REMOTE_MAX; i++) {
    strcpy(cfg.remote[i], "share/auto");
  }
  cfg.remote_units[0] = 0;
  cfg.tools_drive[0] = 0;
  assert(ml_config_units(&cfg) == 8 && ml_remote_smb_units() == 7);
  strcpy(cfg.tools_drive, "0");
  assert(ml_remote_smb_units() == 8);
  memset(&cfg, 0, sizeof(cfg));
  assert(ml_remote_units() == 1);
}

static void test_search(void)
{
  struct cmd_files cmd = {.command = 7, .attr = 0x3f, .num = 1};
  struct cmd_nfiles next = {.command = 8, .num = 1};
  struct dos_filesinfo info;

  reset_tools();
  memset(cmd.path.name1, '?', 8);
  memset(cmd.path.ext, '?', 3);
  put32(&cmd.filep, 1);
  put32(&next.filep, 1);
  assert(dispatch(&cmd, sizeof(cmd)) == sizeof(struct res_files));
  assert(!output[0] && output[1] == 1);
  memcpy(&info, output + offsetof(struct res_files, file), sizeof(info));
  assert(info.atr == 8 && !strcmp(info.name, "MemoLinkZTools"));

  /* Interleave another search and check extension and long basename matching. */
  struct cmd_files other = {.command = 7, .attr = 0x20, .num = 10};

  put32(&other.filep, 2);
  set_name(&other.path, "zremotecli.x");
  assert(dispatch(&other, sizeof(other)) > 0 && !output[0] && output[1] == 1);
  memcpy(&info, output + offsetof(struct res_files, file), sizeof(info));
  assert(info.atr == 0x21 && !strcmp(info.name, "zremotecli.x"));
  assert(dispatch(&next, sizeof(next)) > 0 && !output[0]);
  memcpy(&info, output + offsetof(struct res_files, file), sizeof(info));
  assert(!strcmp(info.name, "zremotecli.x"));
  if (has_zinetd) {
    assert(dispatch(&next, sizeof(next)) > 0 && !output[0]);
    memcpy(&info, output + offsetof(struct res_files, file), sizeof(info));
    assert(!strcmp(info.name, "zinetd.x"));
  }
  assert(dispatch(&next, sizeof(next)) > 0 && (int8_t)output[0] == _DOSE_NOMORE);

  /* Repeated searches, including no matches, must not consume slots. */
  for (unsigned i = 0; i < 20; i++) {
    set_name(&other.path, "missing.x");
    put32(&other.filep, i + 10);
    assert(dispatch(&other, sizeof(other)) > 0 && (int8_t)output[0] == _DOSE_NOMORE);
  }
  cmd.num = CONFIG_NFILEINFO + 1;
  assert(dispatch(&cmd, sizeof(cmd)) > 0 && (int8_t)output[0] == _DOSE_ILGPARM);
  cmd.num = 1;
  cmd.path.path[0] = 'x';
  assert(dispatch(&cmd, sizeof(cmd)) > 0 && (int8_t)output[0] == _DOSE_NODIR);
}

static void test_read(const char *name, const char *filename, uint32_t fcb)
{
  FILE *file = fopen(filename, "rb");
  struct cmd_open open = {.command = 10};
  struct cmd_read read = {.command = 12};
  struct cmd_close close = {.command = 11};

  assert(file);
  assert(!fseek(file, 0, SEEK_END));
  long size = ftell(file);
  uint8_t *expected = malloc(size);

  assert(expected && size > 0 && !fseek(file, 0, SEEK_SET));
  assert(fread(expected, 1, size, file) == (size_t)size);
  fclose(file);
  set_name(&open.path, name);
  put32(&open.fcb, fcb);
  assert(dispatch(&open, sizeof(open)) == sizeof(struct res_open));
  assert(!output[0] && get32(output + offsetof(struct res_open, size)) == (unsigned long)size);
  put32(&read.fcb, fcb);
  for (unsigned pos = 0; pos < (unsigned long)size;) {
    unsigned n = (unsigned long)size - pos;

    if (n > 617) {
      n = 617;
    }
    put32(&read.pos, pos);
    put16(&read.len, n);
    assert(dispatch(&read, sizeof(read)) == 2 + (int)n);
    assert(get16(output) == (int)n && !memcmp(output + 2, expected + pos, n));
    pos += n;
  }
  put32(&read.pos, size - 1);
  put16(&read.len, CONFIG_DATASIZE);
  assert(dispatch(&read, sizeof(read)) == 3 && get16(output) == 1);
  assert(output[2] == expected[size - 1]);
  put32(&read.pos, UINT32_MAX);
  assert(dispatch(&read, sizeof(read)) == 2 && !get16(output));
  put32(&read.pos, size);
  assert(dispatch(&read, sizeof(read)) == 2 && !get16(output));
  put16(&read.len, CONFIG_DATASIZE + 1);
  assert(dispatch(&read, sizeof(read)) == 2 && get16(output) == _DOSE_ILGPARM);
  put32(&close.fcb, fcb);
  assert(dispatch(&close, sizeof(close)) == 1 && !output[0]);
  put16(&read.len, 1);
  assert(dispatch(&read, sizeof(read)) == 2 && get16(output) == _DOSE_BADF);
  free(expected);
}

static void test_readonly(void)
{
  struct cmd_open open = {.command = 10};
  struct cmd_filedate date = {.command = 15};
  struct cmd_chmod attr = {.command = 6};
  struct cmd_dskfre space = {.command = 16};
  struct cmd_write write = {.command = 13};
  struct cmd_rename rename = {.command = 4};
  struct cmd_create create = {.command = 9};
  struct cmd_dirop dir = {0};

  set_name(&open.path, "ZREMOTECLI.X");
  put32(&open.fcb, 42);
  assert(dispatch(&open, sizeof(open)) > 0 && !output[0]);
  put32(&date.fcb, 42);
  assert(dispatch(&date, sizeof(date)) == 4 && get16(output + 2) != -1);
  put16(&date.date, 1);
  assert(dispatch(&date, sizeof(date)) == 4 && get16(output) == _DOSE_RDONLY && get16(output + 2) == -1);
  for (unsigned mode = 1; mode <= 2; mode++) {
    open.mode = mode;
    assert(dispatch(&open, sizeof(open)) > 0 && (int8_t)output[0] == _DOSE_RDONLY);
  }
  attr.path = open.path;
  attr.attr = 0xff;
  assert(dispatch(&attr, sizeof(attr)) == 1 && output[0] == 0x21);
  attr.attr = 0;
  assert(dispatch(&attr, sizeof(attr)) == 1 && (int8_t)output[0] == _DOSE_RDONLY);
  assert(dispatch(&write, offsetof(struct cmd_write, data)) == 2 && get16(output) == _DOSE_RDONLY);
  assert(dispatch(&rename, sizeof(rename)) == 1 && (int8_t)output[0] == _DOSE_RDONLY);
  assert(dispatch(&create, sizeof(create)) == 1 && (int8_t)output[0] == _DOSE_RDONLY);
  for (unsigned op = 1; op <= 5; op++) {
    if (op == 4) {
      continue;
    }
    dir.command = op;
    assert(dispatch(&dir, sizeof(dir)) == 1);
    assert((int8_t)output[0] == (op == 1 ? 0 : _DOSE_RDONLY));
  }
  assert(dispatch(&space, sizeof(space)) == sizeof(struct res_dskfre));
  assert(!get32(output) && !get16(output + 4) && get16(output + 6) > 0);

  reset_tools();
  struct cmd_close close = {.command = 11};

  put32(&close.fcb, 42);
  assert(dispatch(&close, sizeof(close)) == 1 && (int8_t)output[0] == _DOSE_BADF);
  assert(ml_remote_drive_service(NULL, 0, output) == 1 && (int8_t)output[0] == _DOSE_ILGPARM);
  assert(dispatch(&open, 1) > 0 && (int8_t)output[0] == _DOSE_ILGPARM);
}

static void test_resource_limits(void)
{
  struct cmd_open open = {.command = 10};
  struct cmd_close close = {.command = 11};
  struct cmd_files search = {.command = 7, .attr = 0x3f, .num = 1};

  reset_tools();
  set_name(&open.path, "ZREMOTECLI.X");
  for (unsigned i = 0; i < 16; i++) {
    put32(&open.fcb, i);
    assert(dispatch(&open, sizeof(open)) > 0 && !output[0]);
  }
  put32(&open.fcb, 16);
  assert(dispatch(&open, sizeof(open)) > 0 && (int8_t)output[0] == _DOSE_MFILE);
  put32(&close.fcb, 0);
  assert(dispatch(&close, sizeof(close)) == 1 && !output[0]);
  assert(dispatch(&open, sizeof(open)) > 0 && !output[0]);

  memset(search.path.name1, '?', 8);
  memset(search.path.ext, '?', 3);
  for (unsigned i = 0; i < 8; i++) {
    put32(&search.filep, i);
    assert(dispatch(&search, sizeof(search)) > 0 && !output[0]);
  }
  put32(&search.filep, 8);
  assert(dispatch(&search, sizeof(search)) > 0 && (int8_t)output[0] == _DOSE_NOMEM);
  reset_tools();
  assert(dispatch(&search, sizeof(search)) > 0 && !output[0]);

  /* The resident driver initializes SMB unit zero at startup. */
  strcpy(cfg.remote_units, "1");
  struct cmd_init init = {0};
  unsigned previous = smb_calls;

  assert(ml_remote_drive_service((uint8_t *)&init, sizeof(init), output) > 0);
  assert(smb_calls == previous + 1);
  assert(dispatch(&close, sizeof(close)) == 1 && (int8_t)output[0] == _DOSE_BADF);
  memset(&cfg, 0, sizeof(cfg));
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

unsigned ml_remote_smb_units(void)
{
  return ml_config_smb_units(&cfg);
}

bool ml_remote_tools_enabled(void)
{
  return ml_config_tools_enabled(&cfg);
}

unsigned ml_remote_units(void)
{
  return ml_remote_smb_units() + ml_remote_tools_enabled();
}

int ml_remote_smb_service(uint8_t *in, size_t length, uint8_t *out)
{
  (void)in;
  (void)length;
  smb_calls++;
  out[0] = 0;
  return 1;
}

int main(int argc, char **argv)
{
  assert(argc == 1 || argc == 2);
  has_zinetd = argc == 2;
  test_topology();
  smb_calls = 0;
  test_search();
  test_read("zremotecli.x", "tools/zremotecli.x", 1);
  if (has_zinetd) {
    test_read("ZINETD.X", argv[1], 2);
  }
  test_readonly();
  assert(!smb_calls);
  test_resource_limits();
  puts("tools drive / offline routing / volume label / executable bytes / read only: PASS");
  return 0;
}
