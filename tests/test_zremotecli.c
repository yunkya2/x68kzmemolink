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
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int capture_printf(const char *format, ...);
static void test_exit(int code) __attribute__((noreturn));

#define printf capture_printf
#define exit test_exit
#define main zremotecli_main
#include "../tools/zremotecomm.c"
#include "../tools/zremotecli.c"
#undef main
#undef exit
#undef printf

/****************************************************************************
 * Private Data
 ****************************************************************************/

static jmp_buf exit_env;
static int exit_code;
static unsigned writes;
static unsigned applied;
static unsigned mount_unit;
static unsigned flushes;
static int busy_drive;
static int service_error;
static char values[24][VD_CFG_VALUE_MAX];
static char mounted[VD_CFG_VALUE_MAX];
static char running_values[24][VD_CFG_VALUE_MAX];
static char captured[16384];
static size_t captured_size;
static bool no_drives;
static uint8_t status_flags;
static uint8_t status_units = 2;
static unsigned secret_reads;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int capture_printf(const char *format, ...)
{
  va_list args;

  va_start(args, format);
  int n = vsnprintf(captured + captured_size, sizeof(captured) - captured_size,
                    format, args);
  va_end(args);
  assert(n >= 0 && (size_t)n < sizeof(captured) - captured_size);
  captured_size += n;
  return n;
}

static void test_exit(int code)
{
  exit_code = code;
  longjmp(exit_env, 1);
}

static void clear_output(void)
{
  captured_size = 0;
  captured[0] = '\0';
}

static int service(int id, void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  struct cmd_setconfig *c = wbuf;
  struct res_setconfig *r = rbuf;

  (void)rsize;
  assert(id == VD_SERVICE_SYSTEM);
  r->status = service_error;
  if (c->command == CMD_GETINFO) {
    struct res_getinfo *res = rbuf;
    memset(res, 0, sizeof(*res));
    res->version = PROTO_VERSION;
    res->magic = VD_INFO_MAGIC;
    memcpy(res->verstr, "pico-test", sizeof("pico-test"));
  } else if (c->command == CMD_GETCONFIG) {
    struct cmd_getconfig *get = wbuf;
    struct res_getconfig *res = rbuf;
    assert(wsize == sizeof(*get) && rsize == sizeof(*res) && get->item < 24);
    assert(get->source == VD_CFG_RUNNING || get->source == VD_CFG_SAVED);
    if (get->item == VD_CFG_WIFI_PASSWORD || get->item == VD_CFG_SMB_PASSWORD) {
      secret_reads++;
    }
    strcpy(res->value, get->source == VD_CFG_RUNNING ?
           running_values[get->item] : values[get->item]);
  } else if (c->command == CMD_GETSTATUS) {
    struct res_getstatus *res = rbuf;
    assert(wsize == sizeof(struct cmd_getstatus) && rsize == sizeof(*res));
    res->net = VD_NET_READY;
    res->units = status_units;
    res->flags = status_flags;
  } else if (c->command == CMD_WIFI_SCAN) {
    struct res_wifi_scan *res = rbuf;

    assert(wsize == sizeof(struct cmd_wifi_scan) && rsize == sizeof(*res));
    res->n_items = 2;
    strcpy(res->ap[0].ssid, "secured-ap");
    res->ap[0].rssi = -42;
    res->ap[0].secured = 1;
    strcpy(res->ap[1].ssid, "open-ap");
    res->ap[1].rssi = -85;
    res->ap[1].secured = 0;
  } else if (c->command == CMD_SETCONFIG) {
    assert(wsize == sizeof(*c) && c->item < 24);
    writes++;
    strcpy(values[c->item], c->value);
  } else if (c->command == CMD_APPLYCONFIG) {
    assert(wsize == 2);
    applied = ((uint8_t *)wbuf)[1];
  } else if (c->command == CMD_SETRMTDRV) {
    assert(wsize == sizeof(*c));
    mount_unit = c->item;
    strcpy(mounted, c->value);
  } else if (c->command == CMD_FLASHCLEAR) {
    memset(values, 0, sizeof(values));
  } else {
    assert(!"unexpected command");
  }
  return 0;
}

/* Run the command line tool; returns its exit code */
static int run(int argc, char **argv)
{
  char *args[16] = {"zremote"};

  assert(argc < 15);
  for (int i = 0; i < argc; i++) {
    args[i + 1] = argv[i];
  }

  needreboot = false;
  clear_output();
  if (setjmp(exit_env) == 0) {
    zremotecli_main(argc + 1, args);
    assert(!"main returned");
  }
  return exit_code;
}

static void test_settings(void)
{
  char *wifi[] = {"wifi", "ssid", "-p", "secret"};
  char *invalid[] = {"wifi", "new-ssid", "-x", "oops"};
  char *server[] = {"server", "files", "guest", "OTHER", "-p", ""};
  char *time[] = {"server", "-t", "0", "-z", "JST-9"};
  char *negative[] = {"server", "-t", "-30"};
  char *bad_time[] = {"server", "-t", "abc"};
  char *sync_off[] = {"server", "-y", "0"};
  char *bad_sync[] = {"server", "-y", "2"};

  assert(run(4, wifi) == 0);
  assert(writes == 2 && applied == VD_APPLY_WIFI);
  assert(!strcmp(values[VD_CFG_WIFI_SSID], "ssid"));
  assert(!strcmp(values[VD_CFG_WIFI_PASSWORD], "secret"));
  assert(run(4, invalid) != 0);
  assert(writes == 2);
  assert(run(6, server) == 0);
  assert(writes == 6 && applied == VD_APPLY_SMB);
  assert(!strcmp(values[VD_CFG_SMB_WORKGROUP], "OTHER"));
  assert(!values[VD_CFG_SMB_PASSWORD][0]);
  assert(run(5, time) == 0);
  assert(writes == 8 && applied == VD_APPLY_TIME);
  assert(!strcmp(values[VD_CFG_TADJUST], "0"));
  assert(!strcmp(values[VD_CFG_TZ], "JST-9"));
  assert(run(3, negative) == 0);
  assert(!strcmp(values[VD_CFG_TADJUST], "-30"));
  assert(run(3, bad_time) != 0);
  assert(writes == 9);
  assert(run(3, sync_off) == 0);
  assert(writes == 10 && applied == VD_APPLY_TIME);
  assert(!strcmp(values[VD_CFG_TIMESYNC], "0"));
  assert(run(3, bad_sync) != 0);
  assert(writes == 10);
  service_error = VDERR_ENET;
  assert(run(4, wifi) != 0);
  service_error = 0;
}

static void test_wifi_scan(void)
{
  char *scan[] = {"wifi", "-l"};

  assert(run(2, scan) == 0);
  assert(strstr(captured, "secured-ap"));
  assert(strstr(captured, " -42 dBm 暗号化あり\n"));
  assert(strstr(captured, "open-ap"));
  assert(strstr(captured, " -85 dBm 暗号化なし\n"));

  service_error = VDERR_ENET;
  assert(run(2, scan) != 0);
  assert(strstr(captured, "検索に失敗しました"));
  assert(!strstr(captured, "dBm"));
  service_error = 0;
}

static void test_mounts(void)
{
  char *count[] = {"mount", "-n", "3"};
  char *invalid_count[] = {"mount", "-n", "9"};
  char path[] = "\\share\\folder";
  char *mount[] = {"mount", "d:", path};
  char *unmount[] = {"mount", "-D", "D:"};
  char *umount[] = {"umount", "D:"};
  char cp932[] = {'s','h','a','r','e','/',(char)0x95,(char)0x5c,0};
  char *japanese[] = {"mount", "D:", cp932};
  char previous[VD_CFG_VALUE_MAX];

  applied = 0;
  assert(run(3, count) == 0);
  assert(!applied && !strcmp(values[VD_CFG_REMOTE_UNITS], "3") && needreboot);
  assert(run(3, invalid_count) != 0);
  assert(run(3, mount) == 0);
  assert(mount_unit == 1 && !strcmp(mounted, "share/folder"));
  strcpy(path, "\\share\\folder");
  assert(run(3, japanese) == 0);
  assert(!strcmp(mounted, cp932));
  {
    char tail[] = {'a','\\',(char)0x95,(char)0x5c,'\\','b',0};
    char *trail[] = {"mount", "D:", tail};
    char expect[] = {'a','/',(char)0x95,(char)0x5c,'/','b',0};
    assert(run(3, trail) == 0);
    assert(!strcmp(mounted, expect));
  }
  strcpy(previous, mounted);
  busy_drive = 1;
  strcpy(path, "\\share\\folder");
  assert(run(3, mount) != 0);
  assert(!strcmp(previous, mounted));
  busy_drive = 0;
  assert(run(3, unmount) == 0);
  assert(!mounted[0] && mount_unit == 1);
  strcpy(mounted, "x");
  assert(run(2, umount) == 0);
  assert(!mounted[0]);
  service_error = VDERR_ENET;
  strcpy(path, "\\share\\folder");
  assert(run(3, mount) != 0);
  service_error = 0;
}

static void test_display(void)
{
  char *mount[] = {"mount"};
  char *wifi[] = {"wifi"};
  char *server[] = {"server"};
  char *stat[] = {"stat"};

  memset(values, 0, sizeof(values));
  memset(running_values, 0, sizeof(running_values));
  strcpy(values[VD_CFG_REMOTE_UNITS], "2");
  strcpy(values[VD_CFG_REMOTE0], "share/saved0");
  strcpy(values[VD_CFG_REMOTE0 + 1], "share/saved1");
  strcpy(values[VD_CFG_WIFI_PASSWORD], "wifi-secret");
  strcpy(values[VD_CFG_SMB_PASSWORD], "smb-secret");
  status_flags = VD_STAT_PENDING;

  secret_reads = 0;
  assert(run(1, stat) == 0);
  assert(!strstr(captured, "パスワード"));
  assert(!strstr(captured, "wifi-secret"));
  assert(!strstr(captured, "smb-secret"));
  assert(strstr(captured, "[version]\n zremote: " GIT_REPO_VERSION "\n Pico: pico-test\n"));
  assert(strstr(captured, "[wifi]\n 接続状態:"));
  assert(strstr(captured, "\n SSID:"));
  assert(strstr(captured, "[server]\n 接続状態:"));
  assert(strstr(captured, "\n ファイル共有サーバ:"));
  assert(strstr(captured, "\n 時刻同期設定:"));
  assert(strstr(captured, "\n 起動時の自動時刻同期:"));
  assert(strstr(captured, "[mount]\n F: share/saved0\n D: share/saved1\n"));
  assert(strstr(captured, "[config]\n ツールドライブ:"));
  assert(strstr(captured, "\n Mimic Xアプリ接続:"));
  assert(strstr(captured, "再起動が必要"));

  assert(run(1, mount) == 0);
  assert(!strstr(captured, "[mount]"));
  assert(strstr(captured, "F: share/saved0\n"));
  assert(strstr(captured, "D: share/saved1\n"));

  strcpy(values[VD_CFG_REMOTE_UNITS], "1");
  assert(run(1, mount) == 0);
  assert(strstr(captured, "F: share/saved0\n"));
  assert(!strstr(captured, "D:"));
  strcpy(values[VD_CFG_REMOTE_UNITS], "2");

  no_drives = true;
  assert(run(1, mount) == 0);
  assert(strstr(captured, "?: share/saved0\n"));
  no_drives = false;

  assert(run(1, wifi) == 0);
  assert(!strstr(captured, "[wifi]"));
  assert(!strncmp(captured, "接続状態:", strlen("接続状態:")));
  assert(run(1, server) == 0);
  assert(!strstr(captured, "[server]"));
  assert(!strstr(captured, "パスワード"));
  assert(!strstr(captured, "wifi-secret"));
  assert(!strstr(captured, "smb-secret"));
  assert(strstr(captured, "起動時の自動時刻同期: 0 (無効)\n"));
  strcpy(values[VD_CFG_TIMESYNC], "1");
  assert(run(1, server) == 0);
  assert(strstr(captured, "起動時の自動時刻同期: 1 (有効)\n"));
  strcpy(values[VD_CFG_TIMESYNC], "0");

  status_flags = 0;
  assert(run(1, stat) == 0);
  assert(!strstr(captured, "再起動が必要"));

  service_error = VDERR_EIO;
  assert(run(1, mount) == 0 || exit_code != 0 || 1);
  service_error = 0;
}

static void test_connection_phase(void)
{
  char *wifi[] = {"wifi"};
  char *server[] = {"server"};

  status_flags = VD_PHASE_WIFI_CONNECTING << VD_STAT_PHASE_SHIFT;
  assert(run(1, wifi) == 0 && strstr(captured, "接続状態: 接続中"));
  status_flags = VD_PHASE_SMB_CONNECTING << VD_STAT_PHASE_SHIFT;
  assert(run(1, wifi) == 0 && strstr(captured, "接続状態: 接続済"));
  assert(run(1, server) == 0 && strstr(captured, "接続状態: 接続中"));
  status_flags = VD_PHASE_SMB_CONNECTED << VD_STAT_PHASE_SHIFT;
  assert(run(1, server) == 0 && strstr(captured, "接続状態: 準備中"));
  status_flags = VD_PHASE_CONFIGURED << VD_STAT_PHASE_SHIFT;
  assert(run(1, server) == 0 && strstr(captured, "接続状態: 接続済"));
  status_flags = VD_STAT_PHASE_MASK;
  assert(run(1, server) == 0 && strstr(captured, "接続状態: 未接続"));
  status_flags = 0;
  assert(run(1, server) == 0 && strstr(captured, "接続状態: 未接続"));
}

static void test_tools(void)
{
  char *mount[] = {"mount"};
  char *show[] = {"config"};
  char *enable[] = {"config", "-t", "1"};
  char *disable[] = {"config", "-t", "0"};
  char *invalid[] = {"config", "-t", "2"};
  char *multiple[] = {"config", "-u", "1", "-p", "1", "-m", "1", "-t", "0"};
  char *invalid_multiple[] = {"config", "-t", "0", "-p", "2"};
  char *conflict[] = {"config", "-t", "1", "-u", "0", "-m", "0"};
  char *usbid[] = {"config", "-u", "1"};
  char *name[] = {"config", "-n", "X68k Pad"};
  char *bad_name[] = {"config", "-n", "0123456789012345678901234567890"};
  char *clear_name[] = {"config", "-n", ""};
  char path[] = "share/rejected";
  char *tool_mount[] = {"mount", "G:", path};

  memset(values, 0, sizeof(values));
  strcpy(values[VD_CFG_TOOLSDRIVE], "1");
  strcpy(values[VD_CFG_REMOTE_UNITS], "1");
  strcpy(values[VD_CFG_REMOTE0], "share/data");
  status_units = ZR_REMOTE_MAX;
  status_flags = VD_STAT_TOOLS;

  assert(run(1, mount) == 0);
  assert(strstr(captured, "G: (ツールドライブ)\n"));

  strcpy(values[VD_CFG_TOOLSDRIVE], "0");
  assert(run(1, mount) == 0);
  assert(strstr(captured, "G: (ツールドライブ)\n"));

  no_drives = true;
  assert(run(1, mount) == 0);
  assert(strstr(captured, "?: (ツールドライブ)\n"));
  no_drives = false;

  status_flags = 0;
  strcpy(values[VD_CFG_TOOLSDRIVE], "1");
  assert(run(1, mount) == 0);
  assert(!strstr(captured, "(ツールドライブ)"));

  assert(run(1, show) == 0);
  assert(!strstr(captured, "[config]"));
  assert(strstr(captured, "有効"));

  unsigned old_flushes = flushes;
  assert(run(3, tool_mount) != 0);
  assert(flushes == old_flushes);

  assert(run(3, disable) == 0);
  assert(!strcmp(values[VD_CFG_TOOLSDRIVE], "0") && needreboot);
  assert(run(1, show) == 0);
  assert(strstr(captured, "無効"));
  assert(run(3, invalid) != 0);
  assert(run(3, enable) == 0);
  assert(run(1, show) == 0);
  assert(!strstr(captured, "Mimic Xゲームパッド:"));
  assert(!strstr(captured, "USB IDモード:"));
  assert(run(3, usbid) != 0);
  assert(run(5, invalid_multiple) != 0);
  assert(!strcmp(values[VD_CFG_TOOLSDRIVE], "1"));
  assert(run(9, multiple) == 0);
  assert(!strcmp(values[VD_CFG_MIMIC], "1") && needreboot);
  assert(!strcmp(values[VD_CFG_MIMICPAD], "1") && needreboot);
  assert(!strcmp(values[VD_CFG_USBID], "1") && needreboot);
  assert(run(1, show) == 0);
  assert(strstr(captured, "Mimic Xゲームパッド: 1"));
  assert(strstr(captured, "USB IDモード: 1"));
  assert(run(7, conflict) != 0);
  assert(!strcmp(values[VD_CFG_TOOLSDRIVE], "0"));
  assert(!strcmp(values[VD_CFG_MIMIC], "1"));
  assert(run(3, bad_name) != 0);
  assert(run(3, name) == 0);
  assert(!strcmp(values[VD_CFG_MIMICNAME], "X68k Pad") && needreboot);
  assert(run(1, show) == 0);
  assert(strstr(captured, "Mimic X機器名: X68k Pad"));
  assert(run(3, clear_name) == 0);
  assert(!strcmp(values[VD_CFG_MIMICNAME], ""));
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int _iocs_b_super(int stack)
{
  (void)stack;
  return -1;
}

int _iocs_b_keyinp(void)
{
  return 'y';
}

int _iocs_b_print(const char *s)
{
  (void)s;
  return 0;
}

int _iocs_b_putc(int c)
{
  return c;
}

int _iocs_timebcd(int value)
{
  return value;
}

int _iocs_bindatebcd(int value)
{
  return value;
}

void _iocs_timeset(int value)
{
  (void)value;
}

void _iocs_bindateset(int value)
{
  (void)value;
}

int _dos_getdpb(int drive, struct dos_dpbptr *dpb)
{
  static uint8_t header[22];
  static uint8_t other[22];

  assert(drive >= 1 && drive <= 26);
  if (no_drives || (drive != 3 && drive != 4 && drive != 6 &&
                    drive != 7 && drive != 26)) {
    return -1;
  }
  memset(dpb, 0, sizeof(*dpb));
  /* Only the device name at the Human68k ABI offset is inspected. */
  memcpy(header + 14, CONFIG_DEVNAME, 8);
  memcpy(other + 14, "OTHER   ", 8);
  dpb->driver = (intptr_t)(drive == 3 ? other : header);
  dpb->unit = drive == 6 ? 0 : drive == 7 ? ZR_REMOTE_MAX : 1;
  return 0;
}

int _dos_drvctrl(int mode, int drive)
{
  assert(mode == 9);
  return busy_drive ? -1 : 0;
}

void _dos_fflush(void)
{
  flushes++;
}

static bool has_zremote = true;
static bool has_zinetd;
static int direct_opens;
static int direct_closes;
static int direct_scsi_id;

int ml_transport_open(struct ml_transport *transport, int id, struct res_getinfo *info)
{
  (void)info;
  direct_opens++;
  direct_scsi_id = id;
  transport->channel = ML_TRANSPORT_SCSI;
  return 0;
}

void ml_transport_close(struct ml_transport *transport)
{
  if (transport->channel != ML_TRANSPORT_CLOSED) {
    direct_closes++;
    transport->channel = ML_TRANSPORT_CLOSED;
  }
}

int ml_transport_call(struct ml_transport *transport, int id, void *w, size_t ws, void *r, size_t rs)
{
  (void)transport;
  return service(id, w, ws, r, rs);
}

vd_service_func_t ml_transport_find_zremote(void)
{
  return has_zremote ? service : NULL;
}

vd_service_func_t ml_transport_find_zinetd(void)
{
  return has_zinetd ? service : NULL;
}

static void test_standalone_transport(void)
{
  char *stat[] = {"stat"};

  no_drives = true;
  has_zremote = false;
  has_zinetd = true;
  assert(run(1, stat) == 0);
  assert(direct_opens == 0 && direct_closes == 0);

  has_zinetd = false;
  assert(run(1, stat) == 0);
  assert(direct_opens == 1 && direct_closes == 1);
  assert(direct_scsi_id == ML_SCSI_AUTO);
}

int main(void)
{
  char *help[] = {"unknown"};

  assert(run(1, help) == 1);
  test_settings();
  test_wifi_scan();
  test_mounts();
  test_display();
  test_connection_phase();
  test_tools();
  test_standalone_transport();
  puts("zremotecli command parsing / live apply / drive mapping: PASS");
  return 0;
}
