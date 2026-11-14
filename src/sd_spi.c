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

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "ff.h"
#include "diskio.h"

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

#define SD_SPI spi0
#define SD_MISO_PIN 4
#define SD_CS_PIN 5
#define SD_SCK_PIN 6
#define SD_MOSI_PIN 3
#define SD_DETECT_PIN 27

/****************************************************************************
 * Private Data
 ****************************************************************************/

static bool initialized;
static bool high_capacity;
static bool bus_ready;
static uint32_t sector_count;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static bool present(void)
{
  return gpio_get(SD_DETECT_PIN) == 0;
}

static uint8_t transfer(uint8_t value)
{
  uint8_t received;
  spi_write_read_blocking(SD_SPI, &value, &received, 1);
  return received;
}

static void deselect(void)
{
  gpio_put(SD_CS_PIN, 1);
  transfer(0xff);
}

static void select_card(void)
{
  deselect();
  gpio_put(SD_CS_PIN, 0);
  transfer(0xff);
}

static bool wait_ready(uint32_t timeout_ms)
{
  absolute_time_t deadline = make_timeout_time_ms(timeout_ms);
  do {
    if (!present()) {
      return false;
    }
    if (transfer(0xff) == 0xff) {
      return true;
    }
  } while (!time_reached(deadline));
  return false;
}

static uint8_t command(uint8_t number, uint32_t argument, uint8_t crc)
{
  select_card();
  if (!wait_ready(100)) {
    return 0xff;
  }

  transfer(0x40 | number);
  transfer(argument >> 24);
  transfer(argument >> 16);
  transfer(argument >> 8);
  transfer(argument);
  transfer(crc);

  for (unsigned n = 0; n < 10; ++n) {
    if (!present()) {
      return 0xff;
    }
    uint8_t response = transfer(0xff);
    if (!(response & 0x80)) {
      return response;
    }
  }

  return 0xff;
}

static void setup_bus(void)
{
  if (bus_ready) {
    return;
  }
  spi_init(SD_SPI, 400000);
  gpio_set_function(SD_MOSI_PIN, GPIO_FUNC_SPI);
  gpio_set_function(SD_MISO_PIN, GPIO_FUNC_SPI);
  gpio_pull_up(SD_MISO_PIN); /* An empty socket reads as 0xff. */
  gpio_set_function(SD_SCK_PIN, GPIO_FUNC_SPI);
  gpio_init(SD_CS_PIN);
  gpio_set_dir(SD_CS_PIN, GPIO_OUT);
  gpio_put(SD_CS_PIN, 1);
  bus_ready = true;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void sd_spi_reset(void)
{
  initialized = false;
  high_capacity = false;
  sector_count = 0;
  if (bus_ready) {
    deselect();
  }
}

DSTATUS disk_status(BYTE drive)
{
  if (drive != 0) {
    return STA_NOINIT;
  }
  if (!present()) {
    return STA_NOINIT | STA_NODISK;
  }
  return initialized ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE drive)
{
  if (drive != 0 || !present()) {
    return STA_NOINIT | STA_NODISK;
  }
  setup_bus();
  sd_spi_reset();
  spi_set_baudrate(SD_SPI, 400000);
  for (unsigned n = 0; n < 10; ++n) {
    transfer(0xff); /* 80 clocks with CS high */
  }

  bool idle = false;
  for (unsigned n = 0; n < 20 && present(); ++n) {
    if (command(0, 0, 0x95) == 1) {
      idle = true;
    }
    deselect();
    if (idle) {
      break;
    }
    sleep_ms(10);
  }
  if (!idle) {
    return STA_NOINIT;
  }

  bool version2 = false;
  uint8_t response = command(8, 0x1aa, 0x87);
  if (response == 1) {
    uint8_t r7[4];
    for (unsigned n = 0; n < 4; ++n) {
      r7[n] = transfer(0xff);
    }
    version2 = (r7[2] == 1 && r7[3] == 0xaa);
    if (!version2) {
      deselect();
      return STA_NOINIT;
    }
  } else if (response != 5) {
    deselect();
    return STA_NOINIT;
  }
  deselect();

  absolute_time_t deadline = make_timeout_time_ms(2000);
  do {
    response = command(55, 0, 0x01);
    deselect();
    if (response > 1) {
      return STA_NOINIT;
    }
    response = command(41, version2 ? 0x40000000 : 0, 0x01);
    deselect();
    if (response == 0) {
      break;
    }
    sleep_ms(10);
  } while (present() && !time_reached(deadline));
  if (response != 0 || !present()) {
    return STA_NOINIT;
  }

  if (version2) {
    response = command(58, 0, 0x01);
    if (response != 0) {
      deselect();
      return STA_NOINIT;
    }
    uint8_t ocr = transfer(0xff);
    high_capacity = (ocr & 0x40) != 0;
    for (unsigned n = 0; n < 3; ++n) {
      transfer(0xff);
    }
    deselect();
  }
  if (!high_capacity) {
    response = command(16, 512, 0x01);
    deselect();
    if (response != 0) {
      return STA_NOINIT;
    }
  }

  /* CMD9 returns the CSD, which gives the raw capacity for USB MSC. */
  response = command(9, 0, 0x01);
  if (response != 0) {
    deselect();
    return STA_NOINIT;
  }
  absolute_time_t csd_deadline = make_timeout_time_ms(200);
  uint8_t token;
  do {
    if (!present()) {
      deselect();
      return STA_NOINIT;
    }
    token = transfer(0xff);
  } while (token == 0xff && !time_reached(csd_deadline));
  if (token != 0xfe) {
    deselect();
    return STA_NOINIT;
  }
  uint8_t csd[16];
  spi_read_blocking(SD_SPI, 0xff, csd, sizeof(csd));
  transfer(0xff);
  transfer(0xff);
  deselect();
  uint64_t sectors;
  if ((csd[0] >> 6) == 1) {
    uint32_t size =
        ((uint32_t)(csd[7] & 0x3f) << 16) | ((uint32_t)csd[8] << 8) | csd[9];
    sectors = ((uint64_t)size + 1) * 1024;
  } else if ((csd[0] >> 6) == 0) {
    uint32_t size = ((uint32_t)(csd[6] & 3) << 10) | ((uint32_t)csd[7] << 2) |
                    (csd[8] >> 6);
    uint32_t multiplier = ((uint32_t)(csd[9] & 3) << 1) | (csd[10] >> 7);
    sectors = (((uint64_t)size + 1) << (multiplier + 2 + (csd[5] & 15))) / 512;
  } else {
    return STA_NOINIT;
  }
  if (sectors == 0 || sectors > UINT32_MAX || !present()) {
    return STA_NOINIT;
  }
  sector_count = (uint32_t)sectors;
  uint32_t baudrate = spi_set_baudrate(SD_SPI, 24000000);
  printf("SD SPI clock: %lu Hz\r\n", (unsigned long)baudrate);
  initialized = true;
  return 0;
}

DRESULT disk_read(BYTE drive, BYTE *buffer, LBA_t sector, UINT count)
{
  if (drive != 0 || !count || !buffer) {
    return RES_PARERR;
  }
  if (disk_status(drive) != 0) {
    return RES_NOTRDY;
  }
  if ((uint64_t)sector + count > sector_count) {
    return RES_PARERR;
  }

  for (UINT block = 0; block < count; ++block) {
    if (!present()) {
      return RES_NOTRDY;
    }

    uint32_t address = (uint32_t)(sector + block);
    if (!high_capacity) {
      if (address > UINT32_MAX / 512u) {
        return RES_PARERR;
      }
      address *= 512u;
    }

    if (command(17, address, 0x01) != 0) {
      deselect();
      return RES_ERROR;
    }

    absolute_time_t deadline = make_timeout_time_ms(200);
    uint8_t token;
    do {
      if (!present()) {
        deselect();
        return RES_NOTRDY;
      }
      token = transfer(0xff);
    } while (token == 0xff && !time_reached(deadline));
    if (token != 0xfe) {
      deselect();
      return RES_ERROR;
    }

    spi_read_blocking(SD_SPI, 0xff, buffer + block * 512u, 512);
    if (!present()) {
      deselect();
      return RES_NOTRDY;
    }
    transfer(0xff);
    transfer(0xff); /* CRC, ignored in SPI mode */
    deselect();
  }

  return RES_OK;
}

DRESULT disk_write(BYTE drive, const BYTE *buffer, LBA_t sector, UINT count)
{
  if (drive != 0 || !buffer || !count) {
    return RES_PARERR;
  }
  if (disk_status(drive) != 0) {
    return RES_NOTRDY;
  }
  if ((uint64_t)sector + count > sector_count) {
    return RES_PARERR;
  }

  for (UINT block = 0; block < count; ++block) {
    if (!present()) {
      return RES_NOTRDY;
    }

    uint32_t address = (uint32_t)(sector + block);
    if (!high_capacity) {
      address *= 512u;
    }

    if (command(24, address, 0x01) != 0) {
      deselect();
      return RES_ERROR;
    }

    transfer(0xff);
    transfer(0xfe);
    spi_write_blocking(SD_SPI, buffer + block * 512u, 512);
    transfer(0xff);
    transfer(0xff); /* CRC is disabled in SPI mode. */

    uint8_t response = 0xff;
    for (unsigned n = 0; n < 8 && response == 0xff; ++n) {
      response = transfer(0xff);
    }
    if ((response & 0x1f) != 0x05 || !wait_ready(500)) {
      deselect();
      return RES_ERROR;
    }
    deselect();
  }

  return RES_OK;
}

DRESULT disk_ioctl(BYTE drive, BYTE control, void *buffer)
{
  if (drive != 0) {
    return RES_PARERR;
  }
  if (disk_status(drive) != 0) {
    return RES_NOTRDY;
  }

  if (control == CTRL_SYNC) {
    return RES_OK;
  }
  if (control == GET_SECTOR_COUNT && buffer) {
    *(LBA_t *)buffer = sector_count;
    return RES_OK;
  }
  if (control == GET_SECTOR_SIZE && buffer) {
    *(WORD *)buffer = 512;
    return RES_OK;
  }

  return RES_PARERR;
}
