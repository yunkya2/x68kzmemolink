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

#include <errno.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <x68k/iocs.h>
#include <x68k/dos.h>

#include "config.h"
#include "vd_command.h"
#include "vd_scsi.h"
#include "vd_service.h"
#include "zusbcomm.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define MEMBLK_TOP      (*(char **)0x1c20)  /* Human68k work area: first memory block */
#define REMOTE_MAX      8

/* Human68k device header */
struct devheader {
  struct devheader *next;
  uint16_t attr;
  void *strategy;
  void *interrupt;
  char name[8];
} __attribute__((__packed__, __aligned__(2)));

/****************************************************************************
 * Private Data
 ****************************************************************************/

static vd_service_func_t g_service;
static struct res_wifi_scan g_scan;
static struct res_smb_enum g_shares;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static struct devheader *find_nuldev(void)
{
  char *p = MEMBLK_TOP;

  while (memcmp(p, "NUL     ", 8) != 0) {
    p += 2;
  }

  return (struct devheader *)(p - 14);
}

static struct devheader *find_device(const char *name)
{
  struct devheader *dh;
  struct devheader *found = NULL;

  /* The chain ends with a next pointer of -1 */
  for (dh = find_nuldev(); (intptr_t)dh != -1; dh = dh->next) {
    if (!memcmp(dh->name, name, 8)) {
      found = dh;
      break;
    }
  }

  return found;
}

static const char *errstr(int status)
{
  switch (status) {
  case VDERR_EINVAL:
    return "設定項目または値が不正です";
  case VDERR_EBUSY:
    return "処理中です";
  case VDERR_ENET:
    return "ネットワーク接続に失敗しました";
  default:
    return "入出力エラーです";
  }
}

/* Reads an item into value[VD_CFG_VALUE_MAX]; returns false on failure */
static bool get_item(uint8_t item, int source, char *value)
{
  struct cmd_getconfig cmd = {CMD_GETCONFIG, item, source, 0};
  struct res_getconfig res;

  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
      res.status != VDERR_OK) {
    return false;
  }

  memcpy(value, res.value, VD_CFG_VALUE_MAX);
  value[VD_CFG_VALUE_MAX - 1] = '\0';
  return true;
}

static bool set_item(uint8_t item, const char *value)
{
  struct cmd_setconfig cmd;
  struct res_setconfig res;

  if (strlen(value) >= VD_CFG_VALUE_MAX) {
    printf("設定値が長すぎます\n");
    return false;
  }

  memset(&cmd, 0, sizeof(cmd));
  cmd.command = CMD_SETCONFIG;
  cmd.item = item;
  strcpy(cmd.value, value);

  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0) {
    printf("通信に失敗しました\n");
    return false;
  }
  if (res.status != VDERR_OK) {
    printf("設定の保存に失敗しました: %s\n", errstr(res.status));
    return false;
  }

  return true;
}

static int unit_for_drive(int drive)
{
  struct dos_dpbptr dpb;

  if (_dos_getdpb(drive, &dpb) < 0 || !dpb.driver || dpb.unit >= REMOTE_MAX ||
      memcmp((char *)dpb.driver + 14, CONFIG_DEVNAME, 8)) {
    return -1;
  }
  return dpb.unit;
}

static bool saved_smb_units(unsigned *count)
{
  unsigned units;
  char value[VD_CFG_VALUE_MAX];
  int source = VD_CFG_SAVED;

  if (!get_item(VD_CFG_REMOTE_UNITS, source, value)) {
    return false;
  }
  if (value[0]) {
    if (value[1] || value[0] < '0' || value[0] > '8') {
      return false;
    }
    units = value[0] - '0';
  } else {
    units = 0;
    while (units < REMOTE_MAX) {
      if (!get_item(VD_CFG_REMOTE0 + units, source, value)) {
        return false;
      }
      if (!value[0]) {
        break;
      }
      units++;
    }
  }
  if (!get_item(VD_CFG_TOOLSDRIVE, source, value)) {
    return false;
  }
  if (units == REMOTE_MAX && value[0] != '0') {
    units--;
  }
  *count = units;
  return true;
}

static bool show_remote(unsigned first, unsigned last, int source,
                         unsigned units, const char *indent)
{
  char drives[REMOTE_MAX] = {0};
  char value[VD_CFG_VALUE_MAX];

  if (source == VD_CFG_SAVED && !saved_smb_units(&units)) {
    return false;
  }
  if (units > REMOTE_MAX) {
    return false;
  }
  if (!units) {
    return true;
  }

  /* Resolve each unit from Human68k's DPBs; drive letters need not be
   * consecutive and a saved unit may not have a drive until the next boot.
   */
  for (int drive = 1; drive <= 26; drive++) {
    int unit = unit_for_drive(drive);
    if (unit >= 0 && !drives[unit]) {
      drives[unit] = 'A' + drive - 1;
    }
  }
  for (unsigned unit = first; unit < units && unit <= last; unit++) {
    if (!get_item(VD_CFG_REMOTE0 + unit, source, value)) {
      return false;
    }
    if (drives[unit]) {
      printf("%s%c: %s\n", indent, drives[unit], value[0] ? value : "未設定");
    } else if (value[0]) {
      printf("%s未割当(ユニット%u): %s\n", indent, unit, value);
    }
  }
  return true;
}

static int show_config(uint8_t first, uint8_t last, int source,
                       unsigned units, const char *indent)
{
  char value[VD_CFG_VALUE_MAX];

  if (first >= VD_CFG_REMOTE0) {
    if (!show_remote(first - VD_CFG_REMOTE0, last - VD_CFG_REMOTE0,
                      source, units, indent)) {
      printf("設定の取得に失敗しました\n");
      return 1;
    }
    return 0;
  }
  for (uint8_t item = first; item <= last; item++) {
    if (item == VD_CFG_WIFI_PASSWORD || item == VD_CFG_SMB_PASSWORD) {
      continue;
    }
    if (!get_item(item, source, value)) {
      printf("設定の取得に失敗しました\n");
      return 1;
    }
    static const char *const names[] = {
      "", "WiFi SSID", "WiFiパスワード", "SMBサーバ", "SMBユーザ名", "SMBパスワード",
      "ワークグループ", "時刻補正(秒)", "タイムゾーン", "設定SMBドライブ数"
    };
    printf("%s%s: %s\n", indent, names[item], value);
  }
  return 0;
}

static int show_wifi_status(int source, const char *indent)
{
  return show_config(VD_CFG_WIFI_SSID, VD_CFG_WIFI_PASSWORD,
                     source, 0, indent);
}

static int show_server_status(int source, const char *indent)
{
  return show_config(VD_CFG_SMB_SERVER, VD_CFG_TZ, source, 0, indent);
}

static int show_mount_status(int source, unsigned units, const char *indent)
{
  return show_config(VD_CFG_REMOTE0, VD_CFG_REMOTE0 + REMOTE_MAX - 1,
                     source, units, indent);
}

static int show_tools_status(int source, unsigned units, const char *indent)
{
  char value[VD_CFG_VALUE_MAX];
  char drive_name = 0;

  if (!get_item(VD_CFG_TOOLSDRIVE, source, value) ||
      (source == VD_CFG_SAVED && !saved_smb_units(&units))) {
    printf("設定の取得に失敗しました\n");
    return 1;
  }
  if (value[0] == '0') {
    printf("%sツールドライブ: 無効\n", indent);
    return 0;
  }
  bool assigned = true;
  if (source == VD_CFG_SAVED) {
    struct cmd_getstatus cmd = {CMD_GETSTATUS};
    struct res_getstatus res;

    if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
        res.status != VDERR_OK) {
      return 1;
    }
    assigned = (res.flags & VD_STAT_TOOLS) && units == res.units;
  }
  for (int drive = 1; assigned && drive <= 26; drive++) {
    if (unit_for_drive(drive) == (int)units) {
      drive_name = 'A' + drive - 1;
      break;
    }
  }
  if (drive_name) {
    printf("%sツールドライブ: %c: MemoLinkZTools (読み取り専用)\n", indent, drive_name);
  } else {
    printf("%sツールドライブ: 有効 / MemoLinkZTools (読み取り専用・未割当)\n", indent);
  }
  return 0;
}

static int cmd_tools(int argc, char **argv)
{
  if (!argc) {
    struct cmd_getstatus cmd = {CMD_GETSTATUS};
    struct res_getstatus res;

    if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
        res.status != VDERR_OK) {
      return 1;
    }
    printf("動作中の設定:\n");
    if (show_tools_status(VD_CFG_RUNNING, res.units, "  ")) {
      return 1;
    }
    printf("保存済みの設定:\n");
    return show_tools_status(VD_CFG_SAVED, res.units, "  ");
  }
  if (argc != 1 || (strcmp(argv[0], "0") && strcmp(argv[0], "1"))) {
    return 1;
  }
  if (!set_item(VD_CFG_TOOLSDRIVE, argv[0])) {
    return 1;
  }
  printf("ツールドライブ設定を保存しました。反映にはX68000ZとPicoの電源を入れ直してください\n");
  return 0;
}

static bool show_items(const char *title, int source, unsigned units)
{
  printf("%s:\n", title);
  return !show_wifi_status(source, "  ") &&
         !show_server_status(source, "  ") &&
         !show_config(VD_CFG_REMOTE_UNITS, VD_CFG_REMOTE_UNITS,
                      source, units, "  ") &&
         !show_mount_status(source, units, "  ") &&
         !show_tools_status(source, units, "  ");
}

static int cmd_stat(void)
{
  static const char *const net[] = {"未接続", "接続中", "接続済", "WiFi接続済(SMB未設定)"};
  struct cmd_getstatus cmd = {CMD_GETSTATUS};
  struct res_getstatus res;

  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
      res.status != VDERR_OK) {
    printf("接続状態の取得に失敗しました\n");
    return 1;
  }

  printf("接続状態: %s\n", res.net < 4 ? net[res.net] : "?");
  printf("SMBドライブ数: %d\n", res.units);
  printf("合計ドライブ数: %d\n", res.units + !!(res.flags & VD_STAT_TOOLS));
  printf("フラッシュ設定: %s\n", (res.flags & VD_STAT_SAVED) ? "保存済み" : "未保存(デフォルト値)");
  if (!show_items("動作中の設定", VD_CFG_RUNNING, res.units) ||
      ((res.flags & VD_STAT_PENDING) &&
       !show_items("保存済みの設定(未反映の変更あり)", VD_CFG_SAVED, res.units))) {
    printf("設定の取得に失敗しました\n");
    return 1;
  }
  return 0;
}

static int cmd_scan(void);
static int cmd_shares(void);
static int apply_config(unsigned group);

/* Validate all supplied values before the first flash write. */
static bool valid_value(uint8_t item, const char *value)
{
  size_t limit = item == VD_CFG_WIFI_SSID ? 32 :
                 item == VD_CFG_SMB_WORKGROUP ? 31 :
                 item >= VD_CFG_REMOTE0 ? 127 : 63;

  if (strlen(value) > limit || strchr(value, '\r') || strchr(value, '\n') ||
      ((item == VD_CFG_WIFI_PASSWORD || item == VD_CFG_SMB_PASSWORD) &&
       !strcmp(value, "*"))) {
    printf("設定項目%uの値が不正です\n", item);
    return false;
  }
  for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
    if (*p < 32) {
      printf("設定値に制御文字を指定できません\n");
      return false;
    }
  }
  return true;
}

static bool read_password(char *value)
{
  size_t n = 0;

  printf("パスワード(ESCで中止): ");
  fflush(stdout);
  while (1) {
    int c = _iocs_b_keyinp() & 255;
    if (c == 27) {
      printf("\n中止しました\n");
      return false;
    }
    if (c == '\r') {
      value[n] = '\0';
      printf("\n");
      return true;
    }
    if (c == '\b' && n) {
      n--;
      printf("\b \b");
    } else if (c >= 32 && c < 127 && n < 63) {
      value[n++] = c;
      putchar('*');
    }
    fflush(stdout);
  }
}

static int cmd_wifi(int argc, char **argv)
{
  const char *ssid = NULL;
  const char *password = NULL;
  char entered[64];

  if (!argc) {
    return show_wifi_status(VD_CFG_SAVED, "");
  }
  if (argc == 1 && !strcmp(argv[0], "-l")) {
    return cmd_scan();
  }
  for (int i = 0; i < argc; i++) {
    if (!strcmp(argv[i], "-p") && i + 1 < argc && !password) {
      password = argv[++i];
    } else if (argv[i][0] != '-' && !ssid) {
      ssid = argv[i];
    } else {
      return 1;
    }
  }
  if (!ssid || !valid_value(VD_CFG_WIFI_SSID, ssid) ||
      (password && !valid_value(VD_CFG_WIFI_PASSWORD, password))) {
    return 1;
  }
  if (!password) {
    if (!read_password(entered)) {
      return 1;
    }
    password = entered;
  }
  if (!valid_value(VD_CFG_WIFI_PASSWORD, password) ||
      !set_item(VD_CFG_WIFI_PASSWORD, password) || !set_item(VD_CFG_WIFI_SSID, ssid)) {
    return 1;
  }
  return apply_config(VD_APPLY_WIFI);
}

static int sync_time(void)
{
  struct cmd_getinfo cmd = {CMD_GETINFO};
  struct res_getinfo res;

  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
      !res.year || res.version != PROTO_VERSION) {
    printf("サーバ時刻を取得できません\n");
    return 1;
  }
  _iocs_timeset(_iocs_timebcd((res.hour << 16) | (res.min << 8) | res.sec));
  _iocs_bindateset(_iocs_bindatebcd((res.year << 16) | (res.mon << 8) | res.day));
  printf("%04u/%02u/%02u %02u:%02u:%02u\n", res.year, res.mon, res.day,
         res.hour, res.min, res.sec);
  return 0;
}

static int cmd_server(int argc, char **argv)
{
  const char *pos[3] = {NULL, NULL, "WORKGROUP"};
  const char *password = NULL;
  const char *offset = NULL;
  const char *tz = NULL;
  char entered[64];
  int n = 0;

  if (!argc) {
    return show_server_status(VD_CFG_SAVED, "");
  }
  if (argc == 1 && !strcmp(argv[0], "-l")) {
    return cmd_shares();
  }
  if (argc == 1 && !strcmp(argv[0], "-s")) {
    return sync_time();
  }
  for (int i = 0; i < argc; i++) {
    if ((!strcmp(argv[i], "-p") || !strcmp(argv[i], "-t") ||
         !strcmp(argv[i], "-z")) && i + 1 < argc) {
      char option = argv[i][1];
      const char **dest = option == 'p' ? &password : option == 't' ? &offset : &tz;
      if (*dest) {
        return 1;
      }
      *dest = argv[++i];
    } else if (argv[i][0] != '-' && n < 3) {
      pos[n++] = argv[i];
    } else {
      return 1;
    }
  }
  if (offset || tz) {
    char *end;
    if (n || password || !offset) {
      return 1;
    }
    errno = 0;
    (void)strtol(offset, &end, 10);
    if (!*offset || *end || errno || strlen(offset) > 7 ||
        (tz && !valid_value(VD_CFG_TZ, tz))) {
      return 1;
    }
    if (!set_item(VD_CFG_TADJUST, offset) || (tz && !set_item(VD_CFG_TZ, tz))) {
      return 1;
    }
  } else {
    if (n < 2 || !valid_value(VD_CFG_SMB_SERVER, pos[0]) ||
        !valid_value(VD_CFG_SMB_USER, pos[1]) ||
        !valid_value(VD_CFG_SMB_WORKGROUP, pos[2]) ||
        (password && !valid_value(VD_CFG_SMB_PASSWORD, password))) {
      return 1;
    }
    if (!password) {
      if (!read_password(entered)) {
        return 1;
      }
      password = entered;
    }
    if (!valid_value(VD_CFG_SMB_PASSWORD, password) ||
        !set_item(VD_CFG_SMB_PASSWORD, password) ||
        !set_item(VD_CFG_SMB_USER, pos[1]) ||
        !set_item(VD_CFG_SMB_WORKGROUP, pos[2]) ||
        !set_item(VD_CFG_SMB_SERVER, pos[0])) {
      return 1;
    }
  }
  return apply_config(offset ? VD_APPLY_TIME : VD_APPLY_SMB);
}

static int drive_unit(const char *name)
{
  int drive = toupper((unsigned char)name[0]);
  int unit = -1;

  if (strlen(name) == 2 && name[1] == ':' && drive >= 'A' && drive <= 'Z') {
    unit = unit_for_drive(drive - 'A' + 1);
  }
  if (unit < 0) {
    printf("ドライブ%sはZREMOTEドライブではありません\n", name);
  }
  return unit;
}

static int cmd_mount(int argc, char **argv, bool remove)
{
  char value[VD_CFG_VALUE_MAX];
  int unit;

  if (!remove && argc == 2 && !strcmp(argv[0], "-n")) {
    if (strlen(argv[1]) != 1 || argv[1][0] < '0' || argv[1][0] > '8' ||
        !set_item(VD_CFG_REMOTE_UNITS, argv[1])) {
      return 1;
    }
    printf("ドライブ数を保存しました。反映にはX68000ZとPicoの電源を入れ直してください\n");
    return 0;
  }
  if (!remove && argc && !strcmp(argv[0], "-D")) {
    remove = true;
    argc--;
    argv++;
  }
  if (!argc && !remove) {
    return show_mount_status(VD_CFG_SAVED, REMOTE_MAX, "");
  }
  if (argc < 1 || argc > (remove ? 1 : 2) || (unit = drive_unit(argv[0])) < 0) {
    return 1;
  }
  struct cmd_getstatus status_cmd = {CMD_GETSTATUS};
  struct res_getstatus status;

  if (g_service(VD_SERVICE_SYSTEM, &status_cmd, sizeof(status_cmd), &status, sizeof(status)) < 0 ||
      status.status != VDERR_OK) {
    return 1;
  }
  if (unit >= status.units) {
    printf("このドライブはSMBドライブではありません\n");
    return 1;
  }
  if (argc == 1 && !remove) {
    if (!get_item(VD_CFG_REMOTE0 + unit, VD_CFG_SAVED, value)) {
      return 1;
    }
    printf("%s %s\n", argv[0], value);
    return 0;
  }
  if (_dos_drvctrl(9, toupper((unsigned char)argv[0][0]) - 'A' + 1) < 0) {
    printf("このドライブでオープンしているファイルがあります\n");
    return 1;
  }
  if (remove) {
    value[0] = '\0';
  } else {
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)argv[1];
    while (*p == '/' || *p == '\\') {
      p++;
    }
    while (*p && n < sizeof(value) - 1) {
      unsigned char c = *p++;
      if ((c >= 0x81 && c <= 0x9f) || (c >= 0xe0 && c <= 0xfc)) {
        if (!*p || n + 2 >= sizeof(value)) {
          return 1;
        }
        value[n++] = c;
        value[n++] = *p++;
      } else {
        value[n++] = c == '\\' ? '/' : c;
      }
    }
    value[n] = '\0';
    if (*p || !n || !valid_value(VD_CFG_REMOTE0 + unit, value)) {
      return 1;
    }
  }
  struct cmd_setconfig cmd = {0};
  struct res_setconfig res = {0};

  _dos_fflush();
  cmd.command = CMD_SETRMTDRV;
  cmd.item = unit;
  strcpy(cmd.value, value);
  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
      res.status != VDERR_OK) {
    printf("マウント先の変更に失敗しました。接続状態とパスを確認してください\n");
    return 1;
  }
  printf("設定を保存して反映しました(ドライブ数は変更しません)\n");
  return 0;
}

static bool wifi_scan(void)
{
  struct cmd_wifi_scan cmd = {CMD_WIFI_SCAN};

  printf("WiFiアクセスポイントを検索中です。しばらくお待ちください...\n");
  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &g_scan, sizeof(g_scan)) < 0 ||
      g_scan.status != VDERR_OK) {
    printf("WiFiアクセスポイントの検索に失敗しました\n");
    g_scan.n_items = 0;
    return false;
  }

  return true;
}

static bool smb_enum(void)
{
  struct cmd_smb_enum cmd = {CMD_SMB_ENUM};

  printf("保存済みの設定でSMBサーバへ接続中です...\n");
  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &g_shares, sizeof(g_shares)) < 0 ||
      g_shares.status != VDERR_OK) {
    printf("共有名一覧の取得に失敗しました。WiFiとサーバの設定を確認してください%s\n",
           g_shares.status == VDERR_EINVAL ? " (未設定)" : "");
    g_shares.n_items = 0;
    return false;
  }

  return true;
}

static int cmd_scan(void)
{
  if (!wifi_scan()) {
    return 1;
  }

  for (int i = 0; i < g_scan.n_items && i < VD_WIFI_AP_MAX; i++) {
    printf("%-33s %4d dBm %s\n", g_scan.ap[i].ssid, g_scan.ap[i].rssi,
           g_scan.ap[i].secured ? "暗号化あり" : "暗号化なし");
  }

  return 0;
}

static int cmd_shares(void)
{
  if (!smb_enum()) {
    return 1;
  }

  for (int i = 0; i < g_shares.n_items && i < VD_SMB_SHARE_MAX; i++) {
    printf("%s\n", g_shares.share[i]);
  }

  return 0;
}

static int cmd_simple(uint8_t command, const char *done)
{
  uint8_t cmd = command;
  struct res_setconfig res;

  if (g_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
      res.status != VDERR_OK) {
    printf("処理に失敗しました\n");
    return 1;
  }

  printf("%s\n", done);
  return 0;
}

static int apply_config(unsigned group)
{
  uint8_t cmd[2] = {CMD_APPLYCONFIG, group};
  struct res_setconfig res = {0};

  _dos_fflush();
  if (g_service(VD_SERVICE_SYSTEM, cmd, sizeof(cmd), &res, sizeof(res)) < 0 ||
      res.status != VDERR_OK) {
    printf("保存しましたが反映に失敗しました。接続状態を確認して再実行してください\n");
    return 1;
  }
  if (group == VD_APPLY_TIME) {
    printf("設定を保存して反映しました\n");
  } else {
    printf("設定を保存して再接続を開始しました。statで接続状態を確認してください\n");
  }
  return 0;
}

static void usage(void)
{
  printf("使用法: zremotecli [サブコマンド] (省略時はstat)\n"
         "  stat                         接続状態と動作中・保存済み設定を表示\n"
         "  wifi                         保存済みWiFi設定を表示\n"
         "  wifi -l                      接続可能なアクセスポイントを検索\n"
         "  wifi <SSID> [-p パスワード]   WiFi接続設定を変更\n"
         "  server                       保存済みサーバ・時刻設定を表示\n"
         "  server -l                    共有名一覧を表示\n"
         "  server -s                    X68000の時計をサーバ時刻に同期\n"
         "  server -t 補正秒数 [-z TZ]   時刻補正とタイムゾーンを設定\n"
         "  server サーバ名 ユーザ名 [ワークグループ名] [-p パスワード]\n"
         "                               SMBサーバ接続設定を変更\n"
         "  mount [ドライブ名: [共有名/フォルダ]]\n"
         "                               マウント先を表示・変更\n"
         "  mount -n ドライブ数          次回起動時のドライブ数(0-8)を設定\n"
         "  mount -D ドライブ名:         マウント解除(umountと同じ)\n"
         "  umount ドライブ名:           マウント解除\n"
         "  tools [0|1]                  ツールドライブの表示・有効無効設定\n"
         "  erase                        保存済み設定を全消去(確認あり)\n"
         "接続設定・時刻設定・マウント変更は保存して即時反映します。\n"
         "-p省略時はパスワードを入力します。空の場合は-p \"\"を指定します。\n"
         "マウント変更では現在のドライブ数を維持します。\n"
         "リモートイメージ、bootmode、mount -mは未対応です。\n");
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int main(int argc, char **argv)
{
  struct devheader *dh;
  int result = 1;

  _iocs_b_super(0);
  if (argc == 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
    usage();
    return 0;
  }
  dh = find_device(CONFIG_DEVNAME);
  if (!dh || !(g_service = vd_service_get(dh->interrupt))) {
    if (zusbcomm_connect() < 0) {
      printf("ZREMOTEドライバもめもりんく君ZのZUSBデバイスも見つかりません\n");
      return 1;
    }
    g_service = zusbcomm_service;
    atexit(zusbcomm_disconnect);
  }
  struct cmd_getinfo info_cmd = {CMD_GETINFO};
  struct res_getinfo info;
  if (g_service(VD_SERVICE_SYSTEM, &info_cmd, sizeof(info_cmd), &info, sizeof(info)) < 0 ||
      info.version != PROTO_VERSION || !(info.services & (1 << VD_SERVICE_SYSTEM))) {
    printf("ファームウェアのバージョンが一致しないか、通信に失敗しました\n");
    return 1;
  }
  const char *command = argc > 1 ? argv[1] : "stat";
  int n = argc > 1 ? argc - 2 : 0;
  char **a = argc > 1 ? argv + 2 : argv + 1;

  if (!strcmp(command, "stat") && !n) {
    return cmd_stat();
  } else if (!strcmp(command, "wifi")) {
    result = cmd_wifi(n, a);
  } else if (!strcmp(command, "server")) {
    result = cmd_server(n, a);
  } else if (!strcmp(command, "tools")) {
    result = cmd_tools(n, a);
  } else if (!strcmp(command, "mount")) {
    result = cmd_mount(n, a, false);
  } else if (!strcmp(command, "umount")) {
    result = cmd_mount(n, a, true);
  } else if (!strcmp(command, "erase") && !n) {
    printf("保存済みの設定をすべて消去します。よろしいですか? (y/n): ");
    fflush(stdout);
    if ((_iocs_b_keyinp() & 255) != 'y') {
      printf("\n中止しました\n");
      return 1;
    }
    printf("\n");
    return cmd_simple(CMD_FLASHCLEAR, "設定を全消去しました。デフォルト値への切り替えにはX68000ZとPicoの電源を入れ直してください");
  }
  if (result) {
    usage();
  }
  return result;
}
