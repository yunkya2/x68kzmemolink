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

#ifndef MEMOLINK_CONFIG_SDK_STUBS_H
#define MEMOLINK_CONFIG_SDK_STUBS_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stddef.h>
#include <stdint.h>

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

#define PICO_FLASH_SIZE_BYTES 8192
#define XIP_BASE ((uintptr_t)ml_test_flash)
#define PICO_OK 0
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)

typedef int *SemaphoreHandle_t;

/****************************************************************************
 * Public Data
 ****************************************************************************/

extern uint8_t ml_test_flash[PICO_FLASH_SIZE_BYTES];

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t handle, unsigned ticks);
int xSemaphoreGive(SemaphoreHandle_t handle);
void flash_range_erase(uint32_t offset, size_t length);
void flash_range_program(uint32_t offset, const uint8_t *data, size_t length);
int flash_safe_execute(void (*callback)(void *), void *argument, unsigned timeout);
void watchdog_reboot(unsigned pc, unsigned sp, unsigned delay);
void panic(const char *format, ...);

#endif
