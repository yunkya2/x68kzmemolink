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

#ifndef ZREMOTECOMM_H
#define ZREMOTECOMM_H

#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>

#include "vd_command.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define ZR_REMOTE_MAX   7

/* Buffer sizes are the longest accepted value plus two bytes, which is the
 * margin the setting UI expects.
 */
struct zr_config {
  char wifi_ssid[34];
  char wifi_passwd[65];
  char smb2_user[65];
  char smb2_passwd[65];
  char smb2_workgroup[33];
  char smb2_server[65];
  char tz[65];
  char tadjust[10];
  char mimic_name[32];
  uint8_t usbid;
  uint8_t mimic;
  uint8_t mimic_pad;
  uint8_t toolsdrive;
  uint8_t timesync;
  uint8_t remoteunit;
  char remote[ZR_REMOTE_MAX][129];
};

/****************************************************************************
 * Public Data
 ****************************************************************************/

/* Jump target on a communication failure; the application sets it */
extern jmp_buf jenv;

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* Connects to the service. Returns < 0 if it is not found. */
int zr_connect(void);
void zr_disconnect(void);

/* Returns the unit number of the drive (1=A:), or -1 if it is not ours */
int zr_drive_unit(int drive);

/* Returns false if the firmware does not match this tool */
bool zr_getinfo(struct res_getinfo *info);
void zr_getstatus(struct res_getstatus *status);

/* Returns VD_PHASE_* (VD_PHASE_WIFI_DISCONNECTED if the phase is unknown) */
int zr_sysstatus(void);

/* Reads the settings (VD_CFG_SAVED or VD_CFG_RUNNING). Passwords are not
 * returned, but "*" is stored if one is set.
 */
void zr_get_config(int source, struct zr_config *config);

bool zr_valid_value(int item, const char *value);

/* Return VDERR_* */
int zr_set_item(int item, const char *value);
int zr_apply(int group);
int zr_set_mount(int unit, const char *path);
int zr_flash_clear(void);
int zr_wifi_scan(struct res_wifi_scan *res);
int zr_smb_enum(struct res_smb_enum *res);
int zr_smb_list(const char *share, const char *path, struct res_smb_list *res);

#endif
