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

#include "FreeRTOS.h"
#include "semphr.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "pico/flash.h"
#include "pico/stdlib.h"

#include "config_file.h"
#include "vd_command.h"
/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* The settings use the last two sectors of the flash */
#define CONFIG_FLASH_OFFSET(i) \
  (PICO_FLASH_SIZE_BYTES - (ML_CONFIG_SLOTS - (i)) * ML_CONFIG_SLOT_SIZE)

#define FLASH_LOCK_TIMEOUT_MS 1000
#define CONFIG_LOCK_TIMEOUT_MS 3000
#define REBOOT_DELAY_MS 300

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

/* Serializes the changes of the flash settings (CONFIG.TXT and the commands) */
static SemaphoreHandle_t g_lock;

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

static void set_defaults(struct ml_config *cfg)
{
  memset(cfg, 0, sizeof(*cfg));
  strcpy(cfg->smb_workgroup, "WORKGROUP");
  strcpy(cfg->tz, ML_CONFIG_TZ_DEFAULT);
  strcpy(cfg->tadjust, "0");
  strcpy(cfg->tools_drive, "1");
}

/* The settings that will be used from the next boot: the flash contents over
 * the built-in defaults.
 */
static void load_saved(struct ml_config *cfg)
{
  uint32_t sequence;

  set_defaults(cfg);
  ml_config_load(&g_flash_ops, cfg, &sequence);
}

static int save_locked(const struct ml_config *cfg)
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

/****************************************************************************
 * Public Functions
 ****************************************************************************/

void ml_config_init(void)
{
  g_lock = xSemaphoreCreateMutex();
  set_defaults(&g_config);

  g_active = ml_config_load(&g_flash_ops, &g_config, &g_sequence);
  if (g_active >= 0) {
    puts("Settings loaded from flash");
  } else {
    puts("No settings in flash: using defaults");
  }

  if (setenv("TZ", g_config.tz[0] ? g_config.tz : ML_CONFIG_TZ_DEFAULT, 1) != 0) {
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
  if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(CONFIG_LOCK_TIMEOUT_MS)) != pdTRUE) {
    return -1;
  }

  int ret = save_locked(cfg);

  xSemaphoreGive(g_lock);
  return ret;
}

int ml_config_flash_clear(void)
{
  if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(CONFIG_LOCK_TIMEOUT_MS)) != pdTRUE) {
    return VDERR_EBUSY;
  }

  int ret = ml_config_clear(&g_flash_ops) == 0 ? VDERR_OK : VDERR_EIO;

  g_sequence = 0;
  if (ret == VDERR_OK) {
    g_active = -1;
  } else {
    struct ml_config remaining;

    /* A failed erase can leave either slot valid. Preserve it on the next save. */
    set_defaults(&remaining);
    g_active = ml_config_load(&g_flash_ops, &remaining, &g_sequence);
  }

  xSemaphoreGive(g_lock);
  return ret;
}

int ml_config_set_item(uint8_t id, const char *value)
{
  const char *error;
  int ret = VDERR_EIO;
  struct ml_config *cfg = malloc(sizeof(*cfg));

  if (!cfg) {
    return VDERR_EIO;
  }
  if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(CONFIG_LOCK_TIMEOUT_MS)) != pdTRUE) {
    free(cfg);
    return VDERR_EBUSY;
  }

  load_saved(cfg);
  if (!ml_config_item_set(cfg, id, value, &error)) {
    printf("Setting rejected: %s\r\n", error);
    ret = VDERR_EINVAL;
  } else if (save_locked(cfg) == 0) {
    ret = VDERR_OK;
  }

  xSemaphoreGive(g_lock);
  free(cfg);
  return ret;
}

int ml_config_set_mount(unsigned unit, const char *path, unsigned units)
{
  const char *error;
  struct ml_config *cfg = malloc(sizeof(*cfg));
  int ret = VDERR_EIO;

  if (!cfg) {
    return ret;
  }
  if (units > ML_REMOTE_MAX || unit >= units || strlen(path) > ML_CONFIG_REMOTE_MAX) {
    free(cfg);
    return VDERR_EINVAL;
  }
  if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(CONFIG_LOCK_TIMEOUT_MS)) != pdTRUE) {
    free(cfg);
    return VDERR_EBUSY;
  }
  load_saved(cfg);
  /* Pin legacy automatic counts so an unmount preserves the drive layout
   * after reboot as well. Keep an eighth unit hidden by the tools drive,
   * and do not overwrite a separately staged count change.
   */
  if (!cfg->remote_units[0]) {
    unsigned configured_units = ml_config_units(cfg);

    cfg->remote_units[0] = '0' + (configured_units > units ? configured_units : units);
  }
  if (!ml_config_item_set(cfg, VD_CFG_REMOTE0 + unit, path, &error)) {
    ret = VDERR_EINVAL;
  } else if (save_locked(cfg) == 0) {
    unsigned configured_units = ml_config_units(&g_config);

    strcpy(g_config.remote[unit], path);
    g_config.remote_units[0] = '0' + (configured_units > units ? configured_units : units);
    ret = VDERR_OK;
  }
  xSemaphoreGive(g_lock);
  free(cfg);
  return ret;
}

int ml_config_apply_saved(unsigned group)
{
  struct ml_config *cfg = malloc(sizeof(*cfg));
  int ret = VDERR_OK;

  if (!cfg) {
    return VDERR_EIO;
  }
  if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(CONFIG_LOCK_TIMEOUT_MS)) != pdTRUE) {
    free(cfg);
    return VDERR_EBUSY;
  }
  load_saved(cfg);
  switch (group) {
  case VD_APPLY_WIFI:
    strcpy(g_config.wifi_ssid, cfg->wifi_ssid);
    strcpy(g_config.wifi_password, cfg->wifi_password);
    break;
  case VD_APPLY_SMB:
    strcpy(g_config.smb_server, cfg->smb_server);
    strcpy(g_config.smb_user, cfg->smb_user);
    strcpy(g_config.smb_password, cfg->smb_password);
    strcpy(g_config.smb_workgroup, cfg->smb_workgroup);
    break;
  case VD_APPLY_TIME:
    if (setenv("TZ", cfg->tz[0] ? cfg->tz : ML_CONFIG_TZ_DEFAULT, 1) != 0) {
      ret = VDERR_EIO;
      break;
    }
    tzset();
    strcpy(g_config.tz, cfg->tz);
    strcpy(g_config.tadjust, cfg->tadjust);
    break;
  default:
    ret = VDERR_EINVAL;
    break;
  }
  xSemaphoreGive(g_lock);
  free(cfg);
  return ret;
}

int ml_config_get_item(uint8_t id, int source, char *value)
{
  struct ml_config *cfg = NULL;
  const struct ml_config *src = ml_config_get();

  if (source != VD_CFG_RUNNING) {
    cfg = malloc(sizeof(*cfg));
    if (!cfg) {
      return VDERR_EIO;
    }
    load_saved(cfg);
    src = cfg;
  }

  int ret = ml_config_item_get(src, id, value) ? VDERR_OK : VDERR_EINVAL;

  free(cfg);
  return ret;
}

bool ml_config_pending(void)
{
  struct ml_config *cfg = malloc(sizeof(*cfg));
  bool pending = false;

  if (cfg) {
    load_saved(cfg);
    pending = memcmp(cfg, &g_config, sizeof(*cfg)) != 0;
    free(cfg);
  }

  return pending;
}

void ml_config_read_saved(struct ml_config *cfg)
{
  load_saved(cfg);
}

bool ml_config_in_flash(void)
{
  return g_active >= 0;
}

void ml_config_reboot(void)
{
  watchdog_reboot(0, 0, REBOOT_DELAY_MS);
}
