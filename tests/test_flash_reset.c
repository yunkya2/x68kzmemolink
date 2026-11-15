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
#include <stdbool.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "flash_reset_sdk_stubs.h"
#include "flash_reset.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static jmp_buf rom_boot;
static unsigned lookup_count, step;
static bool fail_safe, safe_zone;
static unsigned char flash_image[PICO_FLASH_SIZE_BYTES];

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void connect_flash(void)
{
  assert(safe_zone && lookup_count == 6 && step++ == 0);
}

static void exit_xip(void)
{
  assert(step++ == 1);
}

static void erase_flash(uint32_t offset, size_t length, uint32_t block_size,
                         uint8_t command)
{
  assert(step++ == 2 && offset == 0 && length == sizeof(flash_image));
  assert(block_size == 65536 && command == 0xd8);
  memset(flash_image, 0xff, length);
}

static void flush_cache(void)
{
  assert(step++ == 3);
}

static void enter_xip(void)
{
  assert(step++ == 4);
}

static void __attribute__((noreturn)) usb_boot(uint32_t gpio, uint32_t mask)
{
  assert(step++ == 5 && !gpio && !mask && safe_zone);
  longjmp(rom_boot, 1);
}

#if PICO_RP2350
static int reboot_usb(uint32_t flags, uint32_t delay, uint32_t p0, uint32_t p1)
{
  assert(flags == (REBOOT2_FLAG_REBOOT_TYPE_BOOTSEL | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS));
  assert(delay == 10 && !p0 && !p1);
  usb_boot(0, 0);
}
#endif

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void *rom_func_lookup_inline(unsigned code)
{
  assert(!safe_zone);
  lookup_count++;
  switch (code) {
  case ROM_FUNC_CONNECT_INTERNAL_FLASH:
    return connect_flash;
  case ROM_FUNC_FLASH_EXIT_XIP:
    return exit_xip;
  case ROM_FUNC_FLASH_RANGE_ERASE:
    return erase_flash;
  case ROM_FUNC_FLASH_FLUSH_CACHE:
    return flush_cache;
  case ROM_FUNC_FLASH_ENTER_CMD_XIP:
    return enter_xip;
#if PICO_RP2350
  case ROM_FUNC_REBOOT:
    return reboot_usb;
#else
  case ROM_FUNC_RESET_USB_BOOT:
    return usb_boot;
#endif
  default:
    assert(!"Unknown ROM function");
    return NULL;
  }
}

int flash_safe_execute(void (*callback)(void *), void *argument, unsigned timeout)
{
  assert(timeout == 1000);
  if (fail_safe) {
    return -1;
  }
  safe_zone = true;
  callback(argument);
  assert(!"Successful full erase must not return to flash");
  return 0;
}

int main(void)
{
  fail_safe = true;
  assert(ml_flash_erase_all() == -1 && !step);
  lookup_count = 0;
  fail_safe = false;
  memset(flash_image, 0x55, sizeof(flash_image));
  if (!setjmp(rom_boot)) {
    ml_flash_erase_all();
    assert(!"Must enter USB boot");
  }
  assert(step == 6);
  for (size_t i = 0; i < sizeof(flash_image); i++) {
    assert(flash_image[i] == 0xff);
  }
  puts("full flash erase / ROM USB boot / safe entry failure: PASS");
  return 0;
}
