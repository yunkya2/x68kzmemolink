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
#include "usb_msc.h"
#include "debug_log.h"
#include "zusb_comm.h"
#include "remote_disk.h"
#include "service.h"
#include "net_service.h"
#include "mimic_bridge.h"
#include "main.h"
#include "config_file.h"
#include "config_file.h"
#include "vd_scsi.h"
#include "memolink_version.h"

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void usb_task(void *unused)
{
  (void)unused;

#ifndef MEMOLINK_NO_SD
  gpio_init(27);
  gpio_set_dir(27, GPIO_IN);
  gpio_pull_up(27);
  vTaskDelay(pdMS_TO_TICKS(25));

  puts("MemoLink: mounting /X68000Z/pscsi.ini");
  /* The board LED is on the CYW43, including when using only the SD card. */
  ml_network_ensure_wifi_init();
#endif


  remote_sem = xSemaphoreCreateMutex();
  if (!remote_sem) {
    panic("Remote mutex allocation failed");
  }

  ml_service_init();
  if (ml_service_register(VD_SERVICE_REMOTE, ml_remote_drive_service)) {
    panic("Service registration failed");
  }
  if (ml_service_register(VD_SERVICE_NET, ml_net_service)) {
    panic("Service registration failed");
  }

  if (!ml_net_start()) {
    panic("Network service task allocation failed");
  }
  const bool mimic_enabled = ml_config_mimic_enabled(ml_config_get());
  if (mimic_enabled && !ml_mimic_init()) {
    panic("Mimic BLE bridge initialization failed");
  }

  BaseType_t created =
      xTaskCreate(ml_network_task, "network", 2048, NULL, 1, NULL);
  if (created != pdPASS) {
    panic("Task allocation failed");
  }

  if (!ml_storage_start()) {
    panic("SD task allocation failed");
  }

#if MEMOLINK_USB_TRACE
  printf("T=%lu USB init\r\n", (unsigned long)to_ms_since_boot(get_absolute_time()));
#endif
  tusb_init(0, NULL);
  TickType_t diagnostic_tick = xTaskGetTickCount();

  while (1) {
    tud_task_ext(0, false);
    if (mimic_enabled) {
      ml_mimic_poll();
    }
    if (!ml_msc_remote_write_pending()) {
      ml_zusb_poll();
    }
#if MEMOLINK_USB_TRACE
    if (xTaskGetTickCount() - diagnostic_tick >= pdMS_TO_TICKS(1000)) {
      extern volatile uint32_t ml_usb_reads, ml_usb_writes, ml_usb_last_lba;
      extern volatile uint32_t ml_usb_root_ms, ml_usb_config_ms;
      printf("BENCH new T=%lu cfg=%lu root=%lu reads=%lu writes=%lu last=%lu\r\n",
             (unsigned long)to_ms_since_boot(get_absolute_time()),
             (unsigned long)ml_usb_config_ms, (unsigned long)ml_usb_root_ms,
             (unsigned long)ml_usb_reads, (unsigned long)ml_usb_writes,
             (unsigned long)ml_usb_last_lba);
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
  ml_log_init();
  printf("MemoLink-Z version %s (%s)\n", GIT_REPO_VERSION, MEMOLINK_BOARD);
  ml_config_init();
  BaseType_t created = xTaskCreate(usb_task, "usb_sd", 4096, NULL, 1, NULL);
  if (created != pdPASS) {
    panic("Task allocation failed");
  }
  vTaskStartScheduler();
  return 0;
}
