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

#include "tusb.h"
#include "pico/time.h"

#include "remote_disk.h"
#include "storage.h"
#include "zusb_comm.h"
#include "zusb_frame.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define ZUSB_DATA_MAX (ML_PAGE_DATA * ML_REMOTE_PAGES)

/* The X68000 sends the fragments of a request back to back. */
#define ZUSB_RX_TIMEOUT_MS 500
#define ZUSB_TX_TIMEOUT_MS 30000

#define ZUSB_ERROR_RESPONSE 0xff   /* _DOSE_ILGFNC */

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* Buffers are lent by remote_disk.c; the two transports are not used at once. */
static uint8_t *request;
static uint8_t *response;
static ml_zusb_rx rx;
static const uint8_t *tx_ptr;
static size_t tx_left;
static uint32_t rx_last_ms, tx_last_ms;
static bool service_pending;
static bool discard_result;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void begin_request(void)
{
  ml_remote_borrow_buffers(&request, &response);
  ml_zusb_rx_init(&rx, request, ZUSB_DATA_MAX);
}

static void start_response(const uint8_t *data, size_t size)
{
  tx_ptr = data;
  tx_left = size;
  tx_last_ms = to_ms_since_boot(get_absolute_time());
}

static void send_error(void)
{
  response[0] = ZUSB_ERROR_RESPONSE;
  start_response(response, 1);
}

/* Writes as much of the pending response as the TX FIFO accepts */
static void push_response(void)
{
  while (tx_left) {
    uint32_t n = tud_vendor_write(tx_ptr, tx_left);
    if (n == 0) {
      break;
    }
    tx_ptr += n;
    tx_left -= n;
    tx_last_ms = to_ms_since_boot(get_absolute_time());
  }
  tud_vendor_write_flush();
}

static void complete_request(int size)
{
  if (size <= 0 || size > ZUSB_DATA_MAX) {
    send_error();
  } else {
    start_response(response, (size_t)size);
  }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_zusb_reset(void)
{
  ml_zusb_rx_reset(&rx);
  tx_left = 0;
  discard_result = service_pending;
}

bool ml_zusb_buffers_busy(void)
{
  return service_pending || tx_left || ml_zusb_rx_busy(&rx);
}

void ml_zusb_poll(void)
{
  bool mounted = tud_vendor_mounted();
  if (!mounted) {
    ml_zusb_reset();
  }

  if (service_pending) {
    int size;
    if (!ml_storage_zusb_result(&size)) {
      return;
    }
    service_pending = false;
    if (discard_result) {
      return;
    }
    complete_request(size);
  }

  if (!mounted) {
    return;
  }

  uint32_t now = to_ms_since_boot(get_absolute_time());
  if (tx_left) {
    if (now - tx_last_ms >= ZUSB_TX_TIMEOUT_MS) {
      tx_left = 0;
    } else {
      push_response();
    }
    return;
  }

  uint8_t chunk[64];

  while (tud_vendor_available()) {
    if (!ml_zusb_rx_busy(&rx)) {
      begin_request();
    }
    size_t n = tud_vendor_read(chunk, sizeof(chunk));
    size_t used;
    int r = ml_zusb_rx_feed(&rx, chunk, n, &used);

    rx_last_ms = now;
    if (r == ML_ZUSB_RX_COMPLETE) {
      discard_result = false;
      service_pending = ml_storage_zusb_submit((uint8_t)rx.service, request,
                                               rx.total, response);
      ml_zusb_rx_reset(&rx);
      tud_vendor_read_flush();
      if (!service_pending) {
        send_error();
        push_response();
      }
      return;
    }
  }

  /* A request that stalls or broke the framing is answered with an error so
   * that the X68000 does not wait for the response forever.
   */
  if (ml_zusb_rx_busy(&rx) && now - rx_last_ms > ZUSB_RX_TIMEOUT_MS) {
    ml_zusb_rx_reset(&rx);
    begin_request();
    send_error();
    push_response();
  }
}
