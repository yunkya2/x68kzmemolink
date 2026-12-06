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
#include "debug_log.h"
#include "remote_disk.h"
#include "service.h"
#include "config_file.h"
#include "flash_reset.h"
#include "main.h"
#ifndef MEMOLINK_NO_SD
#include "ff.h"
#include "diskio.h"
#endif

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "pico/time.h"
#include "pico/cyw43_arch.h"
#include "hardware/watchdog.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* config.txt is applied when the host has not written it for this long */
#define CONFIG_IDLE_MS 2000
#define ACCESS_LED_HOLD_MS 100
#define CONFIG_SEMAPHORE_WAIT_MS 15000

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

#ifndef MEMOLINK_NO_SD
static FATFS fs;
static FIL images[ML_IMAGE_MAX];
static bool read_only[ML_IMAGE_MAX];
static char names[ML_IMAGE_MAX][ML_PATH_MAX];
static unsigned image_count;
#endif

static ml_volume volume;
static uint8_t early_boot[512];
static uint8_t early_root[512];
static EventGroupHandle_t sd_initialized;
static bool usb_ready;
/* Storage readiness is published after initialization on the single-core scheduler. */
static volatile bool ready;
#ifndef MEMOLINK_NO_SD
static bool card_failed;
static bool card_mounted;



#endif

static QueueHandle_t sd_queue;
#ifndef MEMOLINK_NO_SD
static SemaphoreHandle_t sd_done;
#endif
/* The USB task queues at most one remote I/O job across both transports. */
static SemaphoreHandle_t remote_job_done;
static sd_request remote_write;
static uint8_t remote_write_data[512];
static bool remote_write_pending;
/* Queue token and arguments for a ZUSB service using the shared remote buffers. */
static sd_request zusb_job;
static struct {
  uint8_t service;
  uint8_t *request;
  size_t size;
  uint8_t *response;
} zusb_call;
#ifndef MEMOLINK_NO_SD
static char ini[ML_INI_MAX];
static char scsi_ini[ML_INI_MAX];

#endif

/* Contents of config.txt as the host sees them */
static char config_text[ML_CONFIG_TXT_MAX];
static volatile int erase_pending;
static volatile uint32_t erase_written_ms;
static volatile bool config_dirty;
static volatile uint32_t config_written_ms;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

#ifndef MEMOLINK_NO_SD
static int open_image(void *ctx, const char *path, uint32_t *size)
{
  (void)ctx;

  for (unsigned i = 0; i < image_count; i++) {
    if (!strcasecmp(names[i], path)) {
      *size = f_size(&images[i]);
      return i;
    }
  }

  if (image_count == ML_IMAGE_MAX) {
    return -1;
  }

  FILINFO info;
  FRESULT stat = f_stat(path, &info);
  if (stat == FR_NO_FILE || stat == FR_NO_PATH) {
    return -2;
  }
  if (stat != FR_OK || (info.fattrib & AM_DIR)) {
    return -1;
  }
  printf("Opening SD HDS: %s\r\n", path);
  FIL *f = &images[image_count];
  read_only[image_count] = (info.fattrib & AM_RDO) != 0;
  FRESULT r = f_open(f, path, read_only[image_count] ? FA_READ : FA_READ | FA_WRITE);
  if (r == FR_DENIED || r == FR_WRITE_PROTECTED) {
    r = f_open(f, path, FA_READ);
    read_only[image_count] = true;
  }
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
  FSIZE_t offset = (FSIZE_t)sector * 512;
  if (offset >= f_size(f)) {
    return -1;
  }
  if (write && read_only[id]) {
    return -2;
  }
  UINT amount = f_size(f) - offset < 512 ? f_size(f) - offset : 512;
  if (!write) {
    memset(data, 0, 512);
  }
  FRESULT r = f_lseek(f, offset);
  if (r == FR_OK) {
    r = write ? f_write(f, data, amount, &actual) : f_read(f, data, amount, &actual);
  }
  if (r == FR_OK && actual == amount && write) {
    r = f_sync(f);
  }
  if (r != FR_OK || actual != amount) {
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

#endif

static int submit_remote_write(uint32_t sector, const uint8_t data[512])
{
  sd_request *pending = &remote_write;
  memcpy(remote_write_data, data, sizeof(remote_write_data));
  remote_write = (sd_request){ -3, sector, remote_write_data, true, -1 };
  if (xQueueSend(sd_queue, &pending, 0) != pdTRUE) {
    return -1;
  }
  remote_write_pending = true;
  return ML_STORAGE_WRITE_PENDING;
}

static int backend(void *ctx, int id, uint32_t sector, uint8_t *data,
                   bool write)
{
  (void)ctx;
  if (id == ML_BACKEND_ERASE_CONFIG || id == ML_BACKEND_ERASE_ALL) {
    if (write) {
      /* A full erase takes precedence if both maintenance files are saved. */
      if (erase_pending != ML_BACKEND_ERASE_ALL) {
        erase_pending = id;
      }
      erase_written_ms = to_ms_since_boot(get_absolute_time());
    }
    return 0;
  }
  if (id == -5) {
    if (!write) {
      ml_log_read(sector, data);
    }
    return 0;
  }
  if (id == -6) {
    if (sector * 512 >= sizeof(config_text)) {
      return 0;
    }
    if (write) {
      memcpy(config_text + sector * 512, data, 512);
      config_written_ms = to_ms_since_boot(get_absolute_time());
      config_dirty = true;
    } else {
      memcpy(data, config_text + sector * 512, 512);
    }
    return 0;
  }
  if (id == -3) {
    if (!write) {
      return ml_remote_read(sector, data, ml_remote_units());
    }
    return submit_remote_write(sector, data);
  }
#ifndef MEMOLINK_NO_SD
  return sd_submit(id, sector, data, write);
#else
  return -1;
#endif
}

#ifndef MEMOLINK_NO_SD
static bool sd_sync(void);
#endif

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
  bool access_led_on = false;
  TickType_t access_finished = 0;
  while (1) {
    sd_request *request;
    if (xQueueReceive(sd_queue, &request, pdMS_TO_TICKS(25)) == pdTRUE) {
      if (!access_led_on && ml_network_wifi_initialized()) {
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, true);
        access_led_on = true;
      }
      if (request == &remote_write) {
        request->result = ml_remote_write(request->sector, request->data, ml_service_dispatch);
        xSemaphoreGive(remote_job_done);
      } else if (request == &zusb_job) {
        request->result = ml_service_dispatch_zusb(zusb_call.service, zusb_call.request,
                                                  zusb_call.size, zusb_call.response);
        xSemaphoreGive(remote_job_done);
#ifndef MEMOLINK_NO_SD
      } else {
        request->result = request->id == -1
                              ? (sd_sync() ? 0 : -1)
                              : sd_access(request->id, request->sector,
                                          request->data, request->write);
        xSemaphoreGive(sd_done);
#endif
      }
      access_finished = xTaskGetTickCount();
    }
    if (access_led_on &&
        xTaskGetTickCount() - access_finished >= pdMS_TO_TICKS(ACCESS_LED_HOLD_MS)) {
      cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, false);
      access_led_on = false;
    }
    ml_storage_poll();
  }
}

static void apply_erase(void)
{
  if (remote_sem &&
      xSemaphoreTake(remote_sem, pdMS_TO_TICKS(CONFIG_SEMAPHORE_WAIT_MS)) != pdTRUE) {
    return;
  }

  int action = erase_pending;
  erase_pending = 0;
  config_dirty = false;
  int result = action == ML_BACKEND_ERASE_ALL ? ml_flash_erase_all() :
                                                ml_config_flash_clear();
  if (result != 0) {
    puts("Flash erase failed");
    if (remote_sem) {
      xSemaphoreGive(remote_sem);
    }
    return;
  }

  puts("Settings erased; restarting");
  watchdog_reboot(0, 0, 100);
  while (1) {
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

/* Applies config.txt the host has written: saves it to flash and restarts */
static void apply_config(void)
{
  struct ml_config next;
  const char *error;
  size_t length = volume.config_size;

  config_dirty = false;
  if (length > sizeof(config_text)) {
    puts("config.txt ignored: too large");
    return;
  }
  if (!ml_config_from_text(config_text, length, ml_config_get(), &next, &error)) {
    printf("config.txt ignored: %s\r\n", error);
    return;
  }
  if (!memcmp(&next, ml_config_get(), sizeof(next))) {
    return;
  }

  /* Do not stop SMB access halfway through a request */
  if (remote_sem &&
      xSemaphoreTake(remote_sem, pdMS_TO_TICKS(CONFIG_SEMAPHORE_WAIT_MS)) != pdTRUE) {
    puts("config.txt not saved: remote access is busy");
    config_dirty = true;
    return;
  }

  if (ml_config_flash_save(&next) != 0) {
    puts("config.txt not saved: flash write failed");
    if (remote_sem) {
      xSemaphoreGive(remote_sem);
    }
    return;
  }

  puts("config.txt saved; restarting");
  watchdog_reboot(0, 0, 100);
  while (1) {
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

/* Converts a lowercase/uppercase 8.3 name to a directory entry name. */
#ifndef MEMOLINK_NO_SD
static bool short_name(const char *file, char name[11], uint8_t *lowercase)
{
  const char *dot = strrchr(file, '.');
  size_t base = dot ? (size_t)(dot - file) : strlen(file);
  size_t ext = dot ? strlen(dot + 1) : 0;
  bool lower = false, upper = false;
  if (!base || base > 8 || ext > 3) {
    return false;
  }

  memset(name, ' ', 11);
  for (size_t i = 0; file[i]; i++) {
    char c = file[i];
    if (&file[i] == dot) {
      continue;
    }
    if (c >= 'a' && c <= 'z') {
      lower = true;
      c -= 'a' - 'A';
    } else if (c >= 'A' && c <= 'Z') {
      upper = true;
    } else if (!((c >= '0' && c <= '9') || c == '_' || c == '-')) {
      return false;
    }
    name[dot && &file[i] > dot ? 8 + (&file[i] - dot - 1) : i] = c;
  }
  if (lower && upper) {
    return false;
  }
  *lowercase = lower ? 0x18 : 0;
  return true;
}

/* Shows other *.ini files in /X68000Z read-only; unusable ones are skipped. */
static void add_extra_inis(void)
{
  DIR dir;
  FILINFO info;
  unsigned added = 0;
  if (f_opendir(&dir, "/X68000Z") != FR_OK) {
    return;
  }

  while (added < ML_EXTRA_INI_MAX && f_readdir(&dir, &info) == FR_OK &&
         info.fname[0]) {
    size_t n = strlen(info.fname);
    char name[11], path[ML_PATH_MAX];
    uint8_t lowercase;
    if ((info.fattrib & (AM_DIR | AM_HID | AM_SYS)) || n < 5 ||
        strcasecmp(info.fname + n - 4, ".ini") ||
        !strcasecmp(info.fname, "pscsi.ini") ||
        !strcasecmp(info.fname, "scsi.ini") ||
        !short_name(info.fname, name, &lowercase)) {
      continue;
    }

    uint32_t size;
    snprintf(path, sizeof(path), "/X68000Z/%s", info.fname);
    int handle = open_image(NULL, path, &size);
    if (handle < 0) {
      continue;
    }
    read_only[handle] = true;
    if (ml_volume_add_x68000z_file(&volume, name, lowercase, handle, size)) {
      added++;
    }
  }
  f_closedir(&dir);
}

#endif

static bool setup_volume(const char *pseudo_ini, size_t length, const char *native_ini,
                         size_t native_length, ml_open_fn open, unsigned remote_id)
{
  memset(config_text, 0, sizeof(config_text));
  size_t config_size = ml_config_to_text(ml_config_get(), config_text,
                                         sizeof(config_text));
  if (!ml_volume_init_pair_config_remote_id(&volume, pseudo_ini, length, native_ini,
                                              native_length, open, NULL,
                                              config_size, remote_id)) {
    printf("Volume setup failed: %s\r\n", volume.error);
#ifndef MEMOLINK_NO_SD
    for (unsigned i = 0; i < image_count; i++) {
      f_close(&images[i]);
    }
    image_count = 0;
#endif
    return false;
  }

#ifndef MEMOLINK_NO_SD
  if (card_mounted) {
    add_extra_inis();
  }

  printf("Virtual FAT ready: %u HDS files, ID%u remote units=%u\r\n",
         image_count, remote_id, ml_remote_units());
#else
  printf("Virtual FAT ready: ID%u remote units=%u\r\n", remote_id, ml_remote_units());
#endif
  /* Early root entries must keep their names and cluster locations. */
  uint8_t root_expected[512], root_actual[512];
  for (unsigned i = 0; i < ML_CLUSTER_SECTORS; i++) {
    memset(root_expected, 0, sizeof(root_expected));
    if (i == 0) {
      memcpy(root_expected, early_root, sizeof(root_expected));
    }
    ml_volume_read(&volume, ML_DATA_START + i, root_actual, NULL, NULL);
    if (memcmp(root_expected, root_actual, sizeof(root_actual))) {
      puts("Virtual root changed during initialization");
      return false;
    }
  }
  ready = true;
  return true;
}

#ifndef MEMOLINK_NO_SD
/* Without a usable card or pscsi.ini, still expose ID6 (the remote image). */
static bool use_default_ini(unsigned remote_id)
{
  printf("No SD HDS available: exposing ID%u only\r\n", remote_id);
  strcpy(ini, "[pscsi]\r\n");
  return setup_volume(ini, strlen(ini), NULL, 0, open_image, remote_id);
}

/* 0: absent, 1: loaded, -1: invalid or unreadable. */
static int read_ini(const char *path, char text[ML_INI_MAX], size_t *length)
{
  FIL file;
  *length = 0;
  FRESULT r = f_open(&file, path, FA_READ);
  if (r == FR_NO_FILE || r == FR_NO_PATH) {
    return 0;
  }
  if (r != FR_OK) {
    printf("INI open failed: %s FatFs=%u\r\n", path, r);
    return -1;
  }
  UINT expected = f_size(&file), actual;
  if (f_size(&file) >= ML_INI_MAX) {
    f_close(&file);
    return -1;
  }
  r = f_read(&file, text, expected, &actual);
  FRESULT closed = f_close(&file);
  if (r != FR_OK || closed != FR_OK || actual != expected) {
    printf("INI read failed: %s\r\n", path);
    return -1;
  }
  text[actual] = 0;
  *length = actual;
  return 1;
}

#endif

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool ml_storage_start(void)
{
  static const char early_ini[] = "[pscsi]\r\n";
  memset(config_text, 0, sizeof(config_text));
  size_t config_size = ml_config_to_text(ml_config_get(), config_text,
                                         sizeof(config_text));
  if (!ml_volume_init_config(&volume, early_ini, sizeof(early_ini) - 1,
                             NULL, NULL, config_size)) {
    return false;
  }
  ml_volume_read(&volume, 0, early_boot, NULL, NULL);
  ml_volume_read(&volume, ML_DATA_START, early_root, NULL, NULL);
  sd_initialized = xEventGroupCreate();
  sd_queue = xQueueCreate(1, sizeof(sd_request *));
#ifndef MEMOLINK_NO_SD
  sd_done = xSemaphoreCreateBinary();
  if (!sd_done) {
    return false;
  }
#endif
  remote_job_done = xSemaphoreCreateBinary();
  if (!sd_initialized || !sd_queue || !remote_job_done) {
    return false;
  }
  usb_ready = xTaskCreate(sd_task, "sd", 4096, NULL, 1, NULL) == pdPASS;
  return usb_ready;
}

bool ml_storage_init(void)
{
  ready = false;
#ifdef MEMOLINK_NO_SD
  static const char empty_ini[] = "[pscsi]\r\n";
  return setup_volume(empty_ini, sizeof(empty_ini) - 1, NULL, 0, NULL, 0);
#else
  card_failed = false;
  card_mounted = false;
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

  card_mounted = true;
  size_t psize, ssize;
  int p = read_ini("/X68000Z/pscsi.ini", ini, &psize);
  if (p < 0) {
    return false;
  }
  if (!p) {
    strcpy(ini, "[pscsi]\r\n");
    psize = strlen(ini);
  }
  int native = read_ini("/X68000Z/scsi.ini", scsi_ini, &ssize);
  if (native < 0) {
    return false;
  }
  return setup_volume(ini, psize, native ? scsi_ini : NULL, ssize, open_image, 6);
#endif
}

bool ml_storage_ready(void)
{
  return usb_ready;
}

void ml_storage_poll(void)
{
  if (ready && erase_pending) {
    if (to_ms_since_boot(get_absolute_time()) - erase_written_ms >= CONFIG_IDLE_MS) {
      apply_erase();
    }
    return;
  }
  if (ready && config_dirty &&
      to_ms_since_boot(get_absolute_time()) - config_written_ms >= CONFIG_IDLE_MS) {
    apply_config();
  }

#ifndef MEMOLINK_NO_SD
  if (ready && image_count && !card_failed && disk_status(0) != 0) {
    card_failed = true;
    puts("SD removed: local handles invalid; reboot required");
  }
#endif
}

int ml_storage_read(uint32_t lba, uint8_t data[512])
{
  const uint32_t log_lba = ML_DATA_START +
                           (ML_LOG_CLUSTER - 2) * ML_CLUSTER_SECTORS;
  if (lba >= log_lba && lba - log_lba < ML_CLUSTER_SECTORS) {
    ml_log_read(lba - log_lba, data);
    return 0;
  }
  if (lba == 0 || lba == 6 ||
      (lba >= ML_DATA_START && lba < ML_DATA_START + ML_CLUSTER_SECTORS)) {
    memset(data, 0, 512);
    if (lba == 0 || lba == 6) {
      memcpy(data, early_boot, 512);
    } else if (lba == ML_DATA_START) {
      memcpy(data, early_root, 512);
    }
    return 0;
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

#ifndef MEMOLINK_NO_SD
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

#endif

bool ml_storage_remote_write_pending(void)
{
  return remote_write_pending;
}

int ml_storage_remote_write_result(void)
{
  if (xSemaphoreTake(remote_job_done, 0) != pdTRUE) {
    return ML_STORAGE_WRITE_PENDING;
  }
  remote_write_pending = false;
  return remote_write.result;
}

bool ml_storage_zusb_submit(uint8_t service, uint8_t *request, size_t size,
                            uint8_t *response)
{
  sd_request *job = &zusb_job;
  zusb_call.service = service;
  zusb_call.request = request;
  zusb_call.size = size;
  zusb_call.response = response;
  return xQueueSend(sd_queue, &job, 0) == pdTRUE;
}

bool ml_storage_zusb_result(int *size)
{
  if (xSemaphoreTake(remote_job_done, 0) != pdTRUE) {
    return false;
  }
  *size = zusb_job.result;
  return true;
}

bool ml_storage_sync(void)
{
  xEventGroupWaitBits(sd_initialized, 1, pdFALSE, pdTRUE, portMAX_DELAY);
#ifdef MEMOLINK_NO_SD
  return ready;
#else
  return sd_submit(-1, 0, NULL, false) == 0;
#endif
}
