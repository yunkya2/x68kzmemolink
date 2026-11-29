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

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config_sdk_stubs.h"
#include "config_file.h"
#include "vd_command.h"

/****************************************************************************
 * Public Data
 ****************************************************************************/

uint8_t ml_test_flash[PICO_FLASH_SIZE_BYTES];

/****************************************************************************
 * Private Data
 ****************************************************************************/

static int mutex;
static unsigned safe_calls;
static unsigned fail_safe_mask;
static int corrupt_program;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void prepare_saved(void)
{
  memset(ml_test_flash, 0xff, sizeof(ml_test_flash));
  safe_calls = 0;
  fail_safe_mask = 0;
  corrupt_program = 0;
  ml_config_init();

  assert(ml_config_set_item(VD_CFG_WIFI_SSID, "original") == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_SMB_SERVER, "files") == VDERR_OK);
  assert(ml_config_in_flash());
  safe_calls = 0;
}

static void test_failed_clear(unsigned failures)
{
  struct ml_config saved;

  prepare_saved();
  fail_safe_mask = failures;
  assert(ml_config_flash_clear() == VDERR_EIO);
  assert(ml_config_in_flash());
  ml_config_read_saved(&saved);
  assert(!strcmp(saved.wifi_ssid, "original"));
  assert(!strcmp(saved.smb_server, failures == 1 ? "" : "files"));

  /* A bad write after the partial erase must leave the survivor readable. */
  fail_safe_mask = 0;
  corrupt_program = 1;
  assert(ml_config_set_item(VD_CFG_SMB_USER, "next") == VDERR_EIO);
  ml_config_read_saved(&saved);
  assert(!strcmp(saved.wifi_ssid, "original"));
  assert(!strcmp(saved.smb_server, failures == 1 ? "" : "files"));
  assert(ml_config_in_flash());

  /* The next successful save must advance from the surviving generation. */
  assert(ml_config_set_item(VD_CFG_SMB_USER, "next") == VDERR_OK);
  ml_config_read_saved(&saved);
  assert(!strcmp(saved.wifi_ssid, "original"));
  assert(!strcmp(saved.smb_user, "next"));
  assert(!ml_config_get()->wifi_ssid[0]);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
  return &mutex;
}

int xSemaphoreTake(SemaphoreHandle_t handle, unsigned ticks)
{
  (void)ticks;
  assert(handle == &mutex && !mutex);
  mutex = 1;
  return pdTRUE;
}

int xSemaphoreGive(SemaphoreHandle_t handle)
{
  assert(handle == &mutex && mutex);
  mutex = 0;
  return pdTRUE;
}

void flash_range_erase(uint32_t offset, size_t length)
{
  assert(offset + length <= sizeof(ml_test_flash));
  memset(ml_test_flash + offset, 0xff, length);
}

void flash_range_program(uint32_t offset, const uint8_t *data, size_t length)
{
  assert(offset + length <= sizeof(ml_test_flash));
  memcpy(ml_test_flash + offset, data, length);
  if (corrupt_program) {
    ml_test_flash[offset + 28] ^= 1;
    corrupt_program = 0;
  }
}

int flash_safe_execute(void (*callback)(void *), void *argument, unsigned timeout)
{
  (void)timeout;
  unsigned call = safe_calls++;

  if (fail_safe_mask & (1u << call)) {
    return -1;
  }
  callback(argument);
  return PICO_OK;
}

void watchdog_reboot(unsigned pc, unsigned sp, unsigned delay)
{
  (void)pc;
  (void)sp;
  (void)delay;
  assert(!"Unexpected reboot");
}

void panic(const char *format, ...)
{
  (void)format;
  abort();
}

int main(void)
{
  struct ml_config saved;
  char value[VD_CFG_VALUE_MAX];

  /* A blank flash boots into an offline tools-only configuration. */
  memset(ml_test_flash, 0xff, sizeof(ml_test_flash));
  ml_config_init();
  assert(!ml_config_in_flash());
  assert(ml_config_smb_units(ml_config_get()) == 0);
  assert(ml_config_tools_enabled(ml_config_get()));
  assert(ml_config_get_item(VD_CFG_TOOLSDRIVE, VD_CFG_SAVED, value) == VDERR_OK);
  assert(!strcmp(value, "1"));
  assert(ml_config_set_item(VD_CFG_TOOLSDRIVE, "0") == VDERR_OK);
  assert(ml_config_tools_enabled(ml_config_get()) && ml_config_pending());
  ml_config_init();
  assert(!ml_config_tools_enabled(ml_config_get()) && !ml_config_pending());
  assert(ml_config_flash_clear() == VDERR_OK);
  ml_config_init();
  assert(ml_config_tools_enabled(ml_config_get()));

  assert(!strcmp(ml_config_get()->usbid, "0"));
  assert(!ml_config_mimic_enabled(ml_config_get()));
  assert(!ml_config_mimic_pad_enabled(ml_config_get()));
  assert(!strcmp(ml_config_get()->mimic_pad, "0"));
  assert(!strcmp(ml_config_get()->timesync, "0"));
  assert(ml_config_set_item(VD_CFG_MIMIC, "1") == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_MIMICPAD, "1") == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_USBID, "1") == VDERR_OK);
  assert(!strcmp(ml_config_get()->usbid, "0") && ml_config_pending());
  ml_config_init();
  assert(!strcmp(ml_config_get()->usbid, "1"));
  assert(!ml_config_pending());
  assert(ml_config_set_item(VD_CFG_USBID, "0") == VDERR_OK);
  assert(ml_config_pending());
  ml_config_init();
  assert(!strcmp(ml_config_get()->usbid, "0") && !ml_config_pending());

  assert(ml_config_mimic_enabled(ml_config_get()));
  assert(ml_config_mimic_pad_enabled(ml_config_get()));
  assert(ml_config_set_item(VD_CFG_MIMICPAD, "2") == VDERR_EINVAL);
  assert(ml_config_set_item(VD_CFG_MIMICPAD, "0") == VDERR_OK);
  assert(ml_config_mimic_pad_enabled(ml_config_get()) && ml_config_pending());
  ml_config_init();
  assert(ml_config_mimic_enabled(ml_config_get()));
  assert(!ml_config_mimic_pad_enabled(ml_config_get()) && !ml_config_pending());

  assert(ml_config_set_item(VD_CFG_USBID, "1") == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_MIMIC, "0") == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_USBID, "0") == VDERR_EINVAL);
  assert(ml_config_set_item(VD_CFG_MIMICPAD, "1") == VDERR_OK);
  ml_config_init();
  assert(!ml_config_mimic_enabled(ml_config_get()));
  assert(!ml_config_mimic_pad_enabled(ml_config_get()));
  assert(!strcmp(ml_config_get()->usbid, "1"));

  assert(ml_config_set_item(VD_CFG_MIMIC, "") == VDERR_OK);
  ml_config_init();
  assert(!ml_config_mimic_enabled(ml_config_get()));
  assert(ml_config_set_item(VD_CFG_MIMIC, "1") == VDERR_OK);
  ml_config_init();
  assert(!strcmp(ml_config_get()->usbid, "1"));
  assert(ml_config_mimic_enabled(ml_config_get()));
  assert(ml_config_mimic_pad_enabled(ml_config_get()));

  test_failed_clear(1);
  test_failed_clear(2);
  test_failed_clear(3);

  prepare_saved();
  assert(ml_config_get_item(VD_CFG_TIMESYNC, VD_CFG_RUNNING, value) == VDERR_OK);
  assert(!strcmp(value, "0"));
  assert(ml_config_set_item(VD_CFG_TIMESYNC, "2") == VDERR_EINVAL);
  assert(ml_config_set_item(VD_CFG_TIMESYNC, "1") == VDERR_OK);
  assert(ml_config_get_item(VD_CFG_TIMESYNC, VD_CFG_RUNNING, value) == VDERR_OK);
  assert(!strcmp(value, "0"));
  assert(ml_config_set_item(VD_CFG_TZ, "UTC0") == VDERR_OK);
  assert(ml_config_get_item(VD_CFG_TZ, VD_CFG_SAVED, value) == VDERR_OK);
  assert(!strcmp(value, "UTC0"));
  assert(ml_config_get_item(VD_CFG_TZ, VD_CFG_RUNNING, value) == VDERR_OK);
  assert(!strcmp(value, ML_CONFIG_TZ_DEFAULT));

  assert(ml_config_apply_saved(VD_APPLY_TIME) == VDERR_OK);
  assert(!strcmp(ml_config_get()->tz, "UTC0"));
  assert(!strcmp(ml_config_get()->timesync, "1"));
  assert(!strcmp(getenv("TZ"), "UTC0"));
  assert(!ml_config_get()->wifi_ssid[0]);
  assert(ml_config_apply_saved(VD_APPLY_WIFI) == VDERR_OK);
  assert(!strcmp(ml_config_get()->wifi_ssid, "original"));
  assert(!ml_config_get()->smb_server[0]);
  assert(ml_config_apply_saved(VD_APPLY_SMB) == VDERR_OK);
  assert(!strcmp(ml_config_get()->smb_server, "files"));
  assert(ml_config_apply_saved(0) == VDERR_EINVAL);

  /* An explicit empty TZ uses JST both immediately and after a reload. */
  assert(ml_config_set_item(VD_CFG_TZ, "") == VDERR_OK);
  assert(!strcmp(getenv("TZ"), "UTC0"));
  assert(ml_config_apply_saved(VD_APPLY_TIME) == VDERR_OK);
  assert(!strcmp(getenv("TZ"), ML_CONFIG_TZ_DEFAULT));
  time_t utc_midnight = 0;
  struct tm *local = localtime(&utc_midnight);
  assert(local && local->tm_year == 70 && local->tm_mon == 0 &&
         local->tm_mday == 1 && local->tm_hour == 9);
  ml_config_init();
  assert(!ml_config_get()->tz[0]);
  assert(!strcmp(getenv("TZ"), ML_CONFIG_TZ_DEFAULT));
  assert(!ml_config_pending());

  assert(ml_config_set_item(VD_CFG_TZ, "GMT0") == VDERR_OK);
  assert(ml_config_apply_saved(VD_APPLY_TIME) == VDERR_OK);
  assert(!strcmp(getenv("TZ"), "GMT0"));
  local = localtime(&utc_midnight);
  assert(local && local->tm_hour == 0);

  assert(ml_config_set_item(VD_CFG_REMOTE_UNITS, "2") == VDERR_OK);
  ml_config_init();
  assert(ml_config_set_mount(0, "share/first", 2) == VDERR_OK);
  assert(ml_config_set_mount(1, "share/second", 2) == VDERR_OK);
  assert(ml_config_set_mount(0, "", 2) == VDERR_OK);
  assert(!ml_config_get()->remote[0][0]);
  assert(ml_config_units(ml_config_get()) == 2);
  assert(!strcmp(ml_config_get()->remote[1], "share/second"));
  corrupt_program = 1;
  assert(ml_config_set_mount(1, "share/bad", 2) == VDERR_EIO);
  assert(!strcmp(ml_config_get()->remote[1], "share/second"));
  ml_config_read_saved(&saved);
  assert(!strcmp(saved.remote[1], "share/second"));
  assert(ml_config_units(&saved) == 2);
  assert(ml_config_set_item(VD_CFG_REMOTE_UNITS, "3") == VDERR_OK);
  assert(ml_config_set_mount(1, "share/second", 2) == VDERR_OK);
  ml_config_read_saved(&saved);
  assert(ml_config_units(&saved) == 3);
  assert(ml_config_units(ml_config_get()) == 2);
  assert(ml_config_pending());
  assert(ml_config_set_item(VD_CFG_REMOTE_UNITS, "2") == VDERR_OK);
  ml_config_init();
  assert(ml_config_units(ml_config_get()) == 2);
  assert(!ml_config_get()->remote[0][0]);
  assert(!strcmp(ml_config_get()->remote[1], "share/second"));

  assert(ml_config_set_item(VD_CFG_REMOTE_UNITS, "") == VDERR_OK);
  assert(ml_config_set_mount(1, "share/updated", 2) == VDERR_OK);
  ml_config_read_saved(&saved);
  assert(!saved.remote_units[0]);
  assert(!ml_config_units(&saved));
  assert(!strcmp(saved.remote[1], "share/updated"));
  assert(!strcmp(ml_config_get()->remote[1], "share/updated"));
  assert(!strcmp(ml_config_get()->remote_units, "2"));
  ml_config_init();
  assert(!ml_config_smb_units(ml_config_get()));

  assert(ml_config_flash_clear() == VDERR_OK);
  assert(!ml_config_in_flash());
  ml_config_read_saved(&saved);
  assert(!saved.wifi_ssid[0] && !strcmp(saved.tz, ML_CONFIG_TZ_DEFAULT));
  assert(ml_config_set_item(VD_CFG_WIFI_SSID, "fresh") == VDERR_OK);
  ml_config_read_saved(&saved);
  assert(!strcmp(saved.wifi_ssid, "fresh"));
  assert(ml_config_set_item(VD_CFG_REMOTE_UNITS, "8") == VDERR_EINVAL);
  assert(ml_config_set_item(VD_CFG_REMOTE0 + 7, "share/eighth") == VDERR_EINVAL);
  assert(ml_config_set_item(VD_CFG_REMOTE_UNITS, "7") == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_REMOTE0 + 6, "share/seventh") == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_TOOLSDRIVE, "1") == VDERR_OK);
  ml_config_init();
  assert(ml_config_smb_units(ml_config_get()) == 7);
  assert(ml_config_set_mount(0, "share/visible", 7) == VDERR_OK);
  assert(ml_config_set_item(VD_CFG_TOOLSDRIVE, "0") == VDERR_OK);
  ml_config_init();
  assert(ml_config_smb_units(ml_config_get()) == 7);
  assert(!strcmp(ml_config_get()->remote[6], "share/seventh"));

  puts("config runtime / partial erase recovery / TZ commands: PASS");
  return 0;
}
