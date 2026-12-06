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

#include <stdlib.h>
#include <string.h>

#ifndef BOOTSETTING
#include <x68k/dos.h>
#endif

#include "config.h"
#include "vd_scsi.h"
#include "vd_service.h"
#include "zremotecomm.h"
#include "../transport/transport.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

static vd_service_func_t g_service;
static struct ml_transport direct_transport;

static int direct_service(int service, void *request, size_t request_size,
                          void *response, size_t response_size)
{
  return ml_transport_call(&direct_transport, service, request, request_size,
                           response, response_size);
}

static int call(void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  if (g_service(VD_SERVICE_SYSTEM, wbuf, wsize, rbuf, rsize) < 0) {
    longjmp(jenv, 1);
  }

  return 0;
}

static int get_item(int item, int source, char *value)
{
  struct cmd_getconfig cmd = {CMD_GETCONFIG, item, source, 0};
  struct res_getconfig res;

  call(&cmd, sizeof(cmd), &res, sizeof(res));
  if (res.status != VDERR_OK) {
    return res.status;
  }

  memcpy(value, res.value, VD_CFG_VALUE_MAX);
  value[VD_CFG_VALUE_MAX - 1] = '\0';
  return VDERR_OK;
}

static void get_string(int item, int source, char *dest, size_t size)
{
  char value[VD_CFG_VALUE_MAX];

  if (get_item(item, source, value) != VDERR_OK) {
    value[0] = '\0';
  }
  strncpy(dest, value, size - 1);
  dest[size - 1] = '\0';
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int zr_connect(void)
{
#ifndef BOOTSETTING
  g_service = ml_transport_find_zremote();
  if (!g_service) {
    g_service = ml_transport_find_zinetd();
  }
  if (g_service) {
    return 0;
  }
  int scsi_id = ML_SCSI_AUTO;
#else
  int scsi_id = ML_SCSI_DISABLED;
#endif
  struct res_getinfo info;
  int result = ml_transport_open(&direct_transport, scsi_id, &info);
  if (result == 0) {
    g_service = direct_service;
  }
  return result;
}

#ifndef BOOTSETTING
int zr_drive_unit(int drive)
{
  struct dos_dpbptr dpb;

  if (_dos_getdpb(drive, &dpb) < 0 || !dpb.driver ||
      memcmp((char *)dpb.driver + 14, CONFIG_DEVNAME, 8) != 0) {
    return -1;
  }

  return dpb.unit;
}
#endif

void zr_disconnect(void)
{
  ml_transport_close(&direct_transport);
  g_service = NULL;
}

bool zr_getinfo(struct res_getinfo *info)
{
  struct cmd_getinfo cmd = {CMD_GETINFO};

  memset(info, 0, sizeof(*info));
  call(&cmd, sizeof(cmd), info, sizeof(*info));
  return info->version == PROTO_VERSION && info->magic == VD_INFO_MAGIC;
}

void zr_getstatus(struct res_getstatus *status)
{
  struct cmd_getstatus cmd = {CMD_GETSTATUS};

  call(&cmd, sizeof(cmd), status, sizeof(*status));
}

int zr_sysstatus(void)
{
  struct res_getstatus res;

  zr_getstatus(&res);
  unsigned phase = (res.flags & VD_STAT_PHASE_MASK) >> VD_STAT_PHASE_SHIFT;

  if (phase < VD_PHASE_WIFI_DISCONNECTED || phase > VD_PHASE_CONFIGURED) {
    return VD_PHASE_WIFI_DISCONNECTED;
  }

  return phase;
}

void zr_get_config(int source, struct zr_config *config)
{
  char value[VD_CFG_VALUE_MAX];

  memset(config, 0, sizeof(*config));
  get_string(VD_CFG_WIFI_SSID, source, config->wifi_ssid, sizeof(config->wifi_ssid));
  get_string(VD_CFG_WIFI_PASSWORD, source, config->wifi_passwd, sizeof(config->wifi_passwd));
  get_string(VD_CFG_SMB_SERVER, source, config->smb2_server, sizeof(config->smb2_server));
  get_string(VD_CFG_SMB_USER, source, config->smb2_user, sizeof(config->smb2_user));
  get_string(VD_CFG_SMB_PASSWORD, source, config->smb2_passwd, sizeof(config->smb2_passwd));
  get_string(VD_CFG_SMB_WORKGROUP, source, config->smb2_workgroup, sizeof(config->smb2_workgroup));
  get_string(VD_CFG_TZ, source, config->tz, sizeof(config->tz));
  get_string(VD_CFG_TADJUST, source, config->tadjust, sizeof(config->tadjust));
  get_string(VD_CFG_MIMICNAME, source, config->mimic_name, sizeof(config->mimic_name));

  get_string(VD_CFG_TOOLSDRIVE, source, value, sizeof(value));
  config->toolsdrive = (value[0] != '0');
  get_string(VD_CFG_USBID, source, value, sizeof(value));
  config->usbid = value[0] != '0';
  get_string(VD_CFG_MIMIC, source, value, sizeof(value));
  config->mimic = value[0] == '1';
  get_string(VD_CFG_MIMICPAD, source, value, sizeof(value));
  config->mimic_pad = value[0] == '1';

  for (int i = 0; i < ZR_REMOTE_MAX; i++) {
    get_string(VD_CFG_REMOTE0 + i, source, config->remote[i], sizeof(config->remote[i]));
  }

  get_string(VD_CFG_TIMESYNC, source, value, sizeof(value));
  config->timesync = value[0] == '1';

  get_string(VD_CFG_REMOTE_UNITS, source, value, sizeof(value));
  if (value[0] >= '0' && value[0] <= '7' && !value[1]) {
    config->remoteunit = value[0] - '0';
  }
}

bool zr_valid_value(int item, const char *value)
{
  size_t limit = item == VD_CFG_WIFI_SSID ? 32 :
                 item == VD_CFG_SMB_WORKGROUP ? 31 :
                 item == VD_CFG_MIMICNAME ? 29 :
                 item >= VD_CFG_REMOTE0 ? 127 : 63;

  if (strlen(value) > limit) {
    return false;
  }

  for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
    if (*p < 32 || (item == VD_CFG_MIMICNAME && *p > 126)) {
      return false;
    }
  }

  return true;
}

int zr_set_item(int item, const char *value)
{
  struct cmd_setconfig cmd;
  struct res_setconfig res;

  if (!zr_valid_value(item, value)) {
    return VDERR_EINVAL;
  }

  memset(&cmd, 0, sizeof(cmd));
  cmd.command = CMD_SETCONFIG;
  cmd.item = item;
  strcpy(cmd.value, value);
  call(&cmd, sizeof(cmd), &res, sizeof(res));
  return res.status;
}

int zr_apply(int group)
{
  uint8_t cmd[2] = {CMD_APPLYCONFIG, group};
  struct res_setconfig res;

  call(cmd, sizeof(cmd), &res, sizeof(res));
  return res.status;
}

int zr_set_mount(int unit, const char *path)
{
  struct cmd_setconfig cmd;
  struct res_setconfig res;

  if (!zr_valid_value(VD_CFG_REMOTE0, path)) {
    return VDERR_EINVAL;
  }

  memset(&cmd, 0, sizeof(cmd));
  cmd.command = CMD_SETRMTDRV;
  cmd.item = unit;
  strcpy(cmd.value, path);
  call(&cmd, sizeof(cmd), &res, sizeof(res));
  return res.status;
}

int zr_flash_clear(void)
{
  struct cmd_flashclear cmd = {CMD_FLASHCLEAR};
  struct res_flashclear res;

  call(&cmd, sizeof(cmd), &res, sizeof(res));
  return res.status;
}

int zr_wifi_scan(struct res_wifi_scan *res)
{
  struct cmd_wifi_scan cmd = {CMD_WIFI_SCAN};

  memset(res, 0, sizeof(*res));
  call(&cmd, sizeof(cmd), res, sizeof(*res));
  if (res->n_items > VD_WIFI_AP_MAX) {
    res->n_items = VD_WIFI_AP_MAX;
  }
  return res->status;
}

int zr_smb_enum(struct res_smb_enum *res)
{
  struct cmd_smb_enum cmd = {CMD_SMB_ENUM};

  memset(res, 0, sizeof(*res));
  call(&cmd, sizeof(cmd), res, sizeof(*res));
  if (res->n_items > VD_SMB_SHARE_MAX) {
    res->n_items = VD_SMB_SHARE_MAX;
  }
  return res->status;
}

int zr_smb_list(const char *share, const char *path, struct res_smb_list *res)
{
  struct cmd_smb_list cmd;

  memset(&cmd, 0, sizeof(cmd));
  cmd.command = CMD_SMB_LIST;
  strncpy(cmd.share, share, sizeof(cmd.share) - 1);
  strncpy(cmd.path, path, sizeof(cmd.path) - 1);
  memset(res, 0, sizeof(*res));
  call(&cmd, sizeof(cmd), res, sizeof(*res));
  res->list[sizeof(res->list) - 1] = '\0';
  return res->status;
}
