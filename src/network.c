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

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "main.h"
#include "config_file.h"
#include "remote_disk.h"
#include "config.h"
#include "vd_command.h"
#include "vd_scsi.h"
#include "x68kremote.h"
#include "remoteserv.h"
#include "fileop.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define KEEPALIVE_INTERVAL_MS (5 * 60 * 1000)
#define KEEPALIVE_WAIT_MS     15000

/****************************************************************************
 * Public Data
 ****************************************************************************/

const char *rootpath[8];
SemaphoreHandle_t remote_sem;

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* Normalizing only shortens a path, so the configured length is enough */
static char normalized_roots[ML_REMOTE_MAX][ML_CONFIG_REMOTE_MAX + 2];
static volatile bool ready;
static volatile bool connecting;
static int64_t time_offset_us;
static volatile bool time_valid;

/* HUMAN.SYS handle used while booting from ID6; guarded by remote_sem. */
static struct smb2_context *human_smb2;
static struct smb2fh *human_fh;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static bool normalize_roots(void)
{
  for (unsigned i = 0; i < ml_remote_units(); i++) {
    const char *source = ml_config_get()->remote[i];

    if (strlen(source) >= sizeof(normalized_roots[i]) - 1) {
      return false;
    }

    char *path = normalized_roots[i];
    strcpy(path, source);
    for (char *p = path; *p; p++) {
      if (*p == '\\') {
        *p = '/';
      }
    }

    if (path[0] == '/' && path[1] == '/') {
      char *share = strchr(path + 2, '/');
      if (!share) {
        return false;
      }
      *share = 0;
      if (strcasecmp(path + 2, config.smb2_server)) {
        return false;
      }
      memmove(path, share + 1, strlen(share + 1) + 1);
    } else {
      while (path[0] == '/') {
        memmove(path, path + 1, strlen(path));
      }
    }

    if (!path[0] || strchr(path, ':')) {
      return false;
    }
    if (!strchr(path, '/')) {
      strcat(path, "/");
    }
  }

  return true;
}

static void human_close(void)
{
  if (human_fh) {
    smb2_close(human_smb2, human_fh);
    human_fh = NULL;
  }
}

/* The error code goes in a different place for each command because the
 * response layout (res_*) differs: most carry an int8_t result first,
 * read/write carry a 16-bit length where a negative value is the error,
 * filedate has no error field (0xffff is the error), and dskfre has a 32-bit
 * result. The driver passes the value to Human68k as is, so it must be written
 * where the driver looks for it. The size returned is the one the response
 * would have, because the transport sizes the response pages from it.
 */
static int error_response(uint8_t command, uint8_t *out, int8_t error)
{
  unsigned op = command & 31;

  memset(out, 0, 16);
  if (op == 12 || op == 13) {
    out[0] = 0xff;
    out[1] = (uint8_t)error;
    return 2;
  }

  if (op == 16) {
    memset(out, 0xff, 4);
    out[3] = (uint8_t)error;
    return sizeof(struct res_dskfre);
  }

  if (op == 15) {
    memset(out, 0xff, 4);
    return 4;
  }

  out[0] = (uint8_t)error;
  return op == 10 ? sizeof(struct res_open) : (op == 7 || op == 8 ? 2 : 1);
}

/* The request comes from the X68k over the SCSI channel and is not trusted.
 * remote_serv() reads the command structure and the lengths in it without any
 * checks, so a short or malformed request would make it read beyond the
 * received data or overflow its buffers. Reject such requests here.
 */
static bool request_valid(uint8_t *in, size_t length)
{
  unsigned op = in[0] & 31;
  size_t need = 0;

  switch (op) {
  case 0:
    need = sizeof(struct cmd_init);
    break;
  case 1:
  case 2:
  case 3:
  case 5:
    need = sizeof(struct cmd_dirop);
    break;
  case 4:
    need = sizeof(struct cmd_rename);
    break;
  case 6:
    need = sizeof(struct cmd_chmod);
    break;
  case 7:
    need = sizeof(struct cmd_files);
    break;
  case 8:
    need = sizeof(struct cmd_nfiles);
    break;
  case 9:
    need = sizeof(struct cmd_create);
    break;
  case 10:
    need = sizeof(struct cmd_open);
    break;
  case 11:
    need = sizeof(struct cmd_close);
    break;
  case 12:
    need = sizeof(struct cmd_read);
    break;
  case 13:
    need = offsetof(struct cmd_write, data);
    break;
  case 15:
    need = sizeof(struct cmd_filedate);
    break;
  case 16:
    need = sizeof(struct cmd_dskfre);
    break;
  default:
    return false;
  }

  if (length < need) {
    return false;
  }

  if (op == 7 && ((struct cmd_files *)in)->num > CONFIG_NFILEINFO) {
    return false;
  }
  if (op == 8 && ((struct cmd_nfiles *)in)->num > CONFIG_NFILEINFO) {
    return false;
  }

  if (op == 12 || op == 13) {
    unsigned n = be16toh(((struct cmd_read *)in)->len);
    if (n > CONFIG_DATASIZE || (op == 13 && need + n > length)) {
      return false;
    }
  }

  return true;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/* The imported service calls this even when runtime logging is disabled. */
void DPRINTF(int level, char *format, ...)
{
  (void)level;
  (void)format;
}

unsigned ml_remote_units(void)
{
  return ml_config_units(ml_config_get());
}

unsigned ml_remote_state(void)
{
  return ready ? VD_NET_READY : connecting ? VD_NET_CONNECTING : VD_NET_DISABLED;
}

bool ml_remote_time(time_t *local)
{
  if (!time_valid) {
    return false;
  }

  /* The offset is the server's UTC time minus the time since boot */
  *local = (time_t)((time_offset_us + (int64_t)to_us_since_boot(get_absolute_time())) / 1000000) +
           atoi(ml_config_get()->tadjust);
  return true;
}

void ml_network_task(void *unused)
{
  (void)unused;

  if (!ml_config_get()->wifi_ssid[0] || !ml_config_get()->smb_server[0] || !ml_remote_units()) {
    puts("Remote settings empty: local SD only (ID6 remains present)");
    vTaskDelete(NULL);
    return;
  }

  if (!normalize_roots()) {
    puts("Invalid remote path: use share/path, /share/path, or matching-server "
         "UNC");
    vTaskDelete(NULL);
    return;
  }

  connecting = true;
  puts("Starting WiFi hardware");
  if (cyw43_arch_init()) {
    puts("WiFi initialization failed");
    vTaskDelete(NULL);
    return;
  }
  cyw43_arch_enable_sta_mode();

  while (1) {
    puts("Connecting WiFi");
    if (cyw43_arch_wifi_connect_timeout_ms(ml_config_get()->wifi_ssid,
                                           ml_config_get()->wifi_password,
                                           CYW43_AUTH_WPA2_AES_PSK, 15000)) {
      puts("WiFi unavailable; retrying");
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }

    /* Power save makes the SMB session drop out on some access points. */
    cyw43_arch_lwip_begin();
    cyw43_wifi_pm(&cyw43_state,
                  cyw43_pm_value(CYW43_NO_POWERSAVE_MODE, 20, 1, 1, 1));
    cyw43_arch_lwip_end();

    xSemaphoreTake(remote_sem, portMAX_DELAY);
    bool ok = true;
    for (unsigned i = 0; i < ml_remote_units(); i++) {
      const char *path;
      struct smb2_context *smb = connect_smb2_path(normalized_roots[i], &path);
      struct smb2_stat_64 st;
      if (!smb || smb2_stat(smb, path, &st) < 0 ||
          st.smb2_type != SMB2_TYPE_DIRECTORY) {
        ok = false;
        break;
      }

      if (i == 0) {
        /* FILETIME (100 ns since 1601) to microseconds since 1970 */
        time_offset_us = (int64_t)(smb2_get_system_time(smb) / 10) -
                         11644473600LL * 1000000 -
                         (int64_t)to_us_since_boot(get_absolute_time());
        time_valid = true;
      }
    }

    if (ok) {
      for (unsigned i = 0; i < ml_remote_units(); i++) {
        rootpath[i] = normalized_roots[i];
      }
      ready = true;
      connecting = false;
      puts("Remote shares ready");
    } else {
      disconnect_smb2_all();
    }
    xSemaphoreGive(remote_sem);

    if (ok) {
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(5000));
  }

  /* Keep the SMB sessions from being closed by the server while idle, and
   * re-establish them if they were lost. Handles opened before the loss are
   * not reopened (and mutating operations are not replayed); they fail until
   * Human68k closes them.
   */
  while (1) {
    vTaskDelay(pdMS_TO_TICKS(KEEPALIVE_INTERVAL_MS));
    xSemaphoreTake(remote_sem, portMAX_DELAY);

    if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) !=
        CYW43_LINK_UP) {
      puts("WiFi link lost; reconnecting");
      if (cyw43_arch_wifi_connect_timeout_ms(ml_config_get()->wifi_ssid,
                                             ml_config_get()->wifi_password,
                                             CYW43_AUTH_WPA2_AES_PSK, 15000)) {
        puts("WiFi unavailable; retrying");
        xSemaphoreGive(remote_sem);
        continue;
      }
    }

    /* Do not keep HUMAN.SYS open on the server after the boot is over. */
    human_close();
    keepalive_smb2_all();
    xSemaphoreGive(remote_sem);
  }
}

int ml_remote_drive_service(uint8_t *in, size_t length, uint8_t *out)
{
  if (!request_valid(in, length)) {
    return error_response(in[0], out, _DOSE_ILGPARM);
  }
  if ((in[0] >> 5) >= ml_remote_units()) {
    return error_response(in[0], out, _DOSE_ILGDRV);
  }
  /* Do not wait behind WiFi/SMB connection attempts while booting from SD.
   * Once the shares are ready, only keepalive can hold the semaphore for a
   * short time, so wait for it instead of failing the request.
   */
  TickType_t wait = ready ? pdMS_TO_TICKS(KEEPALIVE_WAIT_MS) : 0;

  if (xSemaphoreTake(remote_sem, wait) != pdTRUE) {
    return error_response(in[0], out, _DOSE_BUSYDRV);
  }
  int result;
  if (!ready && (in[0] & 31) != 0) {
    result = error_response(in[0], out, _DOSE_BUSYDRV);
  } else {
    result = remote_serv(in, out);
  }
  xSemaphoreGive(remote_sem);
  return result > 0 ? result : error_response(in[0], out, _DOSE_ILGFNC);
}

void ml_remote_human_read(uint32_t sector, uint8_t data[512])
{
  /* Only boot-file requests wait for connection; USB metadata remains local. */
  if (!ready && ml_remote_units()) {
    TickType_t start = xTaskGetTickCount();
    puts("HUMAN.SYS: waiting for remote shares");
    while (!ready && xTaskGetTickCount() - start < pdMS_TO_TICKS(60000)) {
      vTaskDelay(pdMS_TO_TICKS(20));
    }
  }

  if (!ready ||
      xSemaphoreTake(remote_sem, pdMS_TO_TICKS(KEEPALIVE_WAIT_MS)) != pdTRUE) {
    puts("HUMAN.SYS: remote shares unavailable or busy");
    return;
  }

  /* The loader starts reading from the first sector; reopen so that a handle
   * left by an earlier boot is never reused.
   */
  if (sector == 0) {
    human_close();
  }

  if (!human_fh) {
    char path[sizeof(normalized_roots[0]) + 16];
    const char *shpath;
    size_t n = strlen(rootpath[0]);

    snprintf(path, sizeof(path), "%s%sHUMAN.SYS", rootpath[0],
             n && rootpath[0][n - 1] == '/' ? "" : "/");
    human_smb2 = path2smb2(path, &shpath);
    if (human_smb2) {
      human_fh = smb2_open(human_smb2, shpath, O_RDONLY);
    }
    if (!human_fh) {
      puts("HUMAN.SYS open failure");
      xSemaphoreGive(remote_sem);
      return;
    }
  }

  uint64_t cur;
  int r = -1;
  if (smb2_lseek(human_smb2, human_fh, (int64_t)sector * 512, SEEK_SET,
                 &cur) >= 0) {
    r = smb2_read(human_smb2, human_fh, data, 512);
  }

  if (sector == 0) {
    printf("HUMAN.SYS first read: bytes=%d sector=%lu\n", r, sector);
  }

  /* A short read is the end of the file (data keeps the partial sector). */
  if (r != 512) {
    human_close();
  }
  if (r < 0) {
    memset(data, 0, 512);
  }
  xSemaphoreGive(remote_sem);
}
