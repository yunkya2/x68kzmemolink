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

#include "remote_disk.h"
#include <string.h>
#include <stdio.h>
#include "scsiremote.inc"
#include "bootloader.inc"
#include "settingui.inc"

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

_Static_assert(sizeof(scsiremote) <= (32 - 6) * 512,
               "ID6 driver exceeds reserved area");

_Static_assert(sizeof(bootloader) <= 512, "ID6 boot loader exceeds one sector");

_Static_assert(sizeof(settingui) <= (0x1ff - 0x100) * 512,
               "Setting UI exceeds reserved area");

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* Headers are opaque wire bytes, except page, maxpage and service. */
static uint8_t request[ML_PAGE_DATA * ML_REMOTE_PAGES]
    __attribute__((aligned(4)));

static uint8_t response[ML_PAGE_DATA * ML_REMOTE_PAGES]
    __attribute__((aligned(4)));

static uint8_t header[16], completed[16];
static unsigned next_page, response_pages;
static bool receiving, valid_response;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static bool identity(const uint8_t *a, const uint8_t *b)
{
  return !memcmp(a, b, 12) && a[13] == b[13] && a[14] == b[14];
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_remote_borrow_buffers(uint8_t **req, uint8_t **resp)
{
  receiving = false;
  valid_response = false;
  next_page = 0;
  *req = request;
  *resp = response;
}

int ml_remote_read(uint32_t sector, uint8_t data[512], unsigned units)
{
  memset(data, 0, 512);

  // sector 0x000000 : SCSI HDD signature
  if (sector == 0) {
    memcpy(data, "X68SCSI1", 8);
    memcpy(data + 16, "X68kZMemoLink001", 16);
    return 0;
  }

  // sector 0x000002 : Boot loader
  if (sector == 2) {
    memcpy(data, bootloader, sizeof(bootloader));
    return 0;
  }

  // sector 0x000004 : Partition table
  if (sector == 4) {
    memcpy(data, "X68K", 4);
    for (unsigned i = 0; i < units && i < ML_REMOTE_MAX; i++) {
      memcpy(data + 16 + i * 16, "Human68k", 8);
    }
    return 0;
  }

  // sector 0x000006 - 0x00001f : SCSI remote drive driver
  if (sector >= 6 && sector < 32) {
    size_t off = (sector - 6) * 512;
    if (off < sizeof(scsiremote)) {
      size_t n = sizeof(scsiremote) - off;
      if (n > 512) {
        n = 512;
      }
      memcpy(data, scsiremote + off, n);
    }
    return 0;
  }

  // Explicit boot loader request for the first sector, with an SMB wait.
  if (sector == 0x1ff) {
    ml_remote_human_read(0, data, true);
    return 0;
  }

  // sector 0x000040 - 0x0000ff : HUMAN.SYS of the first remote drive
  if (sector >= 0x40 && sector < 0x100) {
    ml_remote_human_read(sector - 0x40, data, false);
    return 0;
  }

  // sector 0x000100 - 0x0001fe : Setting UI (standalone) for the boot loader
  if (sector >= 0x100 && sector < 0x1ff) {
    size_t off = (sector - 0x100) * 512;
    if (off < sizeof(settingui)) {
      size_t n = sizeof(settingui) - off;
      if (n > 512) {
        n = 512;
      }
      memcpy(data, settingui + off, n);
    }
    return 0;
  }

  // sector 0x000200 -  : SCSI remote command response
  if (sector >= 0x200) {
    /* Any LBA returns the held response; the page is the low LBA bits. */
    unsigned page = sector & (ML_REMOTE_PAGES - 1);
    if (!valid_response || page >= response_pages || page >= ML_REMOTE_PAGES) {
      data[12] = 255;
      return 0;
    }
    memcpy(data, completed, 16);
    data[12] = page;
    data[13] = response_pages - 1;
    memcpy(data + 16, response + page * ML_PAGE_DATA, ML_PAGE_DATA);
  }

  return 0;
}

int ml_remote_write(uint32_t sector, const uint8_t data[512],
                    ml_dispatch_fn dispatch)
{
  uint32_t rlba = ((uint32_t)data[8] << 24) | ((uint32_t)data[9] << 16) |
                  ((uint32_t)data[10] << 8) | data[11];
  if (sector != 0x20 || memcmp(data, VD_SIGNATURE_BYTES, 4) ||
      data[12] > data[13] || data[13] >= ML_REMOTE_PAGES ||
      (rlba & (ML_REMOTE_PAGES - 1))) {
    return -1;
  }

  // sector 0x000020 : SCSI remote command request
  unsigned page = data[12];
  /* Replayed completed request: preserve response and do not execute twice. */
  if (valid_response && identity(data, completed)) {
    return 0;
  }
  if (page == 0) {
    memcpy(header, data, 16);
    memset(request, 0, sizeof(request));
    next_page = 0;
    receiving = true;
  }
  if (!receiving || !identity(data, header)) {
    return -1;
  }
  if (page < next_page) {
    return memcmp(request + page * ML_PAGE_DATA, data + 16, ML_PAGE_DATA) ? -1
                                                                          : 0;
  }
  if (page != next_page) {
    receiving = false;
    return -1;
  }
  memcpy(request + page * ML_PAGE_DATA, data + 16, ML_PAGE_DATA);
  next_page++;
  if (page == data[13]) {
    receiving = false;
    valid_response = false;
    memset(response, 0, sizeof(response));
    int size = dispatch(header[14], request, next_page * ML_PAGE_DATA,
                        response);
    if (size <= 0 || size > (int)sizeof(response)) {
      return -1;
    }
    memcpy(completed, header, 16);
    response_pages = (size + ML_PAGE_DATA - 1) / ML_PAGE_DATA;
    valid_response = true;
  }
  return 0;
}
