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

#ifndef MEMOLINK_CONFIG_FILE_H
#define MEMOLINK_CONFIG_FILE_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include "config_store.h"

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

/* Only the SMB adapter needs these fields. They point into the settings
 * set up by ml_config_init().
 */
struct ml_remote_config {
  const char *smb2_user, *smb2_passwd, *smb2_workgroup, *smb2_server;
};

/****************************************************************************
 * Public Data
 ****************************************************************************/

extern struct ml_remote_config config;

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* Loads flash settings over the defaults (workgroup WORKGROUP, TZ JST-9).
 * Must be called before the network task starts.
 */
void ml_config_init(void);

/* Settings in use (read only) */
const struct ml_config *ml_config_get(void);

/* Commands for the service 0 (CMD_SETCONFIG etc.). They work on the settings
 * saved in flash (those used from the next boot), not on the running ones.
 * The return values are VDERR_* in vd_command.h.
 */

/* Sets an item and saves the settings to flash */
int ml_config_set_item(uint8_t id, const char *value);

/* Called by the network task with remote_sem held. Mount updates are saved
 * before becoming visible. Applying a group leaves pending groups untouched.
 */
int ml_config_set_mount(unsigned unit, const char *path, unsigned units);
int ml_config_apply_saved(unsigned group);

/* Reads an item (value[VD_CFG_VALUE_MAX]); source is VD_CFG_SAVED or VD_CFG_RUNNING */
int ml_config_get_item(uint8_t id, int source, char *value);

/* True if the saved settings differ from the running ones */
bool ml_config_pending(void);

/* Reads the settings that will be used from the next boot */
void ml_config_read_saved(struct ml_config *cfg);

/* True if settings have been loaded from or saved to flash */
bool ml_config_in_flash(void);

/* Restarts shortly after the call returns */
void ml_config_reboot(void);

/* Saves the settings to flash. Returns 0 on success. */
int ml_config_flash_save(const struct ml_config *cfg);

/* Erases the settings in flash. Returns 0 on success. */
int ml_config_flash_clear(void);

#endif
