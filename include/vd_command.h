/* 
 * The MIT License (MIT)
 *
 * Copyright (c) 2023 Yuichi Nakamura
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
 *
 */

#ifndef _VD_COMMAND_H_
#define _VD_COMMAND_H_

#include <stdint.h>

/* scsiremote.sys communication protocol definition */

#define PROTO_VERSION   1

#define CMD_GETINFO     0x00
#define CMD_GETCONFIG   0x01
#define CMD_SETCONFIG   0x02
#define CMD_GETSTATUS   0x03
#define CMD_FLASHCLEAR  0x05
#define CMD_REBOOT      0x06
#define CMD_WIFI_SCAN   0x10
#define CMD_SMB_ENUM    0x20
#define CMD_SETRMTDRV   0x21
#define CMD_APPLYCONFIG 0x22

#define VD_APPLY_WIFI   1
#define VD_APPLY_SMB    2
#define VD_APPLY_TIME   3

/* SETRMTDRV uses the SETCONFIG layout: item is the existing unit number,
 * value is share/path (empty unmounts). The unit count never changes.
 * APPLYCONFIG uses two bytes: command and VD_APPLY_* group.
 */

// Setting items (CMD_GETCONFIG / CMD_SETCONFIG). Every value is a text string.
// REMOTEn (n = 0 to 7) are the paths of the remote drives; an empty value
// disables the drive. With an automatic count, it also limits the unit count.
// Passwords can be set, but are returned as "*" (or empty if not set).
#define VD_CFG_WIFI_SSID        1
#define VD_CFG_WIFI_PASSWORD    2
#define VD_CFG_SMB_SERVER       3
#define VD_CFG_SMB_USER         4
#define VD_CFG_SMB_PASSWORD     5
#define VD_CFG_SMB_WORKGROUP    6
#define VD_CFG_TADJUST          7       // additional clock adjustment in seconds
#define VD_CFG_TZ               8       // POSIX timezone, default JST-9
#define VD_CFG_REMOTE_UNITS     9       // 0..8; tools drive takes the last slot when count is 8
#define VD_CFG_TOOLSDRIVE       10      // 0/1; empty defaults to enabled
#define VD_CFG_REMOTE0          16      // + n
#define VD_CFG_VALUE_MAX        128     // size of a value, including the NUL

#define VDERR_OK        0
#define VDERR_EIO       -1              // flash write failed
#define VDERR_EINVAL    -2              // unknown item or invalid value
#define VDERR_EBUSY     -3              // settings are being changed by someone else
#define VDERR_ENET      -4              // Wi-Fi or SMB connection failed

#define VD_CFG_SAVED    0               // settings saved in flash (used from the next boot)
#define VD_CFG_RUNNING  1               // settings in use now

#define VD_NET_DISABLED     0           // no remote drive is configured
#define VD_NET_CONNECTING   1           // connecting to Wi-Fi / SMB
#define VD_NET_READY        2           // remote drives are available
#define VD_NET_WIFI VD_NET_WIFI_READY
#define VD_NET_WIFI_READY   3           // Wi-Fi connected; SMB not configured

#define VD_STAT_PENDING     0x01        // saved settings differ from the running ones (reboot to apply)
#define VD_STAT_TOOLS       0x04        // running read-only tools drive is enabled
#define VD_STAT_SAVED       0x02        // settings exist in flash

struct cmd_getinfo {
    uint8_t command;
};
struct res_getinfo {
    uint16_t year;
    uint8_t mon;
    uint8_t day;
    uint8_t hour;
    uint8_t min;
    uint8_t sec;
    uint8_t unit;               // total drive count, including tools
    uint8_t services;           // bitmap of available services (bit n = service n)
    uint8_t version;
    uint8_t verstr[16];
    uint8_t flags;              // GETINFO_FLAG_*
    uint8_t reserved;
};

#define GETINFO_FLAG_ZUSB   0x01    // this request came through the ZUSB channel (otherwise SCSI)

struct cmd_getconfig {
    uint8_t command;
    uint8_t item;
    uint8_t source;             // VD_CFG_SAVED or VD_CFG_RUNNING
    uint8_t reserved;
};
struct res_getconfig {
    int8_t status;
    uint8_t reserved;
    char value[VD_CFG_VALUE_MAX];
};

// The value is saved to flash at once. It is used after a reboot.
struct cmd_setconfig {
    uint8_t command;
    uint8_t item;
    char value[VD_CFG_VALUE_MAX];
};
struct res_setconfig {
    int8_t status;
    uint8_t reserved;
};

struct cmd_getstatus {
    uint8_t command;
};
struct res_getstatus {
    int8_t status;
    uint8_t net;                // VD_NET_*
    uint8_t units;              // number of the running SMB drives (excludes tools)
    uint8_t flags;              // VD_STAT_*
};

// Erases the settings in flash (the running settings do not change)
struct cmd_flashclear {
    uint8_t command;
};
struct res_flashclear {
    int8_t status;
    uint8_t reserved;
};

// The response is sent before restarting
struct cmd_reboot {
    uint8_t command;
};
struct res_reboot {
    int8_t status;
    uint8_t reserved;
};

// Scans the Wi-Fi access points. The result is sorted by signal strength.
// Takes several seconds. Works even if no Wi-Fi settings are saved.
#define VD_WIFI_AP_MAX      16
struct cmd_wifi_scan {
    uint8_t command;
};
struct wifi_ap {
    char ssid[34];              // NUL terminated
    int8_t rssi;                // dBm
    uint8_t secured;            // 0 if the access point is open
};
struct res_wifi_scan {
    int8_t status;
    uint8_t n_items;
    struct wifi_ap ap[VD_WIFI_AP_MAX];
};

// Lists the disk shares of the SMB server in the saved settings (SMB_SERVER,
// SMB_USER, SMB_PASSWORD, SMB_WORKGROUP). Connects to the saved Wi-Fi
// access point first if the link is down. Hidden shares and the shares with
// non-ASCII names are not listed. Takes several seconds.
#define VD_SMB_SHARE_MAX    16
#define VD_SMB_SHARE_LEN    64
struct cmd_smb_enum {
    uint8_t command;
};
struct res_smb_enum {
    int8_t status;              // VDERR_ENET if the connection failed
    uint8_t n_items;
    char share[VD_SMB_SHARE_MAX][VD_SMB_SHARE_LEN];
};

#endif  /* _VD_COMMAND_H_ */
