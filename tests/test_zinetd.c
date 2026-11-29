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
#include <string.h>

#include "zinetd.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static int transport_result;
static int8_t service_status;
static uint8_t link;

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int zi_call(const void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  const struct cmd_net_info *cmd = wbuf;
  struct res_net_info *res = rbuf;

  assert(wsize == sizeof(*cmd) && cmd->command == VDNET_CMD_INFO);
  assert(rsize == sizeof(*res));
  if (transport_result < 0) {
    return transport_result;
  }
  res->status = service_status;
  res->link = link;
  res->ip[0] = 192;
  res->ip[1] = 168;
  res->ip[2] = 1;
  res->ip[3] = 42;
  return 0;
}

int main(void)
{
  link = 1;
  assert(zi_refresh());
  assert(zi_info.status == VDNET_OK && zi_info.ip[3] == 42);

  link = 0;
  service_status = VDNET_ENETDOWN;
  assert(!zi_refresh());
  assert(zi_info.status == VDNET_ENETDOWN);

  transport_result = -1;
  assert(!zi_refresh());
  assert(zi_info.status == VDNET_EIO && !zi_info.link);

  transport_result = 0;
  service_status = VDNET_OK;
  link = 1;
  assert(zi_refresh());
  puts("zinetd network status / zero-success transport: PASS");
  return 0;
}
