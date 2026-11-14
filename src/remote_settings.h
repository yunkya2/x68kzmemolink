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

#ifndef MEMOLINK_REMOTE_SETTINGS_H
#define MEMOLINK_REMOTE_SETTINGS_H

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

/* Fill these literals locally and rebuild. Never print passwords to UART. */
#define MEMOLINK_WIFI_SSID ""

#define MEMOLINK_WIFI_PASSWORD ""
#define MEMOLINK_SMB_SERVER ""
#define MEMOLINK_SMB_USER ""
#define MEMOLINK_SMB_PASSWORD ""
#define MEMOLINK_SMB_WORKGROUP "WORKGROUP"

/* Share/path, e.g. "X68000Z/HFS". Empty entries disable that unit.
 * Keep active entries contiguous from REMOTE0 (up to ML_REMOTE_MAX units,
 * defined in remote_disk.h).
 * Human68k assigns drive letters after the existing local partitions. */
#define MEMOLINK_REMOTE0 ""

#define MEMOLINK_REMOTE1 ""
#define MEMOLINK_REMOTE2 ""
#define MEMOLINK_REMOTE3 ""
#define MEMOLINK_REMOTE4 ""
#define MEMOLINK_REMOTE5 ""
#define MEMOLINK_REMOTE6 ""
#define MEMOLINK_REMOTE7 ""

#endif
