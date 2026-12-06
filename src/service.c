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

#include <string.h>
#include <time.h>

#include "service.h"
#include "config_file.h"
#include "remote_disk.h"
#include "vd_command.h"
#include "vd_scsi.h"
#include "x68kremote.h"

#ifdef MEMOLINK_FIRMWARE_BUILD
#include "memolink_version.h"
#else
#define MEMOLINK_GETINFO_VERSION "unknown"
#endif

/****************************************************************************
 * Private Data
 ****************************************************************************/

static ml_service_fn handlers[ML_SERVICE_MAX];
static bool via_zusb;   /* set while serving a ZUSB request */

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int illegal_function(uint8_t *out)
{
  out[0] = (uint8_t)_DOSE_ILGFNC;
  return 1;
}

static int getinfo(uint8_t *out)
{
  struct res_getinfo *r = (struct res_getinfo *)out;
  time_t now;

  memset(r, 0, sizeof(*r));
  r->unit = ml_remote_units();
  r->services = ml_service_bitmap();
  r->version = PROTO_VERSION;
  uint8_t magic[] = { VD_INFO_MAGIC >> 24, (uint8_t)(VD_INFO_MAGIC >> 16),
                      (uint8_t)(VD_INFO_MAGIC >> 8), (uint8_t)VD_INFO_MAGIC };
  memcpy(&r->magic, magic, sizeof(magic));
  r->flags = via_zusb ? GETINFO_FLAG_ZUSB : 0;
  if (ml_config_get()->timesync[0] != '1') {
    r->flags |= GETINFO_FLAG_NO_TIMESYNC;
  }

  /* A valid timestamp remains available for explicit synchronization. */
  if (ml_remote_time(&now)) {
    struct tm *tm = localtime(&now);

    if (tm) {
      uint16_t year = tm->tm_year + 1900;

      r->year = (year >> 8) | (year << 8);   /* big endian */
      r->mon = tm->tm_mon + 1;
      r->day = tm->tm_mday;
      r->hour = tm->tm_hour;
      r->min = tm->tm_min;
      r->sec = tm->tm_sec;
    }
  }

  strncpy((char *)r->verstr, MEMOLINK_GETINFO_VERSION, sizeof(r->verstr) - 1);
  return sizeof(*r);
}

/* Writes a response made of just a status; returns its size */
static int status_response(uint8_t *out, int status)
{
  out[0] = (uint8_t)status;
  out[1] = 0;
  return 2;
}

static int getconfig(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_getconfig *c = (struct cmd_getconfig *)in;
  struct res_getconfig *r = (struct res_getconfig *)out;

  if (length < sizeof(*c)) {
    return illegal_function(out);
  }

  memset(r, 0, sizeof(*r));
  r->status = ml_config_get_item(c->item, c->source, r->value);
  return sizeof(*r);
}

static int setconfig(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_setconfig *c = (struct cmd_setconfig *)in;
  char value[VD_CFG_VALUE_MAX];

  if (length < sizeof(*c)) {
    return illegal_function(out);
  }

  /* The request is not guaranteed to be terminated */
  memcpy(value, c->value, sizeof(value));
  value[sizeof(value) - 1] = '\0';
  return status_response(out, ml_config_set_item(c->item, value));
}

static int getstatus(uint8_t *out)
{
  struct res_getstatus *r = (struct res_getstatus *)out;

  r->status = VDERR_OK;
  r->net = ml_remote_state();
  r->units = ml_remote_smb_units();
  r->flags = (ml_config_pending() ? VD_STAT_PENDING : 0) |
             (ml_config_in_flash() ? VD_STAT_SAVED : 0) |
             (ml_remote_tools_enabled() ? VD_STAT_TOOLS : 0) |
             ((ml_remote_phase() << VD_STAT_PHASE_SHIFT) & VD_STAT_PHASE_MASK);
  return sizeof(*r);
}

static int wifi_scan(uint8_t *out)
{
  struct res_wifi_scan *r = (struct res_wifi_scan *)out;

  r->status = ml_network_wifi_scan(r);
  return sizeof(*r);
}

static int smb_enum(uint8_t *out)
{
  struct res_smb_enum *r = (struct res_smb_enum *)out;

  r->status = ml_network_smb_enum(r);
  return sizeof(*r);
}

static int smb_list(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_smb_list *c = (struct cmd_smb_list *)in;
  struct res_smb_list *r = (struct res_smb_list *)out;

  if (length < sizeof(*c) || (via_zusb && length != sizeof(*c)) ||
      !memchr(c->share, 0, sizeof(c->share)) ||
      !memchr(c->path, 0, sizeof(c->path))) {
    return illegal_function(out);
  }

  r->status = ml_network_smb_list(c, r);
  return sizeof(*r);
}

static int system_service(uint8_t *in, size_t length, uint8_t *out)
{
  if (length < 1) {
    return illegal_function(out);
  }

  switch (in[0]) {
  case CMD_GETINFO:
    return getinfo(out);
  case CMD_GETCONFIG:
    return getconfig(in, length, out);
  case CMD_SETCONFIG:
    return setconfig(in, length, out);
  case CMD_SETRMTDRV:
    /* SCSI delivers the request in a sector with trailing padding. */
    if (length < sizeof(struct cmd_setconfig) ||
        (via_zusb && length != sizeof(struct cmd_setconfig)) ||
        !memchr(((struct cmd_setconfig *)in)->value, 0, VD_CFG_VALUE_MAX)) {
      return illegal_function(out);
    }
    return status_response(out, ml_network_mount((struct cmd_setconfig *)in));
  case CMD_APPLYCONFIG:
    if (length < 2 || (via_zusb && length != 2) ||
        in[1] < VD_APPLY_WIFI || in[1] > VD_APPLY_TIME) {
      return illegal_function(out);
    }
    return status_response(out, ml_network_apply(in[1]));
  case CMD_GETSTATUS:
    return getstatus(out);
  case CMD_FLASHCLEAR:
    return status_response(out, ml_config_flash_clear());
  case CMD_WIFI_SCAN:
    return wifi_scan(out);
  case CMD_SMB_ENUM:
    return smb_enum(out);
  case CMD_SMB_LIST:
    return smb_list(in, length, out);
  case CMD_REBOOT:
    ml_config_reboot();
    return status_response(out, VDERR_OK);
  default:
    return illegal_function(out);
  }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_service_init(void)
{
  ml_service_register(VD_SERVICE_SYSTEM, system_service);
}

int ml_service_register(unsigned id, ml_service_fn handler)
{
  if (id >= ML_SERVICE_MAX || !handler || handlers[id]) {
    return -1;
  }

  handlers[id] = handler;
  return 0;
}

uint8_t ml_service_bitmap(void)
{
  uint8_t map = 0;

  for (unsigned i = 0; i < ML_SERVICE_MAX; i++) {
    if (handlers[i]) {
      map |= 1 << i;
    }
  }
  return map;
}

int ml_service_dispatch(uint8_t service, uint8_t *in, size_t length,
                        uint8_t *out)
{
  if (service >= ML_SERVICE_MAX || !handlers[service]) {
    return illegal_function(out);
  }

  return handlers[service](in, length, out);
}

int ml_service_dispatch_zusb(uint8_t service, uint8_t *in, size_t length,
                             uint8_t *out)
{
  int size;

  /* The USB task serializes dispatch across both transports. */
  via_zusb = true;
  size = ml_service_dispatch(service, in, length, out);
  via_zusb = false;
  return size;
}
