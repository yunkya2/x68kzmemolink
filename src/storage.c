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

#include "storage.h"
#include "volume.h"
#include "remote_disk.h"
#include "service.h"
#include "ff.h"
#include "diskio.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "pico/time.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

/****************************************************************************
 * Private Types
 ****************************************************************************/

typedef struct {
  int id;
  uint32_t sector;
  uint8_t *data;
  bool write;
  int result;
} sd_request;

/****************************************************************************
 * Private Data
 ****************************************************************************/

static FATFS fs;
static FIL images[6];
static char names[6][ML_PATH_MAX];
static unsigned image_count;
static ml_volume volume;
static ml_volume early_volume;
static EventGroupHandle_t sd_initialized;
static bool usb_ready;
/* Storage readiness is published after initialization on the single-core scheduler. */
static volatile bool ready;
static bool card_failed;



static QueueHandle_t sd_queue;
static SemaphoreHandle_t sd_done;
static char ini[ML_INI_MAX];

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int open_image(void *ctx, const char *path, uint32_t *size)
{
  (void)ctx;

  for (unsigned i = 0; i < image_count; i++) {
    if (!strcasecmp(names[i], path)) {
      *size = f_size(&images[i]);
      return i;
    }
  }

  if (image_count == 6) {
    return -1;
  }

  printf("Opening SD HDS: %s\r\n", path);
  FIL *f = &images[image_count];
  FRESULT r = f_open(f, path, FA_READ | FA_WRITE);
  if (r != FR_OK) {
    printf("HDS open failed: FatFs=%u\r\n", r);
    return -1;
  }

  strcpy(names[image_count], path);
  *size = f_size(f);
  return image_count++;
}

static int sd_access(int id, uint32_t sector, uint8_t *data, bool write)
{
  if (id < 0 || id >= (int)image_count) {
    return -1;
  }
  if (card_failed || disk_status(0) != 0) {
    card_failed = true;
    return -1;
  }
  FIL *f = &images[id];
  UINT actual = 0;
  if ((uint64_t)sector * 512 + 512 > f_size(f)) {
    return -1;
  }
  FRESULT r = f_lseek(f, (FSIZE_t)sector * 512);
  if (r == FR_OK) {
    r = write ? f_write(f, data, 512, &actual) : f_read(f, data, 512, &actual);
  }
  if (r == FR_OK && actual == 512 && write) {
    r = f_sync(f);
  }
  if (r != FR_OK || actual != 512) {
    card_failed = true;
    printf("SD HDS I/O failed: FatFs=%u bytes=%u; reboot required\r\n", r,
           actual);
    return -1;
  }
  return 0;
}

/* The USB task is the sole request producer; buffers remain valid until completion. */
static int sd_submit(int id, uint32_t sector, uint8_t *data, bool write)
{
  sd_request request = {id, sector, data, write, -1};
  sd_request *pending = &request;
  if (!sd_queue || !ready) {
    return -1;
  }
  if (xQueueSend(sd_queue, &pending, portMAX_DELAY) != pdTRUE) {
    return -1;
  }
  xSemaphoreTake(sd_done, portMAX_DELAY);
  return request.result;
}

static int backend(void *ctx, int id, uint32_t sector, uint8_t *data,
                   bool write)
{
  (void)ctx;
  if (id == -3) {
    return write ? ml_remote_write(sector, data, ml_service_dispatch)
                 : ml_remote_read(sector, data, ml_remote_units());
  }
  return sd_submit(id, sector, data, write);
}

static bool sd_sync(void);

static void sd_task(void *unused)
{
  (void)unused;
#if MEMOLINK_USB_TRACE
  printf("T=%lu SD init begin\r\n", (unsigned long)to_ms_since_boot(get_absolute_time()));
#endif
  ml_storage_init();
#if MEMOLINK_USB_TRACE
  printf("T=%lu SD init end ready=%u\r\n", (unsigned long)to_ms_since_boot(get_absolute_time()), ready);
#endif
  xEventGroupSetBits(sd_initialized, 1);
  while (1) {
    sd_request *request;
    if (xQueueReceive(sd_queue, &request, pdMS_TO_TICKS(25)) == pdTRUE) {
      request->result = request->id == -1
                            ? (sd_sync() ? 0 : -1)
                            : sd_access(request->id, request->sector,
                                        request->data, request->write);
      xSemaphoreGive(sd_done);
    }
    ml_storage_poll();
  }
}

/* Publish the volume built from the first length bytes of ini. */
static bool setup_volume(size_t length, unsigned remote_id)
{
  if (!ml_volume_init_remote_id(&volume, ini, length, open_image, NULL,
                                remote_id)) {
    printf("Volume setup failed: %s\r\n", volume.error);
    for (unsigned i = 0; i < image_count; i++) {
      f_close(&images[i]);
    }
    image_count = 0;
    return false;
  }

  printf("Virtual FAT ready: %u HDS files, ID%u remote units=%u\r\n",
         image_count, remote_id, ml_remote_units());
  /* Early root entries must keep their names and cluster locations. */
  uint8_t root_expected[512], root_actual[512];
  for (unsigned i = 0; i < ML_CLUSTER_SECTORS; i++) {
    ml_volume_read(&early_volume, ML_DATA_START + i, root_expected, NULL, NULL);
    ml_volume_read(&volume, ML_DATA_START + i, root_actual, NULL, NULL);
    if (memcmp(root_expected, root_actual, sizeof(root_actual))) {
      puts("Virtual root changed during initialization");
      return false;
    }
  }
  ready = true;
  return true;
}

/* Keep the remote image available when no local images can be loaded. */
static bool use_default_ini(unsigned remote_id)
{
  printf("No SD HDS available: exposing ID%u only\r\n", remote_id);
  strcpy(ini, "[pscsi]\r\n");
  return setup_volume(strlen(ini), remote_id);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool ml_storage_start(void)
{
  static const char early_ini[] = "[pscsi]\r\n";
  if (!ml_volume_init(&early_volume, early_ini, sizeof(early_ini) - 1,
                      NULL, NULL)) {
    return false;
  }
  sd_initialized = xEventGroupCreate();
  sd_queue = xQueueCreate(1, sizeof(sd_request *));
  sd_done = xSemaphoreCreateBinary();
  if (!sd_initialized || !sd_queue || !sd_done) {
    return false;
  }
  usb_ready = xTaskCreate(sd_task, "sd", 4096, NULL, 1, NULL) == pdPASS;
  return usb_ready;
}

bool ml_storage_init(void)
{
  ready = false;
  card_failed = false;
  image_count = 0;

  if (disk_status(0) & STA_NODISK) {
    return use_default_ini(0);
  }

  FRESULT r = f_mount(&fs, "", 1);
  if (r != FR_OK) {
    printf("SD mount failed: FatFs=%u\r\n", r);
    return use_default_ini(6);
  }
  if (fs.fs_type != FS_FAT32) {
    puts("Only FAT32 cards supported in step1");
    return use_default_ini(6);
  }

  FIL file;
  UINT count;
  r = f_open(&file, "/X68000Z/pscsi.ini", FA_READ);
  if (r != FR_OK) {
    printf("pscsi.ini missing: FatFs=%u\r\n", r);
    return use_default_ini(6);
  }
  if (f_size(&file) >= sizeof(ini)) {
    f_close(&file);
    puts("pscsi.ini too large");
    return false;
  }

  UINT expected = f_size(&file);
  r = f_read(&file, ini, expected, &count);
  f_close(&file);
  if (r != FR_OK || count != expected) {
    puts("pscsi.ini read failed");
    return false;
  }

  return setup_volume(count, 6);
}

bool ml_storage_ready(void)
{
  return usb_ready;
}

void ml_storage_poll(void)
{
  if (ready && image_count && !card_failed && disk_status(0) != 0) {
    card_failed = true;
    puts("SD removed: local handles invalid; reboot required");
  }
}

int ml_storage_read(uint32_t lba, uint8_t data[512])
{
  if (lba == 0 || lba == 6 ||
      (lba >= ML_DATA_START && lba < ML_DATA_START + ML_CLUSTER_SECTORS)) {
    return ml_volume_read(&early_volume, lba, data, NULL, NULL);
  }
#if MEMOLINK_USB_TRACE
  bool waiting = !(xEventGroupGetBits(sd_initialized) & 1);
  uint32_t wait_start = to_ms_since_boot(get_absolute_time());
  if (waiting) {
    printf("T=%lu SD wait begin lba=%lu\r\n", (unsigned long)wait_start, (unsigned long)lba);
  }
#endif
  xEventGroupWaitBits(sd_initialized, 1, pdFALSE, pdTRUE, portMAX_DELAY);
#if MEMOLINK_USB_TRACE
  if (waiting) {
    uint32_t now = to_ms_since_boot(get_absolute_time());
    printf("T=%lu SD wait end lba=%lu wait_ms=%lu\r\n", (unsigned long)now,
           (unsigned long)lba, (unsigned long)(now - wait_start));
  }
#endif
  return ready ? ml_volume_read(&volume, lba, data, backend, NULL) : -1;
}

int ml_storage_write(uint32_t lba, uint8_t data[512])
{
  xEventGroupWaitBits(sd_initialized, 1, pdFALSE, pdTRUE, portMAX_DELAY);
  return ready ? ml_volume_write(&volume, lba, data, backend, NULL) : -1;
}

static bool sd_sync(void)
{
  if (!ready || (image_count && (card_failed || disk_status(0) != 0))) {
    return false;
  }
  for (unsigned i = 0; i < image_count; i++) {
    if (f_sync(&images[i]) != FR_OK) {
      card_failed = true;
      return false;
    }
  }
  return true;
}

bool ml_storage_sync(void)
{
  xEventGroupWaitBits(sd_initialized, 1, pdFALSE, pdTRUE, portMAX_DELAY);
  return sd_submit(-1, 0, NULL, false) == 0;
}
