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

#ifndef MEMOLINK_ZUSB_FRAME_H
#define MEMOLINK_ZUSB_FRAME_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdint.h>
#include <stddef.h>

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

/* Request fragment header: four big-endian 16-bit fields.
 *   0: service ID
 *   2: total length of the request data
 *   4: offset of this fragment in the request data
 *   6: length of this fragment
 * The fragment data follows the header. See docs/zusb-design.md.
 */
#define ML_ZUSB_HEADER_SIZE 8

/* Largest fragment data the X68000 sends in one bulk OUT transfer */
#define ML_ZUSB_FRAGMENT_MAX 3840

enum ml_zusb_rx_state {
  ML_ZUSB_RX_HEADER,
  ML_ZUSB_RX_DATA,
  ML_ZUSB_RX_DISCARD
};

enum ml_zusb_rx_result {
  ML_ZUSB_RX_MORE = 0,
  ML_ZUSB_RX_COMPLETE = 1,
  ML_ZUSB_RX_ERROR = -1
};

typedef struct {
  uint8_t *buf;
  size_t bufsize;
  uint8_t header[ML_ZUSB_HEADER_SIZE];
  unsigned header_len;
  enum ml_zusb_rx_state state;
  unsigned service;
  unsigned total;
  unsigned received;
  unsigned fragment_left;
} ml_zusb_rx;

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

void ml_zusb_rx_init(ml_zusb_rx *rx, uint8_t *buf, size_t bufsize);

/* Discards the request being received and waits for a new header */
void ml_zusb_rx_reset(ml_zusb_rx *rx);

/* True when a request is partly received (or being discarded) */
int ml_zusb_rx_busy(const ml_zusb_rx *rx);

/* Consumes the byte stream of the bulk OUT pipe. Stops at the byte that
 * completes a request (ML_ZUSB_RX_COMPLETE, then rx->service, rx->total and
 * rx->buf are valid; call ml_zusb_rx_reset afterwards) or at a protocol error
 * (ML_ZUSB_RX_ERROR; the rest of the stream is ignored until the next reset).
 * *used is the number of bytes consumed.
 */
int ml_zusb_rx_feed(ml_zusb_rx *rx, const uint8_t *data, size_t len,
                    size_t *used);

#endif
