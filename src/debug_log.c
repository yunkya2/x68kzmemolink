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

#include "debug_log.h"
#include <string.h>

#ifdef PICO_ON_DEVICE
#include "pico/stdio.h"
#include "pico/stdio/driver.h"
#include "pico/critical_section.h"
#endif

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/


#ifdef PICO_ON_DEVICE
#define LOG_LOCK() critical_section_enter_blocking(&log_lock)
#define LOG_UNLOCK() critical_section_exit(&log_lock)
#else
#define LOG_LOCK() ((void)0)
#define LOG_UNLOCK() ((void)0)
#endif

/****************************************************************************
 * Private Data
 ****************************************************************************/

#ifdef PICO_ON_DEVICE
static critical_section_t log_lock;
#endif

static char text[ML_LOG_SIZE];
static size_t used;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

#ifdef PICO_ON_DEVICE
static void log_out_chars(const char *buffer, int length)
{
  if (length > 0) {
    ml_log_append(buffer, (size_t)length);
  }
}
#endif

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_log_append(const char *buffer, size_t length)
{
  LOG_LOCK();

  size_t available = sizeof(text) - used;
  if (length > available) {
    length = available;
  }

  memcpy(text + used, buffer, length);
  used += length;

  LOG_UNLOCK();
}

void ml_log_init(void)
{
#ifdef PICO_ON_DEVICE
  critical_section_init(&log_lock);
#endif

  memset(text, ' ', sizeof(text));
  used = 0;

#ifdef PICO_ON_DEVICE
  static stdio_driver_t log_driver = {
      .out_chars = log_out_chars,
  };

  stdio_set_driver_enabled(&log_driver, true);
#endif
}

void ml_log_read(uint32_t sector, uint8_t data[512])
{
  memset(data, 0, 512);
  if (sector >= ML_LOG_SIZE / 512) {
    return;
  }

  LOG_LOCK();
  memcpy(data, text + sector * 512, 512);
  LOG_UNLOCK();
}
