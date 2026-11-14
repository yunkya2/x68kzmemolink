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
#include <stdio.h>
#include <string.h>
#include <strings.h>

/****************************************************************************
 * Private Data
 ****************************************************************************/

static FATFS fs;
static FIL images[6];
static char names[6][ML_PATH_MAX];
static unsigned image_count;
static ml_volume volume;
static bool ready, card_failed;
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

static int backend(void *ctx, int id, uint32_t sector, uint8_t *data,
                   bool write)
{
  (void)ctx;
  if (id == -3) {
    return write ? ml_remote_write(sector, data, ml_service_dispatch)
                 : ml_remote_read(sector, data, ml_remote_units());
  }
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

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool ml_storage_init(void)
{
  ready = false;
  card_failed = false;
  image_count = 0;

  FRESULT r = f_mount(&fs, "", 1);
  if (r != FR_OK) {
    printf("SD mount failed: FatFs=%u\r\n", r);
    return false;
  }
  if (fs.fs_type != FS_FAT32) {
    puts("Only FAT32 cards supported in step1");
    return false;
  }

  FIL file;
  UINT count;
  r = f_open(&file, "/X68000Z/pscsi.ini", FA_READ);
  if (r != FR_OK) {
    printf("pscsi.ini missing: FatFs=%u\r\n", r);
    return false;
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

  if (!ml_volume_init(&volume, ini, count, open_image, NULL)) {
    printf("Volume setup failed: %s\r\n", volume.error);
    for (unsigned i = 0; i < image_count; i++) {
      f_close(&images[i]);
    }
    return false;
  }

  printf("Virtual FAT ready: %u HDS files, ID6 remote units=%u\r\n",
         image_count, ml_remote_units());
  ready = true;
  return true;
}

bool ml_storage_ready(void)
{
  return ready;
}

void ml_storage_poll(void)
{
  if (ready && !card_failed && disk_status(0) != 0) {
    card_failed = true;
    puts("SD removed: local handles invalid; reboot required");
  }
}

int ml_storage_read(uint32_t lba, uint8_t data[512])
{
  return ready ? ml_volume_read(&volume, lba, data, backend, NULL) : -1;
}

int ml_storage_write(uint32_t lba, uint8_t data[512])
{
  return ready ? ml_volume_write(&volume, lba, data, backend, NULL) : -1;
}

bool ml_storage_sync(void)
{
  if (!ready || card_failed || disk_status(0) != 0) {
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
