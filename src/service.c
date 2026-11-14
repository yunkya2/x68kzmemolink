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
#include "remote_disk.h"
#include "vd_command.h"
#include "vd_scsi.h"
#include "x68kremote.h"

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

static int system_service(uint8_t *in, size_t length, uint8_t *out)
{
  if (length >= 1 && in[0] == CMD_GETINFO) {
    struct res_getinfo *r = (struct res_getinfo *)out;
    time_t now;

    memset(r, 0, sizeof(*r));
    r->unit = ml_remote_units();
    r->services = ml_service_bitmap();
    r->version = PROTO_VERSION;
    r->flags = via_zusb ? GETINFO_FLAG_ZUSB : 0;

    /* The X68k driver adjusts its clock only if the year is not zero */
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

    strncpy((char *)r->verstr, "MemoLink-Z", sizeof(r->verstr) - 1);
    return sizeof(*r);
  }

  return illegal_function(out);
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

  /* Requests of both channels are served from the USB task one at a time */
  via_zusb = true;
  size = ml_service_dispatch(service, in, length, out);
  via_zusb = false;
  return size;
}
