/*
 * Copyright (c) 2023 Yuichi Nakamura (@yunkya2)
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

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <x68k/iocs.h>
#include <x68k/dos.h>

#include "config.h"
#include "vd_command.h"
#include "settinguisub.h"

#include "zremotecomm.h"

//****************************************************************************
// Global variables
//****************************************************************************

jmp_buf jenv;                       //タイムアウト時のジャンプ先

int sysstatus = VD_PHASE_WIFI_DISCONNECTED;
struct zr_config config               //編集中の設定
#ifdef XTEST
= {
  .tz = "JST-9",
  .tadjust = "0",
}
#endif
;
struct zr_config saved_config;        //フラッシュに保存されている設定
struct zr_config running_config;      //動作中の設定
int running_units;                    //動作中のリモートドライブ数

#ifndef BOOTSETTING
int crtmode;
int needreboot;
#endif

//****************************************************************************
// Definition
//****************************************************************************

#define APPLY(g)      ((g) << 20)

#define istabstop(n)  (itemtbl[n].stat & 0x10)
#define applygroup(n) ((itemtbl[n].stat >> 20) & 0xf)
#define isupdconf(n)  (itemtbl[n].stat & 0x80)
#define isremote(n)   (itemtbl[n].stat & 0x20)
#define unitremote(n) ((itemtbl[n].stat & 0xf00) >> 8)
#define isneedreboot(n) (itemtbl[n].stat & 0x80000)

#define PAGE_CONNECTION 0x01000000
#define PAGE_REMOTE     0x02000000

// RMTUNIT is the first item on the remote settings page.
#define ITEM_REMOTE_FIRST 6
#define ITEM_SSID         0
#define ITEM_LEFT_LAST    5
#define ITEM_DETAIL_FIRST 15
#define ITEM_DETAIL_LAST  22

#define DETAIL_TOP_ROW    4
#define DETAIL_ROWS       8
#define CLEAR_ROW        (DETAIL_TOP_ROW + DETAIL_ROWS + 1)

static bool remote_page;
#ifndef BOOTSETTING
static bool zusb_connection;
#endif

static int switch_page(struct itemtbl *it)
{
  (void)it;
  remote_page = !remote_page;
  return 2;
}

#define isvisible(n)  (!(itemtbl[n].stat & (remote_page ? PAGE_CONNECTION : PAGE_REMOTE)) && \
                       ((itemtbl[n].stat) & 0xf) <= sysstatus && \
                       (config.mimic || (itemtbl[n].value != (char *)&config.mimic_pad && \
                                         itemtbl[n].value != (char *)&config.usbid && \
                                         itemtbl[n].value != config.mimic_name)) && \
                       !(isremote(n) && (config.remoteunit <= unitremote(n))))

int flash_config(struct itemtbl *it);
int flash_clear(struct itemtbl *it);
static bool unsaved_connection(void);

//****************************************************************************
// Menu data
//****************************************************************************

static struct numlist_opt opt_rmtunit = { 0, ZR_REMOTE_MAX };

static const char *opt_toolsdrive_labels[] = {
  "無効",
  "有効",
};
static struct labellist_opt opt_toolsdrive = { countof(opt_toolsdrive_labels), opt_toolsdrive_labels };

static const char *opt_timesync_labels[] = {
  "行わない",
  "行う",
};
static struct labellist_opt opt_timesync = { countof(opt_timesync_labels), opt_timesync_labels };

static const char *opt_usbid_labels[] = {
  "デフォルト",
  "X68000 Z keyboard",
};
static struct labellist_opt opt_usbid = { countof(opt_usbid_labels), opt_usbid_labels };

struct itemtbl itemtbl[] = {
  { 0x010 | PAGE_CONNECTION, 4, 4, 15, "SSID",
    "WiFi 接続先の SSID を設定します",
    "WiFi 接続先の SSID を選択してください",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 28, config.wifi_ssid, sizeof(config.wifi_ssid), input_wifiap },
  { 0x000 | APPLY(VD_APPLY_WIFI) | PAGE_CONNECTION, 4, 5, 16, "PASSWORD",
    "WiFi 接続先のパスワードを設定します",
    "WiFi 接続先のパスワードを入力してください",
    "#e  (確定) #f   (前に戻る) #g   (パスワードを表示)",
    16, 16, config.wifi_passwd, sizeof(config.wifi_passwd), input_passwd },
  { 0x010 | VD_PHASE_WIFI_CONNECTED | PAGE_CONNECTION, 4, 8, -1, "SERVER",
    "Windows ファイル共有のサーバ名を設定します",
    "Windows ファイル共有のサーバ名または IP アドレスを入力してください",
    "#e  (確定) #f   (前に戻る)",
    16, 28, config.smb2_server, sizeof(config.smb2_server), input_entry },
  { VD_PHASE_WIFI_CONNECTED | PAGE_CONNECTION, 4, 9, -1, "WORKGROUP",
    "Windows ファイル共有のワークグループを設定します",
    "Windows ファイル共有のワークグループを入力してください",
    "#e  (確定) #f   (前に戻る)",
    16, 16, config.smb2_workgroup, sizeof(config.smb2_workgroup), input_entry },
  { VD_PHASE_WIFI_CONNECTED | PAGE_CONNECTION, 4, 10, -1, "USERNAME",
    "Windows ファイル共有のユーザ名を設定します",
    "Windows ファイル共有のユーザ名を入力してください",
    "#e  (確定) #f   (前に戻る)",
    16, 16, config.smb2_user, sizeof(config.smb2_user), input_entry },
  { VD_PHASE_WIFI_CONNECTED | APPLY(VD_APPLY_SMB) | PAGE_CONNECTION, 4, 11, -1, "PASSWORD",
    "Windows ファイル共有のパスワードを設定します",
    "Windows ファイル共有のパスワードを入力してください",
    "#e  (確定して接続) #f   (前に戻る) #g   (パスワードを表示)",
    16, 16, config.smb2_passwd, sizeof(config.smb2_passwd), input_passwd },
  { 0x80090 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 4, -1, "RMTUNIT",
    "リモートドライブのユニット数を設定します (0-7)",
    "リモートドライブのユニット数を選択してください (0=リモートドライブは使用しない)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, (char *)&config.remoteunit, sizeof(config.remoteunit), input_numlist, &opt_rmtunit },
  { 0x020 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 5, -1, NULL,
    "リモートドライブ 0 を設定します",
    "マウント先を選択してください (ディレクトリ内で <マウント先決定> を選択)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, config.remote[0], sizeof(config.remote[0]), input_dirfile },
  { 0x120 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 6, -1, NULL,
    "リモートドライブ 1 を設定します",
    "マウント先を選択してください (ディレクトリ内で <マウント先決定> を選択)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, config.remote[1], sizeof(config.remote[1]), input_dirfile },
  { 0x220 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 7, -1, NULL,
    "リモートドライブ 2 を設定します",
    "マウント先を選択してください (ディレクトリ内で <マウント先決定> を選択)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, config.remote[2], sizeof(config.remote[2]), input_dirfile },
  { 0x320 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 8, -1, NULL,
    "リモートドライブ 3 を設定します",
    "マウント先を選択してください (ディレクトリ内で <マウント先決定> を選択)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, config.remote[3], sizeof(config.remote[3]), input_dirfile },
  { 0x420 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 9, -1, NULL,
    "リモートドライブ 4 を設定します",
    "マウント先を選択してください (ディレクトリ内で <マウント先決定> を選択)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, config.remote[4], sizeof(config.remote[4]), input_dirfile },
  { 0x520 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 10, -1, NULL,
    "リモートドライブ 5 を設定します",
    "マウント先を選択してください (ディレクトリ内で <マウント先決定> を選択)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, config.remote[5], sizeof(config.remote[5]), input_dirfile },
  { 0x620 | VD_PHASE_CONFIGURED | PAGE_REMOTE, 4, 11, -1, NULL,
    "リモートドライブ 6 を設定します",
    "マウント先を選択してください (ディレクトリ内で <マウント先決定> を選択)",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    16, 76, config.remote[6], sizeof(config.remote[6]), input_dirfile },
  { 0x010 | VD_PHASE_CONFIGURED | PAGE_CONNECTION, 4, 26, 24, " リモート設定へ ",
    "リモートドライブ設定画面へ移動します",
    NULL, NULL, -1, -1, NULL, 0, switch_page },
  { 0x80010 | PAGE_CONNECTION, 52, DETAIL_TOP_ROW, 0, "TOOLS",
    "ツールドライブの使用を設定します",
    "ツールドライブを使用するかどうかを選択してください",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    64, 28, (char *)&config.toolsdrive, sizeof(config.toolsdrive), input_labellist, &opt_toolsdrive },
  { 0x000 | APPLY(VD_APPLY_TIME) | PAGE_CONNECTION, 52, 5, 1, "TIMESYNC",
    "起動時にファイル共有サーバの時刻を X68000 Z に設定するかどうかを設定します",
    "起動時の時刻同期を行うかどうかを選択してください",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    64, 8, (char *)&config.timesync, sizeof(config.timesync), input_labellist, &opt_timesync },
  { 0x000 | APPLY(VD_APPLY_TIME) | PAGE_CONNECTION, 52, 6, -1, "TZ",
    "ファイル共有サーバから取得する時刻のタイムゾーンを設定します",
    "ファイル共有サーバから取得する時刻のタイムゾーンを入力してください",
    "#e  (確定) #f   (前に戻る)",
    64, 16, config.tz, sizeof(config.tz), input_entry },
  { 0x000 | APPLY(VD_APPLY_TIME) | PAGE_CONNECTION, 52, 7, -1, "TADJUST",
    "ファイル共有サーバから取得した時刻を X68000 Z に設定する際のオフセット値(秒)を設定します",
    "ファイル共有サーバからの取得時刻設定時のオフセット値(秒)を入力してください (0=補正しない)",
    "#e  (確定) #f   (前に戻る)",
    64, 8, config.tadjust, sizeof(config.tadjust), input_integer },
  { 0x80080 | PAGE_CONNECTION, 52, 8, -1, "MIMIC",
    "Mimic XアプリからのBLE接続を許可するかどうかを設定します (要再起動)",
    "Mimic XアプリからのBLE接続を許可するかどうかを選択してください",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    64, 28, (char *)&config.mimic, sizeof(config.mimic), input_labellist, &opt_toolsdrive },
  { 0x80000 | PAGE_CONNECTION, 52, 9, -1, "MIMICPAD",
    "Mimic Xアプリのゲームパッドを使用するかどうかを設定します (要再起動)",
    "Mimic Xアプリのゲームパッドを使用するかどうかを選択してください",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    64, 28, (char *)&config.mimic_pad, sizeof(config.mimic_pad), input_labellist, &opt_toolsdrive },
  { 0x80000 | PAGE_CONNECTION, 52, 10, -1, "USBID",
    "USB VID/PIDのモードを設定します (要再起動)",
    "Mimic XアプリからキーボードLEDを制御する場合はX68000 Z keyboardに設定してください",
    "#a #b (選択) #e  (確定) #f   (前に戻る)",
    64, 28, (char *)&config.usbid, sizeof(config.usbid), input_labellist, &opt_usbid },
  { 0x80000 | PAGE_CONNECTION, 52, 11, -1, "MIMICNAME",
    "Mimic XアプリのBLE接続で表示される機器名を設定します (要再起動)",
    "機器名を半角英数字29文字以内で入力してください (空欄=MemoLinkZ)",
    "#e  (確定) #f   (前に戻る)",
    64, 28, config.mimic_name, sizeof(config.mimic_name), input_entry },
  { 0x010 | PAGE_REMOTE, 4, 26, 25, " サーバ設定へ ",
    "WiFiとファイル共有の設定画面へ戻ります",
    NULL, NULL, -1, -1, NULL, 0, switch_page },
  { 0x090 | PAGE_CONNECTION, 52, CLEAR_ROW, 14, "設定クリア",
    "保存されている設定内容をすべてクリアします",
    "保存されている設定内容をすべてクリアします  よろしいですか？",
    "#h (クリアする) #i #f  (前に戻る)",
    -1, -1, NULL, 0, flash_clear },
  { 0x010, 82, 26, 23,  " 設定終了 ",
    "設定を終了します",
    NULL, NULL, -1, -1, NULL, 0, flash_config },
};

const int n_itemtbl = countof(itemtbl);

#ifndef BOOTSETTING
static char unit2drive(int unit)
{
  for (int drive = 1; drive <= 26; drive++) {
    if (zr_drive_unit(drive) == unit) {
      return drive + 'A' - 1;
    }
  }
  return '?';
}
#endif

const char *getlabel(const struct itemtbl *it, int n)
{
  static char label[16];
  if (isremote(n)) {
#ifndef BOOTSETTING
    sprintf(label, "#%u (%c:)", unitremote(n), unit2drive(unitremote(n)));
#else 
    sprintf(label, "REMOTE%u", unitremote(n));
#endif
    return label;
  } else {
    return it->msg;
  }
}

//****************************************************************************
// Top view
//****************************************************************************

void topview(void)
{
  bool wstat = false;
  bool sstat = false;

  _iocs_b_color(3);
  _iocs_b_locate(0, 3);
  _iocs_b_clr_ed();

  if (remote_page) {
    drawmsg(4, 3, 3, "リモートドライブ設定");
    if (sysstatus == VD_PHASE_CONFIGURED) {
      drawframe3(2, 4, 92, config.remoteunit + 1, 2, 10);
    } else {
      drawmsg(4, 5, 2, "ファイル共有の準備ができていません");
    }
    drawframe3(2, 26, 20, 1, 2, -1);
  } else {
    switch (sysstatus) {
    default:
      /* fall through */

    case VD_PHASE_CONFIGURED:
      drawmsg(38, 7, 3, "接続済");
      sstat = true;

      drawframe3(2, 26, 20, 1, 2, -1);
      /* fall through */

    case VD_PHASE_SMB_CONNECTED:
      if (!sstat) {
        drawmsg(38, 7, 2, "準備中");
        sstat = true;
      }
      /* fall through */

    case VD_PHASE_SMB_CONNECTING:
      if (!sstat) {
        drawmsg(38, 7, 2, "接続中");
        sstat = true;
      }
      /* fall through */

    case VD_PHASE_WIFI_CONNECTED:
      drawmsg(38, 3, 3, "接続済");
      wstat = true;

      drawmsg(4, 7, 3, "Windows ファイル共有設定");
      if (!sstat) {
        drawmsg(38, 7, 2, "未接続");
      }
      drawframe3(2, 8, 44, 4, 2, 10);
      /* fall through */

    case VD_PHASE_WIFI_CONNECTING:
      if (!wstat) {
        drawmsg(38, 3, 2, "接続中");
        wstat = true;
      }
      /* fall through */

    case VD_PHASE_WIFI_DISCONNECTED:
      drawmsg(4, 3, 3, "WiFi 設定");
      if (!wstat) {
        drawmsg(38, 3, 2, "未接続");
      }
      drawframe3(2, 4, 44, 2, 2, 10);

      drawmsg(52, 3, 3, "詳細設定");
#ifdef BOOTSETTING
      drawmsg(84, 3, 3, "SCSI接続");
#else
      drawmsg(84, 3, 3, zusb_connection ? "ZUSB接続" : "SCSI接続");
#endif
      drawframe3(50, DETAIL_TOP_ROW, 44, DETAIL_ROWS, 2, 10);

      drawframe3(50, CLEAR_ROW, 14, 1, 2, -1);
    }
  }

  drawframe3(80, 26, 14, 1, 2, -1);
  drawframe2(1, 27, 94, 4, 1, -1);

  for (int i = 0; i < n_itemtbl; i++) {
    struct itemtbl *it = &itemtbl[i];
    if (isvisible(i)) {
      drawmsg(it->x, it->y, 3, getlabel(it, i));
      if (it->xd >= 0) {
        drawvalue(3, it, it->value, it->func == input_passwd);
      }
    }
  }
}

void show_help1(struct itemtbl *it)
{
  _iocs_b_putmes(3, 3, 28, 89, it->help1);
  drawhelp(3, 3, 29, 89, "#a #b (選択) #e  (確定) #f   (終了)");
}

//****************************************************************************
// Command functions
//****************************************************************************

// WiFi / ファイル共有の項目が、確定されないまま編集されているか
static bool unsaved_connection(void)
{
  return strcmp(config.wifi_ssid, saved_config.wifi_ssid) != 0 ||
         strcmp(config.wifi_passwd, saved_config.wifi_passwd) != 0 ||
         strcmp(config.smb2_user, saved_config.smb2_user) != 0 ||
         strcmp(config.smb2_passwd, saved_config.smb2_passwd) != 0 ||
         strcmp(config.smb2_workgroup, saved_config.smb2_workgroup) != 0 ||
         strcmp(config.smb2_server, saved_config.smb2_server) != 0;
}

#ifndef XTEST
static bool save_item(int item, const char *value)
{
  if (zr_set_item(item, value) != VDERR_OK) {
    _iocs_b_putmes(3, 3, 28, 89, "設定の保存に失敗しました");
    keyinp(-1);
    return false;
  }
  return true;
}

// 確定した項目を保存する (グループ反映の対象外の項目)
// 保存に失敗して編集中の値を戻したときは true を返す
static bool commit_item(int n)
{
  const struct itemtbl *it = &itemtbl[n];
  char value[2] = { '0', '\0' };

  if (isremote(n)) {
    int unit = unitremote(n);

    if (unit < running_units) {
      // 動作中のドライブは即座に接続先を切り替える
      if (strcmp(config.remote[unit], running_config.remote[unit]) != 0) {
#ifndef BOOTSETTING
        _dos_fflush();
#endif
        if (zr_set_mount(unit, config.remote[unit]) == VDERR_OK) {
          strcpy(running_config.remote[unit], config.remote[unit]);
          strcpy(saved_config.remote[unit], config.remote[unit]);
        } else {
          _iocs_b_putmes(3, 3, 28, 89, "マウントに失敗しました");
          keyinp(-1);
          strcpy(config.remote[unit], running_config.remote[unit]);
          return true;
        }
      }
    } else if (strcmp(config.remote[unit], saved_config.remote[unit]) != 0) {
      if (save_item(VD_CFG_REMOTE0 + unit, config.remote[unit])) {
        strcpy(saved_config.remote[unit], config.remote[unit]);
      } else {
        strcpy(config.remote[unit], saved_config.remote[unit]);
        return true;
      }
    }
  } else if (it->value == (char *)&config.toolsdrive) {
    value[0] = '0' + config.toolsdrive;
    if (save_item(VD_CFG_TOOLSDRIVE, value)) {
      saved_config.toolsdrive = config.toolsdrive;
    } else {
      config.toolsdrive = saved_config.toolsdrive;
      return true;
    }
  } else if (it->value == config.mimic_name) {
    if (save_item(VD_CFG_MIMICNAME, config.mimic_name)) {
      strcpy(saved_config.mimic_name, config.mimic_name);
    } else {
      strcpy(config.mimic_name, saved_config.mimic_name);
      return true;
    }
  } else if (it->value == (char *)&config.usbid) {
    value[0] = '0' + config.usbid;
    if (save_item(VD_CFG_USBID, value)) {
      saved_config.usbid = config.usbid;
    } else {
      config.usbid = saved_config.usbid;
      return true;
    }
  } else if (it->value == (char *)&config.mimic || it->value == (char *)&config.mimic_pad) {
    bool pad = it->value == (char *)&config.mimic_pad;
    uint8_t *current = pad ? &config.mimic_pad : &config.mimic;
    uint8_t *saved = pad ? &saved_config.mimic_pad : &saved_config.mimic;

    value[0] = '0' + *current;
    if (save_item(pad ? VD_CFG_MIMICPAD : VD_CFG_MIMIC, value)) {
      *saved = *current;
    } else {
      *current = *saved;
      return true;
    }
  } else if (it->value == (char *)&config.remoteunit) {
    value[0] = '0' + config.remoteunit;
    if (save_item(VD_CFG_REMOTE_UNITS, value)) {
      saved_config.remoteunit = config.remoteunit;
    } else {
      config.remoteunit = saved_config.remoteunit;
      return true;
    }
  }

  return false;
}

// 項目を保存して反映する
static void apply_item(int group)
{
  switch (group) {
  case VD_APPLY_WIFI:
    save_item(VD_CFG_WIFI_SSID, config.wifi_ssid);
    save_item(VD_CFG_WIFI_PASSWORD, config.wifi_passwd);
    strcpy(saved_config.wifi_ssid, config.wifi_ssid);
    strcpy(saved_config.wifi_passwd, config.wifi_passwd);
    break;

  case VD_APPLY_SMB:
    save_item(VD_CFG_SMB_USER, config.smb2_user);
    save_item(VD_CFG_SMB_PASSWORD, config.smb2_passwd);
    save_item(VD_CFG_SMB_WORKGROUP, config.smb2_workgroup);
    save_item(VD_CFG_SMB_SERVER, config.smb2_server);
    strcpy(saved_config.smb2_user, config.smb2_user);
    strcpy(saved_config.smb2_passwd, config.smb2_passwd);
    strcpy(saved_config.smb2_workgroup, config.smb2_workgroup);
    strcpy(saved_config.smb2_server, config.smb2_server);
    break;

  case VD_APPLY_TIME:
    save_item(VD_CFG_TZ, config.tz);
    save_item(VD_CFG_TADJUST, config.tadjust);
    save_item(VD_CFG_TIMESYNC, config.timesync ? "1" : "0");
    strcpy(saved_config.tz, config.tz);
    strcpy(saved_config.tadjust, config.tadjust);
    saved_config.timesync = config.timesync;
    break;
  }

  if (zr_apply(group) != VDERR_OK) {
    _iocs_b_putmes(3, 3, 28, 89, "設定の反映に失敗しました");
    keyinp(-1);
  }
}
#endif

int flash_config(struct itemtbl *it)
{
  _iocs_b_putmes(3, 3, 28, 89, unsaved_connection() ?
                 "確定していない WiFi / ファイル共有の設定は破棄されます  終了しますか？" :
                 "設定を終了します  よろしいですか？");
  drawhelp(3, 3, 29, 89, "#h (終了) #i #f  (前に戻る)");

  while (1) {
    /* キー入力処理 */
    int k = keyinp(-1);
    int c = k & 0xff;
    if (c == 'y' || c == 'Y') {         // Y
#ifndef BOOTSETTING
      return 3;
#else
      _iocs_b_putmes(3, 3, 28, 89, "設定を終了しました  X68000 Zの電源を一度切って再投入してください");
      _iocs_b_putmes(3, 3, 29, 89, "");
      while (1)
        ;
#endif
    } else if (c == 'n' || c == 'N' || c == '\x1b') {  // N or ESC
      return 0;
    }
  }
}

int flash_clear(struct itemtbl *it)
{
  while (1) {
    /* キー入力処理 */
    int k = keyinp(-1);
    int c = k & 0xff;
    if (c == 'y' || c == 'Y') {                         // Y
#ifndef XTEST
      if (zr_flash_clear() != VDERR_OK) {
        _iocs_b_putmes(3, 3, 28, 89, "設定の消去に失敗しました");
        keyinp(-1);
        return 2;
      }

      zr_get_config(VD_CFG_SAVED, &config);
      saved_config = config;
#ifndef BOOTSETTING
      needreboot = true;
#endif
      /* Drop WiFi first so SMB cannot reconnect with the previous settings. */
      if (zr_apply(VD_APPLY_WIFI) != VDERR_OK || zr_apply(VD_APPLY_SMB) != VDERR_OK) {
        _iocs_b_putmes(3, 3, 28, 89, "設定の反映に失敗しました");
        keyinp(-1);
      }
#endif
      return 2;
    } else if (c == 'n' || c == 'N' || c == '\x1b') {   // N or ESC
      return 0;
    }
  }
}

//****************************************************************************
// Main
//****************************************************************************

void terminate(int waitkey)
{
  zr_disconnect();
#ifndef BOOTSETTING
  if (waitkey) {
    drawframe2(1, 26, 94, 5, 1, -1);
    _iocs_b_putmes(3, 3, 29, 89, "何かキーを押すと終了します");
    keyinp(-1);
  }
  _iocs_b_color(3);
  _iocs_os_curon();
  _dos_c_width(crtmode);
  if (needreboot) {
    printf("\x1b[1m※設定変更を反映させるためには X68000 Z の再起動が必要です\x1b[0m\n");
  }
  exit(0);
#else
  while (1)
    ;
#endif
}

int main()
{
#ifndef BOOTSETTING
  crtmode = _dos_c_width(-1);
  _dos_c_width(0);
  _iocs_os_curof();

  _dos_super(0);
#endif

  char title[200];
  strcpy(title, "Ｒｅｍｏｔｅ　Ｄｒｉｖｅ　Ｓｅｒｖｉｃｅ　ｆｏｒ　Ｘ６８０００ Ｚ  Version " GIT_REPO_VERSION);
  title[88] = '\0';
  drawframe2(0, 0, strlen(title) + 6, 3, 1, -1);
  drawmsg(3, 1, 3, title);

#ifndef XTEST
  if (setjmp(jenv)) {
    _iocs_b_putmes(3, 3, 27, 89, "X68000 Z Remote Drive Service が見つかりません");
    _iocs_b_putmes(3, 3, 28, 89, "リモートドライブ ファームウェアを書き込んだ Raspberry Pi Pico W を接続してください");
    terminate(true);
  }

  if (zr_connect() < 0) {
    _iocs_b_putmes(3, 3, 27, 89, "MemoLinkZ と通信できません");
    _iocs_b_putmes(3, 3, 28, 89, "接続とファームウェアを確認してください");
    terminate(true);
  }

  {
    struct res_getinfo info;
    if (!zr_getinfo(&info)) {
      _iocs_b_putmes(3, 3, 27, 89, "X68000 Z Remote Drive Service のファームウェアバージョンが合致しません");
      _iocs_b_putmes(3, 3, 28, 89, "同一バージョンのファームウェアを使用してください");
      terminate(true);
    }
#ifndef BOOTSETTING
    zusb_connection = (info.flags & GETINFO_FLAG_ZUSB) != 0;
#endif
  }

  {
    struct res_getstatus st;
    zr_getstatus(&st);
    running_units = st.units;
  }

  zr_get_config(VD_CFG_SAVED, &config);
  saved_config = config;
  zr_get_config(VD_CFG_RUNNING, &running_config);

  sysstatus = zr_sysstatus();
#endif

  /***********************************************************/

  remote_page = sysstatus == VD_PHASE_CONFIGURED;
  int n = remote_page ? ITEM_REMOTE_FIRST : 0;
  int pren = -1;
  bool update = true;
  while (1) {
    if (update) {
      topview();
      while (!isvisible(n)) {
        n = (n + n_itemtbl - 1) % n_itemtbl;
      }
      pren = -1;
      update = false;
    }
    struct itemtbl *it = &itemtbl[n];
    drawmsg(it->x, it->y, 10, getlabel(it, n));
    if (pren != n) {
      show_help1(it);
      pren = n;
    }

    /* キー入力を待ちながら2秒おきに設定状態をチェックする */
    int k;
    do {
#ifndef XTEST
      int newstatus = zr_sysstatus();
      if (sysstatus != newstatus) {
        sysstatus = newstatus;            // 状態が変化したので画面を更新する
        update = true;
        break;
      }
#endif
    } while ((k = keyinp(200)) < 0);
    if (update)
      continue;

    int c = k & 0xff;
    if (c == '\r') {                          /* CR */
      if (it->func == NULL) {
        continue;
      }

      drawmsg(it->x, it->y, 7, getlabel(it, n));
      if (it->help2) _iocs_b_putmes(3, 3, 28, 89, it->help2);
      if (it->help3) drawhelp(3, 3, 29, 89, it->help3);

      int res = it->func(it);
      show_help1(it);
      drawmsg(it->x, it->y, 3, getlabel(it, n));

      if (res == 1) {
        update = isupdconf(n);
        if (applygroup(n)) {
#ifndef XTEST
          apply_item(applygroup(n));
#endif
        } else {
#ifndef XTEST
          if (commit_item(n)) {
            update = true;
          }
#endif
        }
#ifndef BOOTSETTING
        if (isneedreboot(n)) {
          needreboot = true;
        }
#endif
        n++;
        if (n >= n_itemtbl || !isvisible(n)) {
          n--;
        }
        continue;
      } else if (res == 2) {
        update = true;
        n = remote_page ? ITEM_REMOTE_FIRST : 0;
        continue;
      } else if (res == 3) {
        terminate(false);
      }

    } else if (c == '\x1b') {                 /* ESC */
      if (flash_config(NULL) == 3) {
        terminate(false);
      }
      show_help1(it);
    }

    drawmsg(it->x, it->y, 3, getlabel(it, n));
    if (c == '\x0e' || k == 0x3e00) {  /* CTRL+N or ↓ */
      do {
        n = (n + 1) % n_itemtbl;
      } while (!isvisible(n));
    } else if (c == '\x10' || k == 0x3c00) {  /* CTRL+P or ↑ */
      do {
        n = (n + n_itemtbl - 1) % n_itemtbl;
      } while (!isvisible(n));
    } else if (c == '\x02' || k == 0x3b00) {  /* CTRL+B or ← */
      if (n >= ITEM_DETAIL_FIRST && n <= ITEM_DETAIL_LAST) {
        n = ITEM_SSID;
      } else if (it->xn >= 0 && isvisible(it->xn)) {
        n = it->xn;
      }
    } else if (c == '\x06' || k == 0x3d00) {  /* CTRL+F or → */
      if (n >= ITEM_SSID && n <= ITEM_LEFT_LAST) {
        n = ITEM_DETAIL_FIRST;
      } else if (it->xn >= 0 && isvisible(it->xn)) {
        n = it->xn;
      }
    } else if (c == '\t') {                   /* TAB */
      do {
        n = (n + 1) % n_itemtbl;
      } while (!isvisible(n) || !istabstop(n));
#ifdef XTEST
    } else if (c == '+') {
      sysstatus = (sysstatus + 1) > VD_PHASE_CONFIGURED ? VD_PHASE_CONFIGURED : sysstatus + 1;
      update = true;
    } else if (c == '-') {
      sysstatus = (sysstatus - 1) < VD_PHASE_WIFI_DISCONNECTED ? VD_PHASE_WIFI_DISCONNECTED : sysstatus - 1;
      update = true;
#endif
    }
  }
}
