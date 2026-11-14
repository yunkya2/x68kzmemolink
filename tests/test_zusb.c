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

#include "zusb_frame.h"

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static size_t make_fragment(uint8_t *out, unsigned service, unsigned total,
                            unsigned offset, const uint8_t *data,
                            unsigned length)
{
  out[0] = service >> 8;
  out[1] = service;
  out[2] = total >> 8;
  out[3] = total;
  out[4] = offset >> 8;
  out[5] = offset;
  out[6] = length >> 8;
  out[7] = length;
  memcpy(&out[8], &data[offset], length);
  return 8 + length;
}

/* Feeds the stream in pieces of step bytes (as the 64-byte USB reads do) */
static int feed_all(ml_zusb_rx *rx, const uint8_t *stream, size_t len,
                    size_t step, size_t *consumed)
{
  size_t pos = 0;
  int r = ML_ZUSB_RX_MORE;

  while (pos < len && r == ML_ZUSB_RX_MORE) {
    size_t n = len - pos < step ? len - pos : step;
    size_t used;
    r = ml_zusb_rx_feed(rx, &stream[pos], n, &used);
    pos += used;
  }
  *consumed = pos;
  return r;
}

static void test_fragments(void)
{
  static uint8_t data[15872], stream[16 * 1024], buf[15872];
  ml_zusb_rx rx;
  size_t len = 0, used;

  for (unsigned i = 0; i < sizeof(data); i++) {
    data[i] = (uint8_t)(i * 7 + 1);
  }
  for (unsigned off = 0; off < sizeof(data); off += ML_ZUSB_FRAGMENT_MAX) {
    unsigned n = sizeof(data) - off < ML_ZUSB_FRAGMENT_MAX
                     ? sizeof(data) - off : ML_ZUSB_FRAGMENT_MAX;
    len += make_fragment(&stream[len], 1, sizeof(data), off, data, n);
  }

  static const size_t steps[] = {1, 3, 64, 100, 4096, sizeof(stream)};
  for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
    ml_zusb_rx_init(&rx, buf, sizeof(buf));
    assert(feed_all(&rx, stream, len, steps[i], &used) == ML_ZUSB_RX_COMPLETE);
    assert(used == len);
    assert(rx.service == 1 && rx.total == sizeof(data));
    assert(!memcmp(buf, data, sizeof(data)));

    ml_zusb_rx_reset(&rx);
    assert(!ml_zusb_rx_busy(&rx));
  }
}

static void test_single_and_partial(void)
{
  uint8_t data[4] = {1, 2, 3, 4}, frame[16], buf[64];
  ml_zusb_rx rx;
  size_t len = make_fragment(frame, 0, 4, 0, data, 4), used;

  ml_zusb_rx_init(&rx, buf, sizeof(buf));
  assert(ml_zusb_rx_feed(&rx, frame, len - 1, &used) == ML_ZUSB_RX_MORE);
  assert(ml_zusb_rx_busy(&rx));
  assert(ml_zusb_rx_feed(&rx, &frame[len - 1], 1, &used) ==
         ML_ZUSB_RX_COMPLETE && used == 1);
  assert(rx.service == 0 && rx.total == 4 && !memcmp(buf, data, 4));
}

static void expect_error(const uint8_t *stream, size_t len)
{
  uint8_t buf[64];
  ml_zusb_rx rx;
  size_t used;

  ml_zusb_rx_init(&rx, buf, sizeof(buf));
  assert(ml_zusb_rx_feed(&rx, stream, len, &used) == ML_ZUSB_RX_ERROR);

  /* Everything after the error is ignored until reset */
  assert(ml_zusb_rx_feed(&rx, stream, len, &used) == ML_ZUSB_RX_MORE);
  assert(ml_zusb_rx_busy(&rx));
  ml_zusb_rx_reset(&rx);
  assert(!ml_zusb_rx_busy(&rx));
}

static void test_errors(void)
{
  uint8_t data[64] = {0}, f[80], g[80];
  size_t n;

  /* total is zero / larger than the buffer / smaller than the fragment */
  n = make_fragment(f, 1, 0, 0, data, 0);
  f[7] = 1;
  expect_error(f, 8);
  n = make_fragment(f, 1, 65, 0, data, 10);
  expect_error(f, n);
  n = make_fragment(f, 1, 8, 0, data, 10);
  expect_error(f, n);

  /* zero-length fragment */
  n = make_fragment(f, 1, 10, 0, data, 0);
  expect_error(f, n);

  /* the first fragment does not start at offset 0 */
  n = make_fragment(f, 1, 20, 10, data, 10);
  expect_error(f, n);

  /* the second fragment skips data, or changes service / total */
  size_t a = make_fragment(f, 1, 20, 0, data, 10);
  size_t b = make_fragment(g, 1, 20, 12, data, 8);
  memcpy(&f[a], g, b);
  expect_error(f, a + b);
  b = make_fragment(g, 2, 20, 10, data, 10);
  memcpy(&f[a], g, b);
  expect_error(f, a + b);
  b = make_fragment(g, 1, 21, 10, data, 10);
  memcpy(&f[a], g, b);
  expect_error(f, a + b);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int main(void)
{
  test_fragments();
  test_single_and_partial();
  test_errors();
  puts("ZUSB frame parser: PASS");
  return 0;
}
