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
#include "resident.h"
#include "../transport/transport.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static unsigned resident_calls;
static unsigned fresh_calls;
static int cleanup_result;
static void *freed;
static int restored_vector;
static void *restored_handler;
static struct dos_devheader before, resident, after;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int resident_close_all(void)
{
  assert(before.next == &resident);
  resident_calls++;
  return cleanup_result;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool ml_transport_try_lock(volatile uint8_t *lock)
{
  assert(!*lock);
  *lock = 1;
  return true;
}

void ml_transport_unlock(volatile uint8_t *lock)
{
  *lock = 0;
}

void ml_transport_close(struct ml_transport *transport)
{
  transport->channel = ML_TRANSPORT_CLOSED;
}

int do_close_all(void)
{
  fresh_calls++;
  return 0;
}

int _dos_print(const char *text)
{
  (void)text;
  return 0;
}

void *_dos_intvcs(int vector, void *handler)
{
  restored_vector = vector;
  restored_handler = handler;
  return NULL;
}

int _dos_mfree(void *block)
{
  assert(before.next == &after);
  freed = block;
  return 0;
}

int main(void)
{
  struct zinetd_data data = {
    .magic = ZINET_MAGIC,
    .memblock = &data,
    .vectno = 0x21,
    .oldvect = &after,
    .close_all = resident_close_all,
  };

  before.next = &resident;
  resident.next = &after;
  resident.data = &data;
  assert(!zi_unload(&before));
  assert(resident_calls == 1 && !fresh_calls);
  assert(freed == &data && restored_vector == 0x21 && restored_handler == &after);
  before.next = &resident;
  cleanup_result = -1;
  assert(zi_unload(&before) == 1 && before.next == &resident);
  assert(resident_calls == 2);
  data.magic--;
  assert(zi_unload(&before) == 1 && before.next == &resident);
  assert(resident_calls == 2);
  puts("zinetd unload calls the resident cleanup before detaching: PASS");
  return 0;
}
