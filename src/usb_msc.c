/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2019 Ha Thach (tinyusb.org)
 * Copyright (c) 2026 Yuichi Nakamura (@yunkya2)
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
 *
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "tusb.h"
#include "pico/time.h"
#include "storage.h"
#include "volume.h"

static bool ejected;
volatile uint32_t ml_usb_root_ms, ml_usb_config_ms;
volatile uint32_t ml_usb_reads, ml_usb_writes, ml_usb_last_lba;
static uint8_t sector_buffer[512], write_buffer[512];
static uint32_t write_lba, write_count;

void tud_mount_cb(void) {
  ml_usb_config_ms = to_ms_since_boot(get_absolute_time());
#if MEMOLINK_USB_TRACE
  printf("T=%lu USB configured\r\n", (unsigned long)to_ms_since_boot(get_absolute_time()));
#endif
}

void tud_umount_cb(void) {
#if MEMOLINK_USB_TRACE
  printf("T=%lu USB unmounted\r\n", (unsigned long)to_ms_since_boot(get_absolute_time()));
#endif
  write_count = 0;
  ejected = false;
}

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor[8], uint8_t product[16], uint8_t revision[4]) {
  (void)lun;
  memcpy(vendor, "X68000Z ", 8);
  memcpy(product, "X68kZMemoLink   ", 16);
  memcpy(revision, "0.1 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun) {
  if (lun == 0 && !ejected && ml_storage_ready()) {
    return true;
  }
  tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3a, 0);
  return false;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *count, uint16_t *size) {
  (void)lun;
  *count = ML_SECTORS;
  *size = 512;
}

bool tud_msc_is_writable_cb(uint8_t lun) {
  return lun == 0 && !ejected && ml_storage_ready();
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power, bool start, bool eject) {
  (void)power;
  if (eject && !start && !ml_storage_sync()) {
    tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0c, 0);
    return false;
  }
  if (eject) {
    ejected = !start;
  }
  write_count = 0;
  return true;
}

static int32_t failure(uint8_t lun, int result, bool write) {
  tud_msc_set_sense(lun, result == -2 ? SCSI_SENSE_DATA_PROTECT : SCSI_SENSE_MEDIUM_ERROR,
                    result == -2 ? 0x27 : (write ? 0x0c : 0x11), 0);
  return -1;
}

static bool valid(uint8_t lun, uint32_t lba, uint32_t offset, uint32_t size) {
  if (!tud_msc_test_unit_ready_cb(lun)) {
    return false;
  }
  if (lba >= ML_SECTORS || offset >= 512 || !size || size > 512 - offset) {
    tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x21, 0);
    return false;
  }
  return true;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer, uint32_t size) {
  ml_usb_last_lba = lba;
#if MEMOLINK_USB_TRACE
  extern volatile uint32_t ml_usb_root_ms;
  if (lba == ML_DATA_START && !ml_usb_root_ms) {
    ml_usb_root_ms = to_ms_since_boot(get_absolute_time());
  }
#endif
  ml_usb_reads++;
  if (!valid(lun, lba, offset, size)) {
    return -1;
  }
  int r = ml_storage_read(lba, sector_buffer);
  if (r < 0) {
    return failure(lun, r, false);
  }
  memcpy(buffer, sector_buffer + offset, size);
  return size;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer, uint32_t size) {
  if (!valid(lun, lba, offset, size)) {
    return -1;
  }
  ml_usb_writes++;
#if MEMOLINK_USB_TRACE
  if (ml_usb_writes < 12) {
    printf("MSC write lba=%lu off=%lu n=%lu\r\n", (unsigned long)lba, (unsigned long)offset, (unsigned long)size);
  }
#endif
  if (offset == 0) {
    write_lba = lba;
    write_count = 0;
  }
  if (write_lba != lba || offset != write_count) {
    return failure(lun, -1, true);
  }
  memcpy(write_buffer + offset, buffer, size);
  write_count += size;
  if (write_count == 512) {
    write_count = 0;
    int r = ml_storage_write(lba, write_buffer);
    if (r < 0) {
      return failure(lun, r, true);
    }
  }
  return size;
}

int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t cmd[16], void *buffer, uint16_t size) {
  (void)buffer;
  (void)size;
  if (cmd[0] == SCSI_CMD_PREVENT_ALLOW_MEDIUM_REMOVAL) {
    return 0;
  }
  if (cmd[0] == 0x35) {
    return ml_storage_sync() ? 0 : failure(lun, -1, true);
  }
  tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0);
  return -1;
}
