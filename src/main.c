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

#include <stdio.h>
#include "pico/stdlib.h"
#include "tusb.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "storage.h"
#include "remote_disk.h"
#include "service.h"
#include "main.h"
#include "vd_scsi.h"

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void usb_task(void *unused)
{
  (void)unused;

  gpio_init(27);
  gpio_set_dir(27, GPIO_IN);
  gpio_pull_up(27);
  vTaskDelay(pdMS_TO_TICKS(25));

  puts("MemoLink: mounting /X68000Z/pscsi.ini");
  ml_storage_init();

  remote_sem = xSemaphoreCreateMutex();
  if (!remote_sem) {
    panic("Remote mutex allocation failed");
  }

  ml_service_init();
  if (ml_service_register(VD_SERVICE_REMOTE, ml_remote_drive_service)) {
    panic("Service registration failed");
  }

  BaseType_t created =
      xTaskCreate(ml_network_task, "network", 2048, NULL, 1, NULL);
  if (created != pdPASS) {
    panic("Task allocation failed");
  }

  tusb_init(0, NULL);
  TickType_t diagnostic_tick = xTaskGetTickCount();

  while (1) {
    ml_storage_poll();
    tud_task_ext(0, false);
#if MEMOLINK_USB_TRACE
    if (xTaskGetTickCount() - diagnostic_tick >= pdMS_TO_TICKS(5000)) {
      extern volatile uint32_t ml_usb_reads, ml_usb_writes, ml_usb_last_lba;
      printf("USB alive: read=%lu write=%lu last=%lu stack=%lu\r\n",
             (unsigned long)ml_usb_reads, (unsigned long)ml_usb_writes,
             (unsigned long)ml_usb_last_lba,
             (unsigned long)uxTaskGetStackHighWaterMark(NULL));
      diagnostic_tick = xTaskGetTickCount();
    }
#endif
    taskYIELD();
  }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int main(void)
{
  stdio_init_all();
  BaseType_t created = xTaskCreate(usb_task, "usb_sd", 4096, NULL, 1, NULL);
  if (created != pdPASS) {
    panic("Task allocation failed");
  }
  vTaskStartScheduler();
  return 0;
}
