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

#include "volume.h"
#include "debug_log.h"
#include "remote_disk.h"
#include "service.h"
#include "config_file.h"
#include "vd_command.h"
#include "vd_scsi.h"
#include "ff.h"
#include "diskio.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/****************************************************************************
 * Private Data
 ****************************************************************************/

static ml_volume volume;
static char paths[ML_IMAGE_MAX][ML_PATH_MAX];
static unsigned opens, writes, dispatches;
static int write_result;
static uint32_t last_sector;
static int last_backend;
static bool tools_enabled;
static struct ml_config test_config;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

const struct ml_config *ml_config_get(void)
{
  return &test_config;
}

static int open_image(void *ctx, const char *path, uint32_t *size)
{
  (void)ctx;
  *size = strstr(path, "LARGE") ? 0xfffffe00u : 0x10200;
  if (strstr(path, "missing")) {
    return -2;
  }
  if (strstr(path, "unreadable")) {
    return -1;
  }
  if (strstr(path, "empty")) {
    *size = 0;
  }
  if (strstr(path, "tiny")) {
    *size = 17;
  }
  for (unsigned i = 0; i < opens; i++) {
    if (!strcmp(path, paths[i])) {
      return i;
    }
  }
  assert(opens < ML_IMAGE_MAX);
  strcpy(paths[opens], path);
  return opens++;
}

static int backend(void *ctx, int id, uint32_t sector, uint8_t *data,
                   bool write)
{
  (void)ctx;
  last_sector = sector;
  last_backend = id;
  if (write) {
    writes++;
    return write_result;
  }
  if (id == -5) {
    ml_log_read(sector, data);
    return 0;
  }
  memset(data, (uint8_t)(sector + id), 512);
  return 0;
}

static bool setup(const char *ini)
{
  opens = 0;
  return ml_volume_init(&volume, ini, strlen(ini), open_image, NULL);
}

static int dispatch(uint8_t service, uint8_t *in, size_t n, uint8_t *out)
{
  assert(service == 1);
  assert(n >= 496);
  dispatches++;
  unsigned count = in[0];
  assert(count && count <= 32);
  for (unsigned i = 0; i < count; i++) {
    memset(out + 496 * i, i, 496);
  }
  return count * 496;
}

static void set_rlba(uint8_t req[512], uint32_t rlba)
{
  req[8] = rlba >> 24;
  req[9] = rlba >> 16;
  req[10] = rlba >> 8;
  req[11] = rlba;
}

unsigned ml_remote_units(void)
{
  return 2 + tools_enabled;
}

unsigned ml_remote_smb_units(void)
{
  return 2;
}

bool ml_remote_tools_enabled(void)
{
  return tools_enabled;
}


static bool g_time_valid;
static time_t g_time;

bool ml_remote_time(time_t *local)
{
  *local = g_time;
  return g_time_valid;
}

static int g_set_item, g_reboots, g_net_resets;
static char g_set_value[VD_CFG_VALUE_MAX];

void ml_net_reset(void)
{
  g_net_resets++;
}

unsigned ml_remote_phase(void)
{
  return VD_PHASE_CONFIGURED;
}

unsigned ml_remote_state(void)
{
  return VD_NET_READY;
}

int ml_network_wifi_scan(struct res_wifi_scan *res)
{
  memset(res, 0, sizeof(*res));
  strcpy(res->ap[0].ssid, "ap0");
  res->n_items = 1;
  return VDERR_OK;
}

int ml_network_smb_enum(struct res_smb_enum *res)
{
  memset(res, 0, sizeof(*res));
  return VDERR_ENET;
}

int ml_network_smb_list(const struct cmd_smb_list *cmd, struct res_smb_list *res)
{
  memset(res, 0, sizeof(*res));
  if (!strcmp(cmd->share, "share") && !strcmp(cmd->path, "dir/")) {
    memcpy(res->list, "sub/\0", 5);
    return VDERR_OK;
  }
  return VDERR_EINVAL;
}

int ml_network_mount(struct cmd_setconfig *cmd)
{
  g_set_item = cmd->item;
  strcpy(g_set_value, cmd->value);
  return VDERR_ENET;
}

int ml_network_apply(unsigned group)
{
  g_set_item = group;
  return VDERR_OK;
}

int ml_config_set_item(uint8_t id, const char *value)
{
  g_set_item = id;
  strcpy(g_set_value, value);
  return VDERR_OK;
}

int ml_config_get_item(uint8_t id, int source, char *value)
{
  snprintf(value, VD_CFG_VALUE_MAX, "item%u/%d", id, source);
  return VDERR_OK;
}

bool ml_config_pending(void)
{
  return true;
}

bool ml_config_in_flash(void)
{
  return false;
}

int ml_config_flash_clear(void)
{
  return VDERR_OK;
}

void ml_config_reboot(void)
{
  g_reboots++;
}

void ml_remote_human_read(uint32_t sector, uint8_t data[512], bool boot_wait)
{
  (void)boot_wait;
  memset(data, (uint8_t)sector, 512);
}

static int remote_service(uint8_t *in, size_t n, uint8_t *out)
{
  (void)n;
  out[0] = in[0] + 1;
  return 1;
}

static void test_service(void)
{
  uint8_t in[16] = {CMD_GETINFO}, out[64];
  struct res_getinfo *r = (struct res_getinfo *)out;

  ml_service_init();
  assert(ml_service_bitmap() == 1);
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) ==
         sizeof(*r));
  assert(r->services == 1 && r->unit == 2);
  assert(r->version == PROTO_VERSION && !memcmp(&r->magic, "MLZ2", 4));
  assert(!(r->flags & GETINFO_FLAG_ZUSB));
  assert(r->flags & GETINFO_FLAG_NO_TIMESYNC);
  assert(ml_service_dispatch_zusb(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(*r));
  assert(r->flags & GETINFO_FLAG_ZUSB);
  assert(g_net_resets == 0);
  test_config.timesync[0] = '1';
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(*r));
  assert(!(r->flags & GETINFO_FLAG_NO_TIMESYNC));
  /* The time is reported only if it has been obtained (year is big endian) */
  assert(r->year == 0);
  assert(!setenv("TZ", "UTC0", 1));
  tzset();
  g_time_valid = true;
  g_time = 1794545205;   /* 2026-11-13 04:46:45 UTC */
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(*r));
  assert(out[0] == 0x07 && out[1] == 0xea && r->mon == 11 && r->day == 13 &&
         r->hour == 4 && r->min == 46 && r->sec == 45);
  assert(!setenv("TZ", "JST-9", 1));
  tzset();
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(*r));
  assert(r->day == 13 && r->hour == 13 && r->min == 46 && r->sec == 45);
  g_time = 1794583800; /* 2026-11-13 15:30 UTC becomes the next day in Japan. */
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(*r));
  assert(r->day == 14 && r->hour == 0 && r->min == 30);
  assert(!setenv("TZ", "UTC0", 1));
  tzset();
  g_time_valid = false;
  /* Unregistered and out-of-range services are refused. */
  assert(ml_service_dispatch(VD_SERVICE_REMOTE, in, 1, out) == 1);
  assert(ml_service_dispatch(VD_SERVICE_MAX, in, 1, out) == 1);
  /* IDs 0 to 7 can be registered once, at startup. */
  assert(ml_service_register(VD_SERVICE_SYSTEM, remote_service) < 0);
  assert(ml_service_register(VD_SERVICE_MAX, remote_service) < 0);
  assert(!ml_service_register(VD_SERVICE_REMOTE, remote_service));
  assert(!ml_service_register(VD_SERVICE_MAX - 1, remote_service));
  assert(ml_service_register(VD_SERVICE_REMOTE, remote_service) < 0);
  in[0] = 5;
  assert(ml_service_dispatch(VD_SERVICE_REMOTE, in, 1, out) == 1 &&
         out[0] == 6);
  in[0] = CMD_GETINFO;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) ==
         sizeof(*r));
  assert(r->services == 0x83);
}

static void test_config_commands(void)
{
  uint8_t in[sizeof(struct cmd_setconfig)] = {0}, out[sizeof(struct res_getconfig)];
  struct cmd_setconfig *s = (struct cmd_setconfig *)in;
  struct cmd_getconfig *g = (struct cmd_getconfig *)in;
  struct res_getconfig *gr = (struct res_getconfig *)out;
  struct res_getstatus *st = (struct res_getstatus *)out;

  /* A request shorter than its structure is refused as an illegal function */
  in[0] = CMD_SETCONFIG;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 2, out) == 1);

  /* An unterminated value is cut to fit */
  s->command = CMD_SETCONFIG;
  s->item = VD_CFG_SMB_SERVER;
  memset(s->value, 'a', sizeof(s->value));
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, sizeof(*s), out) == 2);
  assert(out[0] == VDERR_OK && g_set_item == VD_CFG_SMB_SERVER &&
         strlen(g_set_value) == VD_CFG_VALUE_MAX - 1);

  memset(in, 0, sizeof(in));
  g->command = CMD_GETCONFIG;
  g->item = VD_CFG_REMOTE0;
  g->source = VD_CFG_RUNNING;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, sizeof(*g), out) == sizeof(*gr));
  assert(gr->status == VDERR_OK && !strcmp(gr->value, "item16/1"));

  in[0] = CMD_GETSTATUS;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(*st));
  assert(st->net == VD_NET_READY && st->units == 2 && st->flags == (VD_STAT_PENDING | (VD_PHASE_CONFIGURED << VD_STAT_PHASE_SHIFT)));

  tools_enabled = true;
  in[0] = CMD_GETSTATUS;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(*st));
  assert(st->units == 2 && (st->flags & VD_STAT_TOOLS));
  in[0] = CMD_GETINFO;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == sizeof(struct res_getinfo));
  assert(((struct res_getinfo *)out)->unit == 3);
  tools_enabled = false;

  {
    uint8_t big[sizeof(struct res_smb_enum)];

    in[0] = CMD_WIFI_SCAN;
    assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, big) ==
           sizeof(struct res_wifi_scan));
    assert(((struct res_wifi_scan *)big)->n_items == 1);
    in[0] = CMD_SMB_ENUM;
    assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, big) ==
           sizeof(struct res_smb_enum));
    assert(((struct res_smb_enum *)big)->status == VDERR_ENET);

    struct cmd_smb_list list = {CMD_SMB_LIST, "share", "dir/"};
    struct res_smb_list *lr = (struct res_smb_list *)big;
    uint8_t lin[sizeof(list)];

    memcpy(lin, &list, sizeof(list));
    assert(ml_service_dispatch(VD_SERVICE_SYSTEM, lin, sizeof(list), big) ==
           sizeof(*lr));
    assert(lr->status == VDERR_OK && !strcmp(lr->list, "sub/"));
    uint8_t padded_list[512 - 16] = {0};
    memcpy(padded_list, &list, sizeof(list));
    assert(ml_service_dispatch(VD_SERVICE_SYSTEM, padded_list, sizeof(padded_list), big) ==
           sizeof(*lr));
    assert(lr->status == VDERR_OK && !strcmp(lr->list, "sub/"));
    assert(ml_service_dispatch_zusb(VD_SERVICE_SYSTEM, padded_list, sizeof(padded_list), big) == 1);
    memset(((struct cmd_smb_list *)lin)->path, 'a', sizeof(list.path));
    assert(ml_service_dispatch(VD_SERVICE_SYSTEM, lin, sizeof(list), big) == 1);
    assert(ml_service_dispatch(VD_SERVICE_SYSTEM, lin, 5, big) == 1);
  }

  s->command = CMD_SETRMTDRV;
  s->item = 1;
  strcpy(s->value, "share/new");
  assert(ml_service_dispatch(0, (uint8_t *)s, sizeof(*s), out) == 2);
  assert((int8_t)out[0] == VDERR_ENET && g_set_item == 1 &&
         !strcmp(g_set_value, "share/new"));
  uint8_t padded_mount[512 - 16] = {0};
  memcpy(padded_mount, s, sizeof(*s));
  assert(ml_service_dispatch(0, padded_mount, sizeof(padded_mount), out) == 2);
  assert((int8_t)out[0] == VDERR_ENET && g_set_item == 1 &&
         !strcmp(g_set_value, "share/new"));
  assert(ml_service_dispatch_zusb(0, padded_mount, sizeof(padded_mount), out) == 1);
  memset(s->value, 'x', sizeof(s->value));
  assert(ml_service_dispatch(0, (uint8_t *)s, sizeof(*s), out) == 1);
  in[0] = CMD_APPLYCONFIG;
  in[1] = VD_APPLY_TIME;
  assert(ml_service_dispatch(0, in, 2, out) == 2 && out[0] == VDERR_OK);
  assert(g_set_item == VD_APPLY_TIME);
  uint8_t padded_apply[512 - 16] = {CMD_APPLYCONFIG, VD_APPLY_SMB};
  assert(ml_service_dispatch(0, padded_apply, sizeof(padded_apply), out) == 2);
  assert(out[0] == VDERR_OK && g_set_item == VD_APPLY_SMB);
  assert(ml_service_dispatch_zusb(0, padded_apply, sizeof(padded_apply), out) == 1);
  assert(ml_service_dispatch(0, padded_apply, 1, out) == 1);
  in[1] = 0;
  assert(ml_service_dispatch(0, in, 2, out) == 1);

  in[0] = CMD_FLASHCLEAR;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == 2 && out[0] == VDERR_OK);
  in[0] = CMD_REBOOT;
  assert(ml_service_dispatch(VD_SERVICE_SYSTEM, in, 1, out) == 2 && g_reboots == 1);
}

static void test_transport(void)
{
  uint8_t req[512] = {0}, data[512];
  memcpy(req, "X68Z", 4);
  req[4] = 1;
  set_rlba(req, 0x3fffe0);
  req[14] = 1;
  req[16] = 24;
  assert(!ml_remote_write(0x20, req, dispatch));
  assert(dispatches == 1);
  /* The held response is returned for any LBA; the page is the low 5 bits. */
  for (unsigned page = 0; page < 24; page++) {
    for (uint32_t base = 0x3fffe0; base >= 0x3fffa0; base -= 0x20) {
      assert(!ml_remote_read(base + page, data, 1));
      assert(!memcmp(data, req, 12));
      assert(data[12] == page && data[13] == 23 && data[16] == page);
    }
  }
  /* Pages beyond the response are invalid. */
  assert(!ml_remote_read(0x3fffe0 + 24, data, 1));
  assert(data[12] == 255);
  /* A replayed request is not executed twice. */
  assert(!ml_remote_write(0x20, req, dispatch));
  assert(dispatches == 1);
  /* Bad page numbers and unaligned rlba are rejected. */
  set_rlba(req, 0x3fffc0);
  req[12] = 32;
  req[13] = 32;
  assert(ml_remote_write(0x20, req, dispatch) < 0);
  req[12] = 1;
  req[13] = 1;
  assert(ml_remote_write(0x20, req, dispatch) < 0);
  req[12] = 0;
  set_rlba(req, 0x3fffc1);
  assert(ml_remote_write(0x20, req, dispatch) < 0);
  set_rlba(req, 0x3fffc0);
  assert(!ml_remote_write(0x20, req, dispatch));
  req[12] = 1;
  assert(!ml_remote_write(0x20, req, dispatch));
  assert(dispatches == 2);
  /* A new request replaces the held response. */
  set_rlba(req, 0x3fffa0);
  req[12] = 0;
  req[13] = 0;
  req[16] = 31;
  assert(!ml_remote_write(0x20, req, dispatch));
  assert(!ml_remote_read(0x3fffa0, data, 1));
  assert(!memcmp(data, req, 12) && data[12] == 0);
  assert(!ml_remote_read(0x3fffc0, data, 1));
  assert(!memcmp(data, req, 12));
  /* The ID keeps counting beyond the LBA window; the read LBA is unrelated. */
  set_rlba(req, 0x12345660);
  assert(!ml_remote_write(0x20, req, dispatch));
  assert(!ml_remote_read(2, data, 1));
  assert(data[0] == 0x60); /* bra.w of the boot loader */
  assert(!ml_remote_read(0x40, data, 1) && data[0] == 0 && data[511] == 0);
  assert(!ml_remote_read(0x41, data, 1) && data[0] == 1);
  assert(!ml_remote_read(0xff, data, 1) && data[0] == 0xbf);
  assert(!ml_remote_read(0x100, data, 1) && data[0] == 'H' && data[1] == 'U'); /* setting UI */
  assert(!ml_remote_read(0x1fe, data, 1));
  assert(!ml_remote_read(0x1ff, data, 1) && data[0] == 0); /* HUMAN.SYS request */
  assert(!ml_remote_read(0x200000, data, 1));
  assert(!memcmp(data, req, 12) && data[12] == 0);
  assert(ml_remote_write(0x21, req, dispatch) < 0);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

DSTATUS disk_initialize(BYTE drive)
{
  return drive ? STA_NOINIT : 0;
}

DSTATUS disk_status(BYTE drive)
{
  return drive ? STA_NOINIT : 0;
}

DRESULT disk_read(BYTE drive, BYTE *out, LBA_t sector, UINT count)
{
  if (drive) {
    return RES_PARERR;
  }
  while (count--) {
    if (ml_volume_read(&volume, sector++, out, backend, NULL)) {
      return RES_ERROR;
    }
    out += 512;
  }
  return RES_OK;
}

DRESULT disk_write(BYTE drive, const BYTE *in, LBA_t sector, UINT count)
{
  (void)drive;
  (void)in;
  (void)sector;
  (void)count;
  return RES_WRPRT;
}

DRESULT disk_ioctl(BYTE drive, BYTE cmd, void *out)
{
  (void)drive;
  if (cmd == GET_SECTOR_COUNT) {
    *(LBA_t *)out = ML_SECTORS;
  }
  return RES_OK;
}

static void test_native_ini_full_length(void)
{
  const char pseudo[] = "[pscsi]\n";
  char native[ML_INI_MAX] = "[scsi]\n";
  char value[ML_PATH_MAX];
  memset(value, 'x', sizeof(value) - 1);
  value[0] = '[';
  value[sizeof(value) - 2] = ']';
  value[sizeof(value) - 1] = 0;

  size_t length = strlen(native);
  for (unsigned id = 0; id < 6; id++) {
    int n = snprintf(native + length, sizeof(native) - length, "ID%u=%s\n", id, value);
    assert(n > 0 && (size_t)n < sizeof(native) - length);
    length += (size_t)n;
  }

  assert(ml_volume_init_pair(&volume, pseudo, strlen(pseudo), native,
                             length, open_image, NULL));
  const char *line = strchr(volume.scsi_ini, '\n') + 1;
  for (unsigned id = 0; id < 6; id++) {
    assert(line[2] == (char)('0' + id));
    assert(!memcmp(line + 4, value, sizeof(value) - 1));
    line = strchr(line, '\n') + 1;
  }
  assert(!strcmp(line, "ID6=simage/scsirmt.hds\r\n"));
}

static void test_native_ini(void)
{
  const char pseudo[] = ";discard\n[pscsi]\nID0=old/system.hds\nID1=shared.hds\n";
  const char native[] = "[scsi]\nID0=new/system.hds\nID1=shared.hds\n"
                        "ID2=disc/install.iso\nID3=[MO]\nID4=missing.hds\n"
                        "ID5=tiny.cue\nID6=ignored.hds\n";
  opens = 0;
  assert(ml_volume_init_pair(&volume, pseudo, strlen(pseudo), native,
                             strlen(native), open_image, NULL));
  assert(opens == 5);
  assert(!strstr(volume.ini, "discard") && !strstr(volume.ini, "old/"));
  assert(strstr(volume.ini, "ID0=pimage/scsi0.hds"));
  assert(strstr(volume.scsi_ini, "ID0=simage/scsi0.HDS"));
  assert(strstr(volume.scsi_ini, "ID2=simage/scsi2.ISO"));
  assert(strstr(volume.scsi_ini, "ID3=[MO]"));
  assert(strstr(volume.scsi_ini, "ID4=missing.hds"));
  assert(strstr(volume.scsi_ini, "ID5=simage/scsi5.CUE"));
  assert(strstr(volume.scsi_ini, "ID6=simage/scsirmt.hds"));
  assert(!strstr(volume.scsi_ini, "ignored.hds"));
  FATFS fs;
  FIL file;
  UINT got;
  uint8_t data[512];
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/X68000Z/scsi.ini", FA_READ) == FR_OK);
  assert(f_read(&file, data, sizeof(data), &got) == FR_OK);
  assert(got == volume.scsi_ini_size && !memcmp(data, volume.scsi_ini, got));
  f_close(&file);
  assert(f_open(&file, "/X68000Z/pimage/scsi0.hds", FA_READ) == FR_OK);
  assert(f_read(&file, data, 1, &got) == FR_OK && data[0] == 0);
  f_close(&file);
  assert(f_open(&file, "/X68000Z/simage/scsi0.HDS", FA_READ) == FR_OK);
  assert(f_read(&file, data, 1, &got) == FR_OK && data[0] == 2);
  f_close(&file);
  assert(f_open(&file, "/X68000Z/simage/scsi3.hds", FA_READ) == FR_NO_FILE);
  assert(f_open(&file, "/X68000Z/simage/scsi4.hds", FA_READ) == FR_NO_FILE);
  assert(f_open(&file, "/X68000Z/simage/scsi5.CUE", FA_READ) == FR_OK);
  assert(f_size(&file) == 17);
  assert(f_read(&file, data, sizeof(data), &got) == FR_OK && got == 17);
  f_close(&file);
  f_mount(NULL, "", 0);
  /* Shared real handles still have independent, non-cross-linked virtual chains. */
  ml_node *p = NULL, *snode = NULL;
  for (unsigned i = 0; i < volume.count; i++) {
    ml_node *n = &volume.nodes[i];
    if (!memcmp(n->name, "SCSI1   HDS", 11)) {
      if (n->parent == 2) {
        p = n;
      } else if (n->parent == 3) {
        snode = n;
      }
    }
    if (n->backend == -1 && i && memcmp(n->name, "ERASE      ", 11)) {
      uint32_t lba = ML_DATA_START + (n->first - 2) * 64;
      assert(!ml_volume_read(&volume, lba, data, backend, NULL));
      for (unsigned j = 0; j < 512 && data[j]; j += 32) {
        assert(data[j + 11] != 0x0f);
        if (!memcmp(data + j, "SCSI0   HDS", 11)) {
          assert(data[j + 12] == (i == 2 ? 0x18 : 0x08));
        }
      }
    }
  }
  assert(p && snode && p->backend == snode->backend && p->first != snode->first);
  opens = 0;
  const char unreadable[] = "[scsi]\nID0=unreadable.hds\n";
  assert(!ml_volume_init_pair(&volume, pseudo, strlen(pseudo), unreadable,
                              strlen(unreadable), open_image, NULL));
  opens = 0;
  const char long_ext[] = "[scsi]\nID0=file.long\n";
  assert(!ml_volume_init_pair(&volume, pseudo, strlen(pseudo), long_ext,
                              strlen(long_ext), open_image, NULL));
  opens = 0;
  const char empty[] = "[scsi]\nID0=empty.iso\n";
  assert(ml_volume_init_pair(&volume, "[pscsi]\n", 8, empty, strlen(empty),
                             open_image, NULL));
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/X68000Z/simage/scsi0.ISO", FA_READ) == FR_OK);
  assert(f_size(&file) == 0);
  f_close(&file);
  f_mount(NULL, "", 0);
  assert(setup(pseudo));
  assert(strstr(volume.scsi_ini, "ID0=simage/scsi0.hds"));
  assert(strstr(volume.scsi_ini, "ID6=simage/scsirmt.hds"));
  assert(!strstr(volume.scsi_ini, "pimage/"));
}

static void test_log_file(void)
{
  uint8_t data[1536];
  ml_log_init();
  ml_log_read(0, data);
  for (unsigned i = 0; i < 512; i++) {
    assert(data[i] == ' ');
  }
  ml_log_append("boot\n", 5);
  assert(setup("[pscsi]\nID0=SYSTEM.HDS\n"));
  FATFS fs;
  FIL file;
  UINT got;
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/log.txt", FA_READ) == FR_OK);
  assert(f_size(&file) == ML_LOG_SIZE);
  assert(f_read(&file, data, sizeof(data), &got) == FR_OK && got == ML_LOG_SIZE);
  assert(!memcmp(data, "boot\n", 5));
  assert(data[5] == ' ' && data[ML_LOG_SIZE - 1] == ' ');
  f_close(&file);
  f_mount(NULL, "", 0);
  ml_node *log = NULL;
  for (unsigned i = 0; i < volume.count; i++) {
    if (volume.nodes[i].backend == -5) {
      log = &volume.nodes[i];
    }
  }
  assert(log && log->parent == 0 && log->lowercase == 0x18);
  assert(log->first == ML_LOG_CLUSTER);
  uint32_t lba = ML_DATA_START + (log->first - 2) * ML_CLUSTER_SECTORS;
  writes = 0;
  assert(!ml_volume_write(&volume, lba, data, backend, NULL) && writes == 0);
  memset(data, 'X', sizeof(data));
  ml_log_append((char *)data, sizeof(data));
  ml_log_append("ignored", 7);
  ml_log_read(0, data);
  assert(!memcmp(data, "boot\n", 5) && data[5] == 'X');
  ml_log_read(1, data);
  assert(data[511] == 'X');
  ml_log_read(2, data);
  for (unsigned i = 0; i < 512; i++) {
    assert(data[i] == 0);
  }
  assert(setup("[pscsi]\n"));
  for (unsigned i = 0; i < volume.count; i++) {
    if (volume.nodes[i].backend == -5) {
      assert(volume.nodes[i].first == ML_LOG_CLUSTER);
    }
  }
}

static void test_config_txt(void)
{
  FATFS fs;
  FIL file;
  uint8_t data[512];

  const char native[] = "[scsi]\nID2=disc/install.iso\nID3=[MO]\n";
  opens = 0;
  assert(ml_volume_init_pair_config_remote_id(&volume, "[pscsi]\n", 8,
                                              native, strlen(native), open_image,
                                              NULL, 300, 6));
  assert(strstr(volume.scsi_ini, "ID2=simage/scsi2.ISO"));
  assert(strstr(volume.scsi_ini, "ID3=[MO]"));
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/config.txt", FA_READ) == FR_OK);
  assert(f_size(&file) == 300);
  assert(volume.nodes[volume.config_node].parent == 0);
  assert(volume.nodes[volume.config_node].lowercase == 0x18);
  f_close(&file);
  f_mount(NULL, "", 0);

  uint8_t expected_root[512];
  assert(!ml_volume_read(&volume, ML_DATA_START, expected_root, backend, NULL));
  opens = 0;
  assert(ml_volume_init_config(&volume, "[pscsi]\n", 8,
                               open_image, NULL, 300));
  assert(!ml_volume_read(&volume, ML_DATA_START, data, backend, NULL));
  assert(!memcmp(expected_root, data, sizeof(data)));
  bool found_config = false;
  for (unsigned i = 0; i < 16; i++) {
    const uint8_t *e = data + i * 32;
    if (!memcmp(e, "CONFIG  TXT", 11)) {
      assert(e[11] == 0x20 && e[12] == 0x18);
      found_config = true;
    }
  }
  assert(found_config);
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/X68000Z/config.txt", FA_READ) == FR_NO_FILE);
  f_mount(NULL, "", 0);

  /* The host writes config.txt data beyond the current size */
  uint32_t first = volume.nodes[volume.config_node].first;
  uint32_t lba = ML_DATA_START + (first - 2) * ML_CLUSTER_SECTORS + 3;
  writes = 0;
  assert(ml_volume_write(&volume, lba, data, backend, NULL) == 0);
  assert(writes == 1 && last_backend == -6 && last_sector == 3);

  /* The size in its directory entry is followed */
  uint32_t dir = volume.nodes[volume.nodes[volume.config_node].parent].first;
  lba = ML_DATA_START + (dir - 2) * ML_CLUSTER_SECTORS;
  for (unsigned i = 0; i < ML_CLUSTER_SECTORS; i++) {
    assert(ml_volume_read(&volume, lba + i, data, backend, NULL) == 0);
    for (unsigned j = 0; j < 16; j++) {
      uint8_t *e = data + j * 32;
      if (e[11] == 0x20 && e[28] == (300 & 0xff) && e[29] == (300 >> 8)) {
        e[28] = 0x40;
        e[29] = 0x01 + 1;
        assert(ml_volume_write(&volume, lba + i, data, backend, NULL) == 0);
        assert(volume.config_size == 0x240);
        return;
      }
    }
  }
  assert(!"config.txt directory entry not found");
}

static void test_erase_files(void)
{
  FATFS fs;
  FIL file;
  DIR dir;
  FILINFO info;
  UINT got;
  uint8_t data[512];
  bool config_found = false, all_found = false;

  assert(setup("[pscsi]\n"));
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_opendir(&dir, "/erase") == FR_OK);
  while (1) {
    assert(f_readdir(&dir, &info) == FR_OK);
    if (!info.fname[0]) {
      break;
    }
    config_found |= !strcmp(info.fname, "erase_config.txt");
    all_found |= !strcmp(info.fname, "erase_all.txt");
  }
  assert(f_closedir(&dir) == FR_OK);
  assert(config_found && all_found);
  const char *names[] = {"/erase/erase_config.txt", "/erase/erase_all.txt"};
  const int backends[] = {ML_BACKEND_ERASE_CONFIG, ML_BACKEND_ERASE_ALL};
  for (unsigned i = 0; i < 2; i++) {
    assert(f_open(&file, names[i], FA_READ) == FR_OK);
    assert(f_size(&file) > 0 && f_size(&file) < sizeof(data));
    memset(data, 0, sizeof(data));
    assert(f_read(&file, data, sizeof(data), &got) == FR_OK);
    assert(got > 0 && strstr((char *)data, i ? "[erase_all.txt]" : "[erase_config.txt]"));
    assert(f_close(&file) == FR_OK);
    for (unsigned n = 0; n < volume.count; n++) {
      const ml_node *node = &volume.nodes[n];
      if (node->backend != backends[i]) {
        continue;
      }
      uint32_t lba = ML_DATA_START + (node->first - 2) * ML_CLUSTER_SECTORS;
      writes = 0;
      write_result = 0;
      assert(!ml_volume_write(&volume, lba, data, backend, NULL));
      assert(writes == 1 && last_backend == backends[i] && !last_sector);
      assert(!ml_volume_write(&volume, lba + 1, data, backend, NULL));
      assert(writes == 1);
    }
  }
  assert(f_mount(NULL, "", 0) == FR_OK);

  /* Directory and FAT housekeeping never requests an erase. */
  writes = 0;
  memset(data, 0, sizeof(data));
  for (unsigned i = 0; i < volume.count; i++) {
    if (volume.nodes[i].backend == -1) {
      uint32_t lba = ML_DATA_START + (volume.nodes[i].first - 2) * ML_CLUSTER_SECTORS;
      assert(!ml_volume_write(&volume, lba, data, backend, NULL));
    }
  }
  assert(!ml_volume_write(&volume, 32, data, backend, NULL));
  assert(!writes);
}

int main(void)
{
  const char *ini =
      "; comment\r\n[pscsi]\r\nID0=SYSTEM.HDS\r\nID2=image/My "
      "Data.hds\r\nID3=image/My Data.hds\r\n[other]\r\nKEY=value\r\n";
  assert(setup(ini));
  assert(opens == 2);
  assert(!strcmp(paths[0], "/X68000Z/SYSTEM.HDS"));
  assert(!volume.assigned[1] && volume.assigned[2]);
  assert(strstr(volume.ini, "ID6=pimage/scsirmt.hds\r\n"));
  assert(!strstr(volume.ini, "[other]"));
  assert(!strstr(volume.ini, "; comment"));
  assert(!strstr(volume.ini, "My Data.hds"));
  assert(strstr(volume.ini, "ID3=pimage/scsi3.hds"));
  FATFS fs;
  FIL file;
  UINT got;
  uint8_t data[512];
  for (unsigned i = 0; i < volume.count; i++) {
    if (volume.nodes[i].backend != -1 || i == 0 ||
        !memcmp(volume.nodes[i].name, "ERASE      ", 11)) {
      continue;
    }
    uint32_t lba = ML_DATA_START + (volume.nodes[i].first - 2) * 64;
    assert(!ml_volume_read(&volume, lba, data, backend, NULL));
    for (unsigned off = 0; off < 512 && data[off]; off += 32) {
      assert(data[off + 11] != 0x0f);
      if (!memcmp(data + off, "SCSI", 4)) {
        assert(data[off + 12] == 0x18);
      }
      if (!memcmp(data + off, "PIMAGE     ", 11)) {
        assert(data[off + 12] == 0x08);
      }
    }
  }
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/README.txt", FA_READ) == FR_OK);
  assert(f_read(&file, data, sizeof(data), &got) == FR_OK);
  assert(got > 0 && !memcmp(data, "[X68000 Z MemoLink]", 19));
  assert(f_close(&file) == FR_OK);
  assert(f_open(&file, "/index.html", FA_READ) == FR_OK);
  assert(f_read(&file, data, sizeof(data), &got) == FR_OK);
  assert(got > 0 && !memcmp(data, "<html>", 6));
  assert(f_close(&file) == FR_OK);
  DIR directory;
  FILINFO info;
  bool saw_scsi0 = false, saw_scsi6 = false;
  assert(f_opendir(&directory, "/X68000Z/pimage") == FR_OK);
  while (1) {
    assert(f_readdir(&directory, &info) == FR_OK);
    if (!info.fname[0]) {
      break;
    }
    saw_scsi0 |= !strcmp(info.fname, "scsi0.hds");
    saw_scsi6 |= !strcmp(info.fname, "scsirmt.hds");
  }
  assert(saw_scsi0 && saw_scsi6);
  assert(f_closedir(&directory) == FR_OK);

  assert(f_open(&file, "/X68000Z/pimage/scsi2.hds", FA_READ) == FR_OK);
  assert(f_size(&file) == 0x10200);
  FIL alias;
  assert(f_open(&alias, "/X68000Z/pimage/scsi3.hds", FA_READ) == FR_OK);
  f_close(&alias);
  assert(f_lseek(&file, 0x10000) == FR_OK);
  assert(f_read(&file, data, 512, &got) == FR_OK && got == 512);
  assert(data[0] == 129);
  f_close(&file);
  assert(f_open(&file, "/X68000Z/pimage/scsirmt.hds", FA_READ) == FR_OK);
  assert(f_size(&file) == 0x80000000);
  f_close(&file);
  assert(f_open(&file, "/X68000Z/pscsi.ini", FA_READ) == FR_OK);
  char text[512] = {0};
  assert(f_read(&file, text, 511, &got) == FR_OK);
  assert(!strcmp(text, volume.ini));
  f_close(&file);
  /* Image I/O failures must reach the host even though metadata is discarded. */
  for (unsigned i = 1; i < volume.count; i++) {
    if (volume.nodes[i].backend == 0 && volume.nodes[i].parent == 2) {
      uint32_t lba = ML_DATA_START + (volume.nodes[i].first - 2) * 64;
      assert(!ml_volume_write(&volume, lba + 2, data, backend, NULL));
      assert(writes == 1 && last_backend == 0 && last_sector == 2);
      write_result = -1;
      assert(ml_volume_write(&volume, lba + 2, data, backend, NULL) == -1);
      write_result = 0;
    }
  }
  ml_volume saved_volume = volume;
  unsigned saved_writes = writes;
  uint32_t ignored[] = {0, 1, 6, 7, 32, 32 + ML_FAT_SECTORS,
                        ML_DATA_START, ML_SECTORS - 1};
  for (unsigned i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) {
    uint8_t before[512], after[512];
    assert(!ml_volume_read(&volume, ignored[i], before, backend, NULL));
    memset(data, 0xa5, sizeof(data));
    assert(!ml_volume_write(&volume, ignored[i], data, backend, NULL));
    assert(!ml_volume_read(&volume, ignored[i], after, backend, NULL));
    assert(!memcmp(before, after, sizeof(before)));
  }
  for (unsigned i = 0; i < volume.count; i++) {
    if (volume.nodes[i].backend == -1 || volume.nodes[i].backend == -2 ||
        volume.nodes[i].backend == -4) {
      uint32_t lba = ML_DATA_START + (volume.nodes[i].first - 2) * 64;
      assert(!ml_volume_write(&volume, lba, data, backend, NULL));
    }
  }
  assert(writes == saved_writes);
  assert(!memcmp(&volume, &saved_volume, sizeof(volume)));
  assert(ml_volume_write(&volume, ML_SECTORS, data, backend, NULL) < 0);
  assert(ml_volume_read(&volume, ML_SECTORS, data, backend, NULL) < 0);
  assert(setup("[pscsi]\nID6=\nID0=SYSTEM.HDS\n[other]\nx=y\n"));
  const char *id6 = strstr(volume.ini, "ID6=");
  assert(id6 && !strstr(id6 + 4, "ID6="));
  assert(strstr(volume.ini, "ID0=pimage/scsi0.hds"));
  /* ID6 in the card's INI is ignored and replaced by the remote image. */
  assert(setup("[pscsi]\nID6=old.hds\nID0=SYSTEM.HDS\n"));
  assert(!volume.assigned[6] && !strstr(volume.ini, "old.hds"));
  assert(strstr(volume.ini, "ID6=pimage/scsirmt.hds"));
  assert(setup("[pscsi]\r\n"));
  assert(opens == 0 && strstr(volume.ini, "ID6=pimage/scsirmt.hds"));
  assert(!setup("[pscsi]\nID0=a.hds\nID0=b.hds\n"));
  assert(!setup("[pscsi]\nID0=../../escape.hds\n"));
  assert(!setup("[pscsi]\nID0=missing.hds\n"));
  assert(setup("[pscsi]\nID0=pscsi.ini\n"));
  assert(setup("[pscsi]\nID0=../root.hds\nID1=MLINK00/test.hds\n"));
  assert(!strcmp(paths[0], "/root.hds"));
  assert(strstr(volume.ini, "ID6=pimage/scsirmt.hds"));
  assert(setup("\xef\xbb\xbf[pscsi]\nID0=\"image/日本語.hds\"\n"));
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/X68000Z/pimage/scsi0.hds", FA_READ) == FR_OK);
  f_close(&file);
  assert(setup("[pscsi]\nID0=LARGE.HDS\n"));
  assert(f_mount(&fs, "", 1) == FR_OK);
  assert(f_open(&file, "/X68000Z/pimage/scsi0.hds", FA_READ) == FR_OK);
  assert(f_size(&file) == 0xfffffe00u);
  assert(f_lseek(&file, 0xfffffc00u) == FR_OK);
  assert(f_read(&file, data, 512, &got) == FR_OK && got == 512);
  assert(last_sector == 0x7ffffe);
  f_close(&file);
  f_mount(NULL, "", 0);
  test_transport();
  test_service();
  const char no_card_ini[] = "[pscsi]\r\n";
  opens = 0;
  assert(ml_volume_init_remote_id(&volume, no_card_ini,
                                  sizeof(no_card_ini) - 1, open_image, NULL, 0));
  assert(opens == 0);
  assert(strstr(volume.ini, "ID0=pimage/scsirmt.hds"));
  assert(!strstr(volume.ini, "ID6="));
  assert(strstr(volume.scsi_ini, "ID0=simage/scsirmt.hds"));
  assert(!strstr(volume.scsi_ini, "ID6="));
  uint8_t boot_id0[512], boot_id6[512];
  assert(!ml_remote_read(2, boot_id0, 1));
  assert(setup(no_card_ini));
  assert(strstr(volume.ini, "ID6=pimage/scsirmt.hds"));
  assert(!ml_remote_read(2, boot_id6, 1));
  assert(!memcmp(boot_id0, boot_id6, sizeof(boot_id0)));
  assert(!ml_volume_init_remote_id(&volume, "[pscsi]\nID0=SYSTEM.HDS\n",
                                   strlen("[pscsi]\nID0=SYSTEM.HDS\n"),
                                   open_image, NULL, 0));
  test_native_ini();
  test_native_ini_full_length();
  test_log_file();
  test_config_commands();
  test_config_txt();
  test_erase_files();
  puts("volume / FatFs interoperability / ID6 transport: PASS");
}
