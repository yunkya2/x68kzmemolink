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

#include "zusb_frame.h"

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static unsigned be16(const uint8_t *p)
{
  return ((unsigned)p[0] << 8) | p[1];
}

/* Returns false if the header does not continue the request being received */
static int accept_header(ml_zusb_rx *rx)
{
  unsigned service = be16(&rx->header[0]);
  unsigned total = be16(&rx->header[2]);
  unsigned offset = be16(&rx->header[4]);
  unsigned length = be16(&rx->header[6]);

  if (total == 0 || total > rx->bufsize || length == 0 ||
      length > ML_ZUSB_FRAGMENT_MAX || offset != rx->received ||
      offset + length > total) {
    return 0;
  }
  if (offset == 0) {
    rx->service = service;
    rx->total = total;
  } else if (service != rx->service || total != rx->total) {
    return 0;
  }

  rx->fragment_left = length;
  return 1;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_zusb_rx_init(ml_zusb_rx *rx, uint8_t *buf, size_t bufsize)
{
  rx->buf = buf;
  rx->bufsize = bufsize;
  ml_zusb_rx_reset(rx);
}

void ml_zusb_rx_reset(ml_zusb_rx *rx)
{
  rx->state = ML_ZUSB_RX_HEADER;
  rx->header_len = 0;
  rx->service = 0;
  rx->total = 0;
  rx->received = 0;
  rx->fragment_left = 0;
}

int ml_zusb_rx_busy(const ml_zusb_rx *rx)
{
  return rx->state == ML_ZUSB_RX_DISCARD || rx->header_len > 0 ||
         rx->received > 0;
}

int ml_zusb_rx_feed(ml_zusb_rx *rx, const uint8_t *data, size_t len,
                    size_t *used)
{
  size_t pos = 0;

  while (pos < len) {
    if (rx->state == ML_ZUSB_RX_DISCARD) {
      pos = len;
      break;
    }

    if (rx->state == ML_ZUSB_RX_HEADER) {
      size_t n = ML_ZUSB_HEADER_SIZE - rx->header_len;
      if (n > len - pos) {
        n = len - pos;
      }
      memcpy(&rx->header[rx->header_len], &data[pos], n);
      rx->header_len += n;
      pos += n;

      if (rx->header_len == ML_ZUSB_HEADER_SIZE) {
        rx->header_len = 0;
        if (!accept_header(rx)) {
          rx->state = ML_ZUSB_RX_DISCARD;
          *used = pos;
          return ML_ZUSB_RX_ERROR;
        }
        rx->state = ML_ZUSB_RX_DATA;
      }
      continue;
    }

    size_t n = rx->fragment_left;
    if (n > len - pos) {
      n = len - pos;
    }
    memcpy(&rx->buf[rx->received], &data[pos], n);
    rx->received += n;
    rx->fragment_left -= n;
    pos += n;

    if (rx->fragment_left == 0) {
      rx->state = ML_ZUSB_RX_HEADER;
      if (rx->received == rx->total) {
        *used = pos;
        return ML_ZUSB_RX_COMPLETE;
      }
    }
  }

  *used = pos;
  return ML_ZUSB_RX_MORE;
}
