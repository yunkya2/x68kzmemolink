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

#ifndef MEMOLINK_FLASH_RESET_SDK_STUBS_H
#define MEMOLINK_FLASH_RESET_SDK_STUBS_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stddef.h>
#include <stdint.h>

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

#define PICO_FLASH_SIZE_BYTES 8192
#define PICO_OK 0
#define __not_in_flash_func(name) name
#define ROM_FUNC_CONNECT_INTERNAL_FLASH 1
#define ROM_FUNC_FLASH_EXIT_XIP 2
#define ROM_FUNC_FLASH_RANGE_ERASE 3
#define ROM_FUNC_FLASH_FLUSH_CACHE 4
#define ROM_FUNC_FLASH_ENTER_CMD_XIP 5
#define ROM_FUNC_RESET_USB_BOOT 6
#define ROM_FUNC_REBOOT 7
#define REBOOT2_FLAG_REBOOT_TYPE_BOOTSEL 0x2
#define REBOOT2_FLAG_NO_RETURN_ON_SUCCESS 0x100

typedef int (*rom_reboot_fn)(uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*rom_connect_internal_flash_fn)(void);
typedef void (*rom_flash_exit_xip_fn)(void);
typedef void (*rom_flash_range_erase_fn)(uint32_t, size_t, uint32_t, uint8_t);
typedef void (*rom_flash_flush_cache_fn)(void);
typedef void (*rom_flash_enter_cmd_xip_fn)(void);
typedef void __attribute__((noreturn)) (*rom_reset_usb_boot_fn)(uint32_t, uint32_t);

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

void *rom_func_lookup_inline(unsigned code);
int flash_safe_execute(void (*callback)(void *), void *argument, unsigned timeout);

#endif
