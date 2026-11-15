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

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/flash.h"
#if PICO_RP2350
#include "boot/picoboot_constants.h"
#endif

#include "flash_reset.h"

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct erase_functions {
  rom_connect_internal_flash_fn connect;
  rom_flash_exit_xip_fn exit_xip;
  rom_flash_range_erase_fn erase;
  rom_flash_flush_cache_fn flush;
  rom_flash_enter_cmd_xip_fn enter_xip;
#if PICO_RP2350
  rom_reboot_fn reboot;
#else
  rom_reset_usb_boot_fn usb_boot;
#endif
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/* The executing firmware is erased too. No code or data may be fetched from
 * flash after leaving XIP. Function pointers and arguments live in SRAM;
 * all callees below are in the boot ROM. flash_safe_execute parks the other
 * core and disables interrupts before entering this callback.
 */
static void __not_in_flash_func(erase_all)(void *argument)
{
  const struct erase_functions *fn = argument;

  fn->connect();
  fn->exit_xip();
  fn->erase(0, PICO_FLASH_SIZE_BYTES, 65536, 0xd8);
  fn->flush();
  fn->enter_xip();
#if PICO_RP2350
  fn->reboot(REBOOT2_FLAG_REBOOT_TYPE_BOOTSEL | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS,
             10, 0, 0);
  /* A ROM error cannot return to the erased firmware. */
  while (1) {
  }
#else
  fn->usb_boot(0, 0);
#endif
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int ml_flash_erase_all(void)
{
  struct erase_functions fn = {
    .connect = (rom_connect_internal_flash_fn)rom_func_lookup_inline(ROM_FUNC_CONNECT_INTERNAL_FLASH),
    .exit_xip = (rom_flash_exit_xip_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_EXIT_XIP),
    .erase = (rom_flash_range_erase_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_RANGE_ERASE),
    .flush = (rom_flash_flush_cache_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_FLUSH_CACHE),
    .enter_xip = (rom_flash_enter_cmd_xip_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_ENTER_CMD_XIP),
#if PICO_RP2350
    .reboot = (rom_reboot_fn)rom_func_lookup_inline(ROM_FUNC_REBOOT),
#else
    .usb_boot = (rom_reset_usb_boot_fn)rom_func_lookup_inline(ROM_FUNC_RESET_USB_BOOT),
#endif
  };

  /* The successful callback jumps into the ROM and never returns. */
  flash_safe_execute(erase_all, &fn, 1000);
  return -1;
}
