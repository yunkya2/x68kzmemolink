/*
 * Copyright (c) 2024 Yuichi Nakamura (@yunkya2)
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
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <setjmp.h>
#include <x68k/iocs.h>
#include <x68k/dos.h>

#include <config.h>
#include <vd_command.h>

#include "zremotecomm.h"

#ifndef GIT_REPO_VERSION
#define GIT_REPO_VERSION "unknown"
#endif

//****************************************************************************
// Constants
//****************************************************************************

#define PROGNAME  "zremote"

//****************************************************************************
// Global variables
//****************************************************************************

jmp_buf jenv;                       //通信異常時のジャンプ先
struct zr_config config;            //保存されている設定

int needreboot = false;
static struct res_getinfo firmware_info;

//****************************************************************************
// Command table
//****************************************************************************

void cmd_wifi(int argc, char **argv);
void cmd_server(int argc, char **argv);
void cmd_mount(int argc, char **argv);
void cmd_umount(int argc, char **argv);
void cmd_config(int argc, char **argv);
void cmd_erase(int argc, char **argv);
void cmd_stat(int argc, char **argv);

const struct {
  const char *name;
  void (*func)(int argc, char **argv);
  const char *usage;
} cmd_table[] = {
  { "stat",     cmd_stat,     "現在の設定内容一覧表示" },
  { "wifi",     cmd_wifi,     "WiFiアクセスポイントへの接続設定" },
  { "server",   cmd_server,   "Windowsファイル共有サーバへの接続設定" },
  { "mount",    cmd_mount,    "リモートドライブの接続設定" },
  { "umount",   cmd_umount,   "リモートドライブの接続解除" },
  { "config",   cmd_config,   "詳細設定" },
  { "erase",    cmd_erase,    "保存されている設定内容の全消去" },
};

struct usage_message {
  const char *cmdline;
  const char *message;
};

//****************************************************************************
// Utility routine
//****************************************************************************

static void terminate(int code)
{
  zr_disconnect();
  if (needreboot) {
    printf("\x1b[1m※設定変更を反映させるためには X68000 Z の再起動が必要です\x1b[0m\n");
  }
  exit(code);
}

static int getdbpunit(int drive)
{
  int unit = zr_drive_unit(drive);
  struct res_getstatus st;

  if (unit < 0) {
    return -1;
  }

  // 実行中のリモートドライブの範囲外 (ツールドライブなど) は対象外
  zr_getstatus(&st);
  return (unit < st.units) ? unit : -1;
}

static char *normalize_path(char *path)
{
  unsigned char c;
  char *dest = path;
  char *res = path;

  while (*path == '\\' || *path == '/') {
    path++;
  }

  while ((c = *path++) != '\0') {
    if ((c >= 0x81 && c <= 0x9f) || (c >= 0xe0 && c <= 0xfc)) {
      *dest++ = c;
      if ((c = *path++) == '\0') {
        break;
      }
    } else if (c == '\\') {
      c = '/';
    }
    *dest++ = c;
  }
  *dest = '\0';

  return res;
}

static void set_item(int item, const char *value)
{
  if (zr_set_item(item, value) != VDERR_OK) {
    printf(PROGNAME ": 設定の保存に失敗しました\n");
    terminate(1);
  }
}

static void apply(int group)
{
  if (zr_apply(group) != VDERR_OK) {
    printf(PROGNAME ": 設定の反映に失敗しました\n");
    terminate(1);
  }
}

static int getpasswd(const char *prompt, char *passwd, int len)
{
  int res = -1;
  int count = 0;
  int hide = 1;
  char *p = passwd;
  _iocs_b_print(prompt);

  while (1) {
    int k = _iocs_b_keyinp();
    int c = k & 0xff;
    if (c == '\r') {                          // CR
      *p = '\0';
      res = 0;
      break;
    } else if (c == '\x1b' || c == '\x03') {  // ESC or CTRL+C
      break;
    } else if (c == '\t') {                   // TAB
      hide = 1 - hide;
      for (int i = 0; i < count; i++) {
        _iocs_b_print("\b \b");
      }
      for (int i = 0; i < count; i++) {
        _iocs_b_putc(hide ? '*' : passwd[i]);
      }
    } else if (c == '\x17' || c == '\x15' || k == 0x3f00) { // CTRL+W or CTRL+U or CLR
      for (int i = 0; i < count; i++) {
        _iocs_b_print("\b \b");
      }
      count = 0;
      p = passwd;
    } else if (c == '\b') {                   // BS
      if (count > 0) {
        _iocs_b_print("\b \b");
        count--;
        p--;
      }
    } else if (c >= ' ' && c < 0x7f) {
      if (count < len - 1) {
        *p++ = c;
        _iocs_b_putc(hide ? '*' : c);
        count++;
      }
    }
  }

  _iocs_b_print("\r\n");
  return res;
}

static void show_usage(char *name, struct usage_message *m, int w)
{
  int i;
  for (i = 0; i < sizeof(cmd_table) / sizeof(cmd_table[0]); i++) {
    if (strcmp(name, cmd_table[i].name) == 0) {
      break;
    }
  }
  if (i == sizeof(cmd_table) / sizeof(cmd_table[0])) {
    return;
  }

  printf(PROGNAME " %s -- %s\n使用法:\n", cmd_table[i].name, cmd_table[i].usage);

  for (; m->message != NULL; m++) {
    if (m->cmdline && m->cmdline[0] != '#') {
      printf("  " PROGNAME " %s %*s %s\n", cmd_table[i].name, -w, m->cmdline, m->message);
    } else if (m->cmdline) {
      printf("  " PROGNAME " %*s %s\n", -w, m->cmdline + 1, m->message);
    } else {
      printf("%*s %s\n", (int)(4 + strlen(PROGNAME) + strlen(cmd_table[i].name) + w), "", m->message);
    }
  }
}

//****************************************************************************
// zremote wifi
//****************************************************************************

void cmd_wifi_usage(void)
{
  struct usage_message m[] = {
    { "",                        "接続状態を表示" },
    { "-l",                      "接続可能なアクセスポイントを検索" },
    { "<SSID> [-p パスワード]",  "アクセスポイントへ接続" },
    { NULL, NULL }
  };
  show_usage("wifi", m, 25);
  terminate(1);
}

void cmd_wifi_stat(const char *indent)
{
  printf("%s接続状態: ", indent);
  switch (zr_sysstatus()) {
  case VD_PHASE_WIFI_DISCONNECTED:
    printf("未接続");
    break;
  case VD_PHASE_WIFI_CONNECTING:
    printf("接続中");
    break;
  default:
    printf("接続済");
    break;
  }
  printf("\n%sSSID: %s\n", indent, config.wifi_ssid);
}

void cmd_wifi(int argc, char **argv)
{
  int opt_list = 0;
  const char *opt_ssid = NULL;
  const char *opt_passwd = NULL;
  char passwd[65];

  int i;
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "-l") == 0) {
      opt_list = 1;
    } else if (strcmp(argv[i], "-p") == 0) {
      if (++i >= argc) {
        break;
      }
      opt_passwd = argv[i];
    } else if (argv[i][0] == '-') {
      break;
    } else if (opt_ssid == NULL) {
      opt_ssid = argv[i];
    } else {
      break;
    }
  }
  if (i < argc) {
    cmd_wifi_usage();
  }

  if (opt_list) {
    static struct res_wifi_scan res;

    printf("WiFiアクセスポイントを検索中です。しばらくお待ちください...");
    fflush(stdout);

    int status = zr_wifi_scan(&res);

    printf("\033[2K\r");
    if (status != VDERR_OK) {
      printf(PROGNAME ": WiFiアクセスポイントの検索に失敗しました\n");
      terminate(1);
    }
    for (int i = 0; i < res.n_items; i++) {
      printf("%-33s %4d dBm %s\n", res.ap[i].ssid, res.ap[i].rssi,
             res.ap[i].secured ? "暗号化あり" : "暗号化なし");
    }
    return;
  }

  if (opt_ssid == NULL) {
    cmd_wifi_stat("");
    return;
  }

  if (!zr_valid_value(VD_CFG_WIFI_SSID, opt_ssid)) {
    cmd_wifi_usage();
  }

  if (opt_passwd) {
    strncpy(passwd, opt_passwd, sizeof(passwd));
    passwd[sizeof(passwd) - 1] = '\0';
  } else {
    if (getpasswd("Password: ", passwd, sizeof(passwd)) < 0) {
      return;
    }
  }
  if (!zr_valid_value(VD_CFG_WIFI_PASSWORD, passwd)) {
    cmd_wifi_usage();
  }

  set_item(VD_CFG_WIFI_SSID, opt_ssid);
  set_item(VD_CFG_WIFI_PASSWORD, passwd);
  apply(VD_APPLY_WIFI);

  printf("WiFiアクセスポイントへの接続を開始しました\n");
}

//****************************************************************************
// zremote server
//****************************************************************************

void cmd_server_usage(void)
{
  struct usage_message m[] = {
    { "",                                      "接続状態を表示" },
    { "-l",                                    "サーバで利用可能な共有名一覧を表示" },
    { "-s",                                    "X68kの時計をサーバ時刻に同期" },
    { "-t オフセット [-z タイムゾーン文字列]", "時刻同期設定" },
    { "-y 0|1",                                "起動時自動時刻同期の無効化/有効化" },
    { "サーバ名 ユーザ名 [ワークグループ名] [-p パスワード]", "" },
    { NULL,                                    "サーバへ接続" },
    { NULL, NULL }
  };
  show_usage("server", m, 38);
  terminate(1);
}

void cmd_server_stat(const char *indent)
{
  printf("%s接続状態: ", indent);
  switch (zr_sysstatus()) {
  case VD_PHASE_SMB_CONNECTING:
    printf("接続中");
    break;
  case VD_PHASE_SMB_CONNECTED:
    printf("準備中");
    break;
  case VD_PHASE_CONFIGURED:
    printf("接続済");
    break;
  default:
    printf("未接続");
    break;
  }

  printf("\n%sファイル共有サーバ: %s\n", indent, config.smb2_server);
  printf("%sユーザ名: %s\n", indent, config.smb2_user);
  printf("%sワークグループ: %s\n", indent, config.smb2_workgroup);
  printf("%s時刻同期設定: %s (%s)\n", indent, config.tadjust, config.tz);
  printf("%s起動時の自動時刻同期: %u (%s)\n", indent, config.timesync, config.timesync ? "有効" : "無効");
}

void cmd_server(int argc, char **argv)
{
  int opt_list = 0;
  int opt_sync = 0;
  const char *opt_offset = NULL;
  const char *opt_tz = NULL;
  const char *opt_timesync = NULL;
  const char *opt_server = NULL;
  const char *opt_user = NULL;
  const char *opt_workgroup = NULL;
  const char *opt_passwd = NULL;
  char passwd[65];

  int i;
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "-l") == 0) {
      opt_list = 1;
    } else if (strcmp(argv[i], "-s") == 0) {
      opt_sync = 1;
    } else if (strcmp(argv[i], "-t") == 0) {
      if (++i >= argc) {
        break;
      }
      opt_offset = argv[i];
    } else if (strcmp(argv[i], "-z") == 0) {
      if (++i >= argc) {
        break;
      }
      opt_tz = argv[i];
    } else if (strcmp(argv[i], "-y") == 0) {
      if (++i >= argc) {
        break;
      }
      opt_timesync = argv[i];
    } else if (strcmp(argv[i], "-p") == 0) {
      if (++i >= argc) {
        break;
      }
      opt_passwd = argv[i];
    } else if (argv[i][0] == '-') {
      break;
    } else {
      if (opt_server == NULL) {
        opt_server = argv[i];
      } else if (opt_user == NULL) {
        opt_user = argv[i];
      } else if (opt_workgroup == NULL) {
        opt_workgroup = argv[i];
      } else {
        break;
      }
    }
  }
  if (i < argc) {
    cmd_server_usage();
  }

  if (opt_list) {
    static struct res_smb_enum res;

    if (zr_smb_enum(&res) == VDERR_OK) {
      for (int i = 0; i < res.n_items; i++) {
        printf("%-64s\n", res.share[i]);
      }
      return;
    } else {
      printf(PROGNAME ": 共有名一覧の取得に失敗しました\n");
      terminate(1);
    }
    return;
  }

  if (opt_sync) {
    struct res_getinfo res;
    zr_getinfo(&res);

    if (res.year > 0) {
      printf("現在時刻: %04d/%02d/%02d %02d:%02d:%02d\n",
             res.year, res.mon, res.day, res.hour, res.min, res.sec);

      _iocs_timeset(_iocs_timebcd((res.hour << 16) | (res.min << 8) | res.sec));
      _iocs_bindateset(_iocs_bindatebcd((res.year << 16) | (res.mon << 8) | res.day));
    }
    return;
  }

  if (opt_offset || opt_tz || opt_timesync) {
    if (opt_server || (opt_tz && !opt_offset) ||
        (opt_timesync && strcmp(opt_timesync, "0") != 0 && strcmp(opt_timesync, "1") != 0)) {
      cmd_server_usage();
    }
    if (opt_offset) {
      char *end;
      errno = 0;
      (void)strtol(opt_offset, &end, 10);
      if (!*opt_offset || *end || errno || strlen(opt_offset) > 7) {
        cmd_server_usage();
      }
      set_item(VD_CFG_TADJUST, opt_offset);
    }
    if (opt_tz) {
      set_item(VD_CFG_TZ, opt_tz);
    }
    if (opt_timesync) {
      set_item(VD_CFG_TIMESYNC, opt_timesync);
    }
    apply(VD_APPLY_TIME);
    return;
  }

  if (opt_server == NULL || opt_user == NULL) {
    if (opt_server || opt_passwd) {
      cmd_server_usage();
    }
    cmd_server_stat("");
    return;
  }

  if (opt_workgroup == NULL) {
    opt_workgroup = "WORKGROUP";
  }

  if (opt_passwd) {
    strncpy(passwd, opt_passwd, sizeof(passwd));
    passwd[sizeof(passwd) - 1] = '\0';
  } else {
    if (getpasswd("Password: ", passwd, sizeof(passwd)) < 0) {
      return;
    }
  }

  if (!zr_valid_value(VD_CFG_SMB_SERVER, opt_server) ||
      !zr_valid_value(VD_CFG_SMB_USER, opt_user) ||
      !zr_valid_value(VD_CFG_SMB_WORKGROUP, opt_workgroup) ||
      !zr_valid_value(VD_CFG_SMB_PASSWORD, passwd)) {
    cmd_server_usage();
  }

  set_item(VD_CFG_SMB_SERVER, opt_server);
  set_item(VD_CFG_SMB_USER, opt_user);
  set_item(VD_CFG_SMB_WORKGROUP, opt_workgroup);
  set_item(VD_CFG_SMB_PASSWORD, passwd);
  apply(VD_APPLY_SMB);

  printf("ファイル共有サーバへの接続を開始しました\n");
}

//****************************************************************************
// zremote mount
//****************************************************************************

void cmd_mount_usage(void)
{
  struct usage_message m[] = {
    { "",                              "マウント状態の表示" },
    { "ドライブ名: [共有名/フォルダ]", "マウント先の表示・変更" },
    { "-D ドライブ名:",                "マウント解除" },
    { "#umount ドライブ名:",           "\t\t〃" },
    { "-n ドライブ数",                 "次回起動時のドライブ数設定(0-7) (※要再起動)" },
    { NULL, NULL }
  };
  show_usage("mount", m, 30);
  terminate(1);
}

void cmd_mount_stat(const char *indent)
{
  char unit2drive[ZR_REMOTE_MAX];
  char toolsdrive = '?';
  struct res_getstatus st;

  zr_getstatus(&st);

  for (int i = 0; i < ZR_REMOTE_MAX; i++) {
    unit2drive[i] = '?';
  }

  for (int drive = 26; drive >= 1; drive--) {
    int unit = zr_drive_unit(drive);
    if (unit >= 0 && unit < st.units && unit < ZR_REMOTE_MAX) {
      unit2drive[unit] = drive + 'A' - 1;
    } else if ((st.flags & VD_STAT_TOOLS) && unit == st.units) {
      toolsdrive = drive + 'A' - 1;
    }
  }

  for (int i = 0; i < config.remoteunit; i++) {
    printf("%s%c: %s\n", indent, unit2drive[i], config.remote[i]);
  }

  if (st.flags & VD_STAT_TOOLS) {
    printf("%s%c: (ツールドライブ)\n", indent, toolsdrive);
  }
}

void cmd_mount(int argc, char **argv)
{
  int opt_umount = 0;
  int opt_drives_remote = -1;
  const char *opt_path = NULL;
  int unit = -1;
  int drive = '?';

  int i;
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "-D") == 0) {
      opt_umount = 1;
    } else if (strcmp(argv[i], "-n") == 0) {
      if (++i >= argc) {
        break;
      }
      opt_drives_remote = atoi(argv[i]);
      if (opt_drives_remote < 0 || opt_drives_remote > ZR_REMOTE_MAX) {
        cmd_mount_usage();
      }
    } else if (argv[i][0] == '-') {
      break;
    } else if (unit < 0) {
      drive = argv[i][0] & 0xdf;
      if (strlen(argv[i]) == 2 && drive >= 'A' && drive <= 'Z' && argv[i][1] == ':') {
        if ((unit = getdbpunit(drive - 'A' + 1)) < 0) {
          printf(PROGNAME ": ドライブ%c:はリモートドライブではありません\n", drive);
          terminate(1);
        }
      } else {
        break;
      }
    } else if (opt_path == NULL) {
      opt_path = normalize_path(argv[i]);
    } else {
      break;
    }
  }
  if (i < argc) {
    cmd_mount_usage();
  }

  if (opt_drives_remote >= 0) {
    char value[2];

    if (unit >= 0 || opt_umount || opt_path) {
      cmd_mount_usage();
    }
    value[0] = '0' + opt_drives_remote;
    value[1] = '\0';
    set_item(VD_CFG_REMOTE_UNITS, value);
    needreboot = true;
    return;
  }

  if (unit < 0) {
    cmd_mount_stat("");
    return;
  }

  if (!opt_umount && !opt_path) {
    printf("%c: %s\n", drive, config.remote[unit]);
    return;
  } else if (opt_umount && opt_path) {
    cmd_mount_usage();
  }

  if (_dos_drvctrl(9, drive - '@') < 0) {
    printf(PROGNAME ": ドライブ%c:でオープンしているファイルがあります\n", drive);
    terminate(1);
  }

  _dos_fflush();

  if (zr_set_mount(unit, opt_umount ? "" : opt_path) != VDERR_OK) {
    printf(PROGNAME ": ドライブ%c:のマウントに失敗しました\n", drive);
    terminate(1);
  }
}

//****************************************************************************
// zremote umount
//****************************************************************************

void cmd_umount_usage(void)
{
  struct usage_message m[] = {
    { "ドライブ名:", "マウント解除" },
    { NULL, NULL }
  };
  show_usage("umount", m, 20);
  terminate(1);
}

void cmd_umount(int argc, char **argv)
{
  if (--argc <= 0) {
    cmd_umount_usage();
    return;
  }
  argv++;

  int drive = (*argv)[0] & 0xdf;
  if (!(strlen(*argv) == 2 &&
        drive >= 'A' && drive <= 'Z' &&
        (*argv)[1] == ':')) {
    cmd_umount_usage();
  }

  int unit;

  if ((unit = getdbpunit(drive - 'A' + 1)) < 0) {
    printf(PROGNAME ": ドライブ%c:はリモートドライブではありません\n", drive);
    terminate(1);
  }

  if (_dos_drvctrl(9, drive - '@') < 0) {
    printf(PROGNAME ": ドライブ%c:でオープンしているファイルがあります\n", drive);
    terminate(1);
  }

  _dos_fflush();

  if (zr_set_mount(unit, "") != VDERR_OK) {
    printf(PROGNAME ": ドライブ%c:のマウント解除に失敗しました\n", drive);
    terminate(1);
  }
}

//****************************************************************************
// zremote config
//****************************************************************************

void cmd_config_usage(void)
{
  struct usage_message m[] = {
    { "",       "保存済みの詳細設定を表示" },
    { "-t 0|1", "ツールドライブの無効化/有効化 (※要再起動)" },
    { "-m 0|1", "Mimic Xアプリ接続の無効化/有効化 (※要再起動)" },
    { "-p 0|1", "Mimic Xゲームパッドの無効化/有効化 (※要再起動)" },
    { "-u 0|1", "USB IDモードの設定 (※要再起動)" },
    { "-n 名前", "Mimic Xの機器名の設定 (最大29文字、空文字で既定値) (※要再起動)" },
    { NULL, NULL }
  };
  show_usage("config", m, 10);
  terminate(1);
}

void cmd_config_stat(const char *indent)
{
  printf("%sツールドライブ: %u (%s)\n", indent, (unsigned)config.toolsdrive,
         config.toolsdrive ? "有効" : "無効");
  printf("%sMimic Xアプリ接続: %u (%s)\n", indent, (unsigned)config.mimic,
         config.mimic ? "有効" : "無効");
  if (config.mimic) {
    printf("%sMimic Xゲームパッド: %u (%s)\n", indent, (unsigned)config.mimic_pad,
           config.mimic_pad ? "有効" : "無効");
    printf("%sUSB IDモード: %u (%s)\n", indent, (unsigned)config.usbid,
           config.usbid ? "X68000 Z keyboard" : "デフォルト");
    printf("%sMimic X機器名: %s\n", indent, config.mimic_name);
  }
}

void cmd_config(int argc, char **argv)
{
  enum { TOOLS, MIMIC, MIMICPAD, USBID, NAME, ITEM_COUNT };
  static const char *const options[ITEM_COUNT] = { "-t", "-m", "-p", "-u", "-n" };
  static const int ids[ITEM_COUNT] = {
    VD_CFG_TOOLSDRIVE, VD_CFG_MIMIC, VD_CFG_MIMICPAD, VD_CFG_USBID,
    VD_CFG_MIMICNAME,
  };
  const char *values[ITEM_COUNT] = {0};

  if (argc == 1) {
    cmd_config_stat("");
    return;
  }

  for (int arg = 1; arg < argc; arg += 2) {
    int item = 0;
    while (item < ITEM_COUNT && strcmp(argv[arg], options[item])) {
      item++;
    }
    if (item == ITEM_COUNT || arg + 1 >= argc ||
        (item != NAME && strcmp(argv[arg + 1], "0") && strcmp(argv[arg + 1], "1"))) {
      cmd_config_usage();
      return;
    }
    values[item] = argv[arg + 1];
  }

  if (values[NAME] && !zr_valid_value(VD_CFG_MIMICNAME, values[NAME])) {
    printf(PROGNAME ": 機器名は29文字以内のASCII文字で指定してください。\n");
    terminate(1);
    return;
  }

  bool mimic_enabled = values[MIMIC] ? values[MIMIC][0] == '1' : config.mimic;
  if (values[USBID] && !mimic_enabled) {
    printf(PROGNAME ": USBIDを設定するにはMIMICを有効にしてください。\n");
    terminate(1);
    return;
  }

  // MIMIC must be saved before USBID, regardless of argument order.
  for (int item = 0; item < ITEM_COUNT; item++) {
    if (values[item]) {
      set_item(ids[item], values[item]);
      needreboot = true;
    }
  }
}

//****************************************************************************
// zremote erase
//****************************************************************************

void cmd_erase_usage(void)
{
  struct usage_message m[] = {
    { "", "保存済み設定内容の全消去" },
    { NULL, NULL }
  };
  show_usage("erase", m, 19);
  terminate(1);
}

void cmd_erase(int argc, char **argv)
{
  if (argc != 1) {
    cmd_erase_usage();
  }

  printf("保存されている設定内容を全消去します。よろしいですか? (y/n):");
  fflush(stdout);

  int k = _iocs_b_keyinp() & 0xff;
  if (k != 'y') {
    printf("\n中止しました\n");
    terminate(1);
  }

  if (zr_flash_clear() != VDERR_OK) {
    printf("\n" PROGNAME ": 設定内容の全消去に失敗しました\n");
    terminate(1);
  }
  printf("\n設定内容を全消去しました\n");
  needreboot = true;
}

//****************************************************************************
// zremote stat
//****************************************************************************

void cmd_stat_usage(void)
{
  struct usage_message m[] = {
    { "", "現在の設定内容一覧を表示します" },
    { NULL, NULL }
  };
  show_usage("stat", m, 20);
  terminate(1);
}

void cmd_stat(int argc, char **argv)
{
  if (argc > 1) {
    cmd_stat_usage();
  }

  struct res_getstatus st;
  zr_getstatus(&st);
  if (st.flags & VD_STAT_PENDING) {
    needreboot = true;
  }

  printf("[version]\n");
  printf(" zremote: %s\n", GIT_REPO_VERSION);
  printf(" Pico: %.*s\n", (int)sizeof(firmware_info.verstr), (char *)firmware_info.verstr);
  printf("[wifi]\n");
  cmd_wifi_stat(" ");
  printf("[server]\n");
  cmd_server_stat(" ");
  printf("[mount]\n");
  cmd_mount_stat(" ");
  printf("[config]\n");
  cmd_config_stat(" ");
}

//****************************************************************************
// Main routine
//****************************************************************************

void usage(void)
{
  printf(
    "X68000 Z Remote Drive Service version " GIT_REPO_VERSION "\n"
    "使用法: " PROGNAME " サブコマンド名 [引数]\n\n"
    "以下のサブコマンドが利用できます (-h でヘルプ表示)\n"
  );
  for (int i = 0; i < sizeof(cmd_table) / sizeof(cmd_table[0]); i++) {
    if (cmd_table[i].usage[0] != '#') {
      printf("  " PROGNAME " %-12s%s\n", cmd_table[i].name, cmd_table[i].usage);
    }
  }
  terminate(1);
}

int main(int argc, char **argv)
{
  _iocs_b_super(0);

  int connected = zr_connect();
  if (connected < 0) {
    printf(PROGNAME ": MemoLinkZに接続できません。接続とファームウェアを確認してください\n");
    exit(1);
  }

  if (setjmp(jenv)) {
    printf(PROGNAME ": MemoLinkZとの通信に失敗しました\n");
    terminate(1);
  }

  if (!zr_getinfo(&firmware_info)) {
    printf(PROGNAME ": X68000 Z Remote Drive Service のファームウェアバージョンが合致しません\n");
    terminate(1);
  }

  zr_get_config(VD_CFG_SAVED, &config);

  if (argc < 2) {
    cmd_stat(0, NULL);
    terminate(0);
  }

  for (int i = 0; i < sizeof(cmd_table) / sizeof(cmd_table[0]); i++) {
    if (strcmp(argv[1], cmd_table[i].name) == 0) {
      cmd_table[i].func(argc - 1, &argv[1]);
      terminate(0);
    }
  }

  usage();
  return 1;
}
