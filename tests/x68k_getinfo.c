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

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <x68k/iocs.h>

#include "config.h"
#include "vd_command.h"
#include "vd_scsi.h"
#include "vd_service.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define MEMBLK_TOP      (*(char **)0x1c20)  /* Human68k work area: first memory block */

/* Human68k device header */
struct devheader {
  struct devheader *next;
  uint16_t attr;
  void *strategy;
  void *interrupt;
  char name[8];
} __attribute__((__packed__, __aligned__(2)));

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/* The NUL device header is embedded in the Human68k kernel image. Find it by
 * its name; the work area is only accessible in supervisor mode.
 */
static struct devheader *find_nuldev(void)
{
  char *p = MEMBLK_TOP;

  while (memcmp(p, "NUL     ", 8) != 0) {
    p += 2;
  }

  return (struct devheader *)(p - 14);
}

static struct devheader *find_device(const char *name)
{
  struct devheader *dh;
  struct devheader *found = NULL;

  /* The chain ends with a next pointer of -1 */
  for (dh = find_nuldev(); (intptr_t)dh != -1; dh = dh->next) {
    if (!memcmp(dh->name, name, 8)) {
      found = dh;
      break;
    }
  }

  return found;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int main(void)
{
  _iocs_b_super(0);

  struct devheader *dh = find_device(CONFIG_DEVNAME);
  vd_service_func_t com_service;
  struct cmd_getinfo cmd;
  struct res_getinfo res;
  int ret;

  if (dh == NULL) {
    printf("ZREMOTE device driver is not resident\n");
    return 1;
  }

  com_service = vd_service_get(dh->interrupt);
  if (com_service == NULL) {
    printf("ZREMOTE driver does not provide the service interface\n");
    return 1;
  }

  cmd.command = CMD_GETINFO;
  memset(&res, 0, sizeof(res));
  ret = com_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res));
  if (ret < 0) {
    printf("GETINFO failed (%d)\n", ret);
    return 1;
  }

  printf("GETINFO result:\n");
  printf("  date/time : %04d-%02d-%02d %02d:%02d:%02d\n",
         res.year, res.mon, res.day, res.hour, res.min, res.sec);
  printf("  units     : %d\n", res.unit);
  printf("  services  : 0x%02x\n", res.services);
  printf("  version   : %d\n", res.version);
  printf("  verstr    : %.16s\n", (const char *)res.verstr);
  printf("  channel   : %s\n", (res.flags & GETINFO_FLAG_ZUSB) ? "ZUSB" : "SCSI");

  return 0;
}
