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

/* Saves the settings to flash. Returns 0 on success. */
int ml_config_flash_save(const struct ml_config *cfg);

/* Erases the settings in flash. Returns 0 on success. */
int ml_config_flash_clear(void);

#endif
