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
#include <stdlib.h>
#include <time.h>
#include <string.h>

#include "hardware/flash.h"
#include "pico/flash.h"
#include "pico/stdlib.h"

#include "config_file.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* The settings use the last two sectors of the flash */
#define CONFIG_FLASH_OFFSET(i) \
  (PICO_FLASH_SIZE_BYTES - (ML_CONFIG_SLOTS - (i)) * ML_CONFIG_SLOT_SIZE)

#define FLASH_LOCK_TIMEOUT_MS 1000

/****************************************************************************
 * Public Data
 ****************************************************************************/

struct ml_remote_config config;

/****************************************************************************
 * Private Data
 ****************************************************************************/

static struct ml_config g_config;
static int g_active = -1;
static uint32_t g_sequence;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static const uint8_t *flash_slot(int index)
{
  return (const uint8_t *)(XIP_BASE + CONFIG_FLASH_OFFSET(index));
}

struct erase_param {
  uint32_t offset;
  const uint8_t *data;
  size_t size;
};

static void do_erase(void *arg)
{
  struct erase_param *p = arg;

  flash_range_erase(p->offset, ML_CONFIG_SLOT_SIZE);
}

static void do_write(void *arg)
{
  struct erase_param *p = arg;

  flash_range_erase(p->offset, ML_CONFIG_SLOT_SIZE);
  flash_range_program(p->offset, p->data, p->size);
}

static int flash_erase_slot(int index)
{
  struct erase_param p = { CONFIG_FLASH_OFFSET(index), NULL, 0 };

  return flash_safe_execute(do_erase, &p, FLASH_LOCK_TIMEOUT_MS) == PICO_OK ? 0 : -1;
}

static int flash_write_slot(int index, const uint8_t *data, size_t size)
{
  struct erase_param p = { CONFIG_FLASH_OFFSET(index), data, size };

  return flash_safe_execute(do_write, &p, FLASH_LOCK_TIMEOUT_MS) == PICO_OK ? 0 : -1;
}

static const struct ml_config_flash_ops g_flash_ops = {
  flash_slot,
  flash_write_slot,
  flash_erase_slot,
};

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_config_init(void)
{
  memset(&g_config, 0, sizeof(g_config));
  strcpy(g_config.smb_workgroup, "WORKGROUP");
  strcpy(g_config.tz, ML_CONFIG_TZ_DEFAULT);
  strcpy(g_config.tadjust, "0");

  g_active = ml_config_load(&g_flash_ops, &g_config, &g_sequence);
  if (g_active >= 0) {
    puts("Settings loaded from flash");
  } else {
    puts("No settings in flash: using defaults");
  }

  if (setenv("TZ", g_config.tz[0] ? g_config.tz : "UTC0", 1) != 0) {
    panic("Timezone allocation failed");
  }
  tzset();

  config.smb2_user = g_config.smb_user;
  config.smb2_passwd = g_config.smb_password;
  config.smb2_workgroup = g_config.smb_workgroup;
  config.smb2_server = g_config.smb_server;
}

const struct ml_config *ml_config_get(void)
{
  return &g_config;
}

int ml_config_flash_save(const struct ml_config *cfg)
{
  uint32_t next = (g_active < 0) ? 1 : g_sequence + 1;
  int slot = ml_config_save(&g_flash_ops, cfg, g_active, g_sequence);

  if (slot < 0) {
    return -1;
  }

  g_active = slot;
  g_sequence = next;
  return 0;
}

int ml_config_flash_clear(void)
{
  g_active = -1;
  return ml_config_clear(&g_flash_ops);
}
