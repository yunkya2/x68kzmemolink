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
#include <string.h>
#include <x68k/dos.h>
#include <x68k/iocs.h>

#include <zusb.h>

#include "zusbcomm.h"
#include "vd_usb.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define ZUSBCOMM_HEADER 8
#define ZUSBCOMM_FRAGMENT 3840   /* multiple of the 64-byte bulk packet */
#define ZUSBCOMM_TIMEOUT (30 * 100)   /* in 1/100 s */
#define ZUSBCOMM_EMPTY_RETRY 4

#define PIPE_IN 0
#define PIPE_OUT 1

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const zusb_endpoint_config_t epcfg_tmpl[ZUSB_N_EP] = {
  { ZUSB_DIR_IN,  ZUSB_XFER_BULK, 0 },
  { ZUSB_DIR_OUT, ZUSB_XFER_BULK, 0 },
  { 0, 0, -1 },
};

static int zusb_opened;
static int connected_device;
static bool probing;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int connect_device(bool (*validate)(void *), void *context)
{
  static const struct {
    uint16_t vid;
    uint16_t pid;
  } candidates[] = {
    { MEMOLINK_USB_VID, MEMOLINK_USB_PID },
    { MEMOLINK_USB_ZKBD_VID, MEMOLINK_USB_ZKBD_PID },
  };

  for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
    int devid = 0;

    while ((devid = zusb_find_device_with_vid_pid(candidates[i].vid,
                                                  candidates[i].pid, devid)) > 0) {
      if (!validate && devid != connected_device) {
        continue;
      }
      zusb_endpoint_config_t epcfg[ZUSB_N_EP];
      memcpy(epcfg, epcfg_tmpl, sizeof(epcfg));
      if (zusb_connect_device(devid, 1, 0xff, -1, -1, epcfg) > 0) {
        if (!validate || validate(context)) {
          connected_device = devid;
          return 0;
        }
        zusb_disconnect_device();
      }
    }
  }

  return -1;
}

static uint32_t ticks(void)
{
  return _iocs_ontime().sec;
}

/* Waits for the transfer of pipe to complete. Returns 0 on success. */
static int wait_pipe(int pipe)
{
  uint32_t start = ticks();
  uint16_t stat;

  while (1) {
    stat = zusb->stat;
    if (stat & ZUSB_STAT_ERROR) {
      break;
    }
    if (stat & ZUSB_STAT_PCOMPLETE(pipe)) {
      return 0;
    }
    if ((ticks() - start + 8640000) % 8640000 > ZUSBCOMM_TIMEOUT) {
      zusb_send_cmd(ZUSB_CMD_CANCELXFER(pipe));
      return -1;
    }
  }

  /* The device was replaced or removed: reconnect for the next request */
  int err = zusb->err & 0xff;
  if (!probing && (err == ZUSB_ENOTCONN || err == ZUSB_ENODEV)) {
    zusb_disconnect_device();
    connect_device(NULL, NULL);
  }
  return -1;
}

static int transfer(int pipe, size_t size)
{
  zusb_set_ep_region(pipe, zusbbuf, size);
  zusb->stat = 0xffff;
  zusb_send_cmd(ZUSB_CMD_SUBMITXFER(pipe));
  return wait_pipe(pipe);
}

static int send_request(int service, const uint8_t *wbuf, size_t wsize)
{
  size_t offset = 0;

  do {
    size_t n = wsize - offset;
    if (n > ZUSBCOMM_FRAGMENT) {
      n = ZUSBCOMM_FRAGMENT;
    }

    /* The header is four big-endian 16-bit words (docs/zusb-design.md) */
    uint16_t *h = (uint16_t *)zusbbuf;
    h[0] = service;
    h[1] = wsize;
    h[2] = offset;
    h[3] = n;
    memcpy(&zusbbuf[ZUSBCOMM_HEADER], &wbuf[offset], n);
    if (transfer(PIPE_OUT, ZUSBCOMM_HEADER + n) < 0) {
      return -1;
    }
    offset += n;
  } while (offset < wsize);

  return 0;
}

static int receive_response(uint8_t *rbuf, size_t rsize)
{
  size_t offset = 0;
  int empty = 0;

  while (offset < rsize) {
    size_t n = rsize - offset;
    if (n > ZUSBCOMM_FRAGMENT) {
      n = ZUSBCOMM_FRAGMENT;
    }
    if (transfer(PIPE_IN, n) < 0) {
      return -1;
    }

    size_t got = zusb->pcount[PIPE_IN];
    if (got == 0) {
      /* The device never sends an empty response, so this is the
       * zero-length packet that ended the previous response.
       */
      if (++empty > ZUSBCOMM_EMPTY_RETRY) {
        return -1;
      }
      continue;
    }

    memcpy(&rbuf[offset], zusbbuf, got);
    offset += got;
    if (got < n) {
      break;
    }
  }

  return 0;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int zusbcomm_connect_checked(bool (*validate)(void *), void *context)
{
  if (zusb_open_protected() < 0) {
    return -1;
  }
  zusb_opened = 1;

  probing = true;
  int result = connect_device(validate, context);
  probing = false;
  if (result < 0) {
    zusbcomm_disconnect();
    return -1;
  }

  return 0;
}

void zusbcomm_disconnect(void)
{
  if (zusb_opened) {
    zusb_disconnect_device();
    zusb_close();
    zusb_opened = 0;
    connected_device = 0;
  }
}

int zusbcomm_service(int service, void *wbuf, size_t wsize,
                     void *rbuf, size_t rsize)
{
  if (send_request(service, wbuf, wsize) < 0) {
    return -1;
  }
  return receive_response(rbuf, rsize);
}
