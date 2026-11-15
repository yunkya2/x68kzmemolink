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
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int capture_printf(const char *format, ...);

#define printf capture_printf
#define main zremotecli_main
#include "../tools/zremotecli.c"
#undef main
#undef printf

/****************************************************************************
 * Private Data
 ****************************************************************************/

static unsigned writes;
static unsigned applied;
static unsigned mount_unit;
static unsigned flushes;
static unsigned supervisor_calls;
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
  if (c->command == CMD_GETCONFIG) {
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
  } else {
    assert(!"unexpected command");
  }
  return 0;
}

static void test_settings(void)
{
  char *wifi[] = {"ssid", "-p", "secret"};
  char *invalid[] = {"new-ssid", "-x", "oops"};
  char *server[] = {"files", "guest", "OTHER", "-p", ""};
  char *time[] = {"-t", "0", "-z", "JST-9"};
  char *negative[] = {"-t", "-30"};
  char *bad_time[] = {"-t", "abc"};

  assert(!cmd_wifi(3, wifi));
  assert(writes == 2 && applied == VD_APPLY_WIFI);
  assert(!strcmp(values[VD_CFG_WIFI_SSID], "ssid"));
  assert(!strcmp(values[VD_CFG_WIFI_PASSWORD], "secret"));
  assert(cmd_wifi(3, invalid));
  assert(writes == 2);
  assert(!cmd_server(5, server));
  assert(writes == 6 && applied == VD_APPLY_SMB);
  assert(!strcmp(values[VD_CFG_SMB_WORKGROUP], "OTHER"));
  assert(!values[VD_CFG_SMB_PASSWORD][0]);
  assert(!cmd_server(4, time));
  assert(writes == 8 && applied == VD_APPLY_TIME);
  assert(!strcmp(values[VD_CFG_TADJUST], "0"));
  assert(!strcmp(values[VD_CFG_TZ], "JST-9"));
  assert(!cmd_server(2, negative));
  assert(!strcmp(values[VD_CFG_TADJUST], "-30"));
  assert(cmd_server(2, bad_time));
  assert(writes == 9);
  service_error = VDERR_ENET;
  assert(cmd_wifi(3, wifi));
  service_error = 0;
}

static void test_mounts(void)
{
  char *count[] = {"-n", "3"};
  char *invalid_count[] = {"-n", "9"};
  char *mount[] = {"d:", "\\share\\folder"};
  char *unmount[] = {"-D", "D:"};
  char cp932[] = {'s','h','a','r','e','/',(char)0x95,(char)0x5c,0};
  char *japanese[] = {"D:", cp932};
  char previous[VD_CFG_VALUE_MAX];

  applied = 0;
  assert(!cmd_mount(2, count, false));
  assert(!applied && !strcmp(values[VD_CFG_REMOTE_UNITS], "3"));
  assert(cmd_mount(2, invalid_count, false));
  assert(!cmd_mount(2, mount, false));
  assert(mount_unit == 1 && !strcmp(mounted, "share/folder"));
  assert(!cmd_mount(2, japanese, false));
  assert(!strcmp(mounted, cp932));
  strcpy(previous, mounted);
  busy_drive = 1;
  assert(cmd_mount(2, mount, false));
  assert(!strcmp(previous, mounted));
  busy_drive = 0;
  assert(!cmd_mount(2, unmount, false));
  assert(!mounted[0] && mount_unit == 1);
  service_error = VDERR_ENET;
  assert(cmd_mount(2, mount, false));
  service_error = 0;
}

static void test_drive_display(void)
{
  memset(values, 0, sizeof(values));
  memset(running_values, 0, sizeof(running_values));
  strcpy(values[VD_CFG_REMOTE_UNITS], "4");
  strcpy(values[VD_CFG_REMOTE0], "share/saved0");
  strcpy(values[VD_CFG_REMOTE0 + 1], "share/saved1");
  strcpy(values[VD_CFG_REMOTE0 + 3], "share/nextboot");
  strcpy(running_values[VD_CFG_REMOTE0], "share/running0");
  strcpy(running_values[VD_CFG_REMOTE0 + 1], "share/running1");
  strcpy(running_values[VD_CFG_REMOTE0 + 3], "share/inactive");
  strcpy(values[VD_CFG_WIFI_PASSWORD], "*");
  strcpy(values[VD_CFG_SMB_PASSWORD], "*");
  strcpy(running_values[VD_CFG_WIFI_PASSWORD], "*");
  strcpy(running_values[VD_CFG_SMB_PASSWORD], "*");
  status_flags = VD_STAT_PENDING;

  clear_output();
  secret_reads = 0;
  assert(!cmd_stat());
  assert(!secret_reads);
  assert(!strstr(captured, "パスワード"));
  assert(!strstr(captured, "share/inactive"));
  assert(strstr(captured, "  F: share/running0\n"));
  assert(strstr(captured, "  D: share/running1\n"));
  assert(strstr(captured, "  F: share/saved0\n"));
  assert(strstr(captured, "  D: share/saved1\n"));
  assert(strstr(captured, "未割当(ユニット3): share/nextboot\n"));
  assert(!strstr(captured, "ユニット0:"));
  assert(!strstr(captured, "C:") && !strstr(captured, "G:") && !strstr(captured, "Z:"));

  clear_output();
  assert(!cmd_mount(0, NULL, false));
  assert(strstr(captured, "F: share/saved0\n"));
  assert(strstr(captured, "D: share/saved1\n"));
  assert(!strstr(captured, "running"));

  strcpy(values[VD_CFG_REMOTE_UNITS], "1");
  clear_output();
  assert(!cmd_mount(0, NULL, false));
  assert(strstr(captured, "F: share/saved0\n"));
  assert(!strstr(captured, "D:") && !strstr(captured, "nextboot"));
  strcpy(values[VD_CFG_REMOTE_UNITS], "2");

  values[VD_CFG_REMOTE0 + 1][0] = '\0';
  clear_output();
  assert(!cmd_mount(0, NULL, false));
  assert(strstr(captured, "D: 未設定\n"));
  assert(!strstr(captured, "ユニット2"));

  /* Automatic sizing stops at the first empty path, even with stale data. */
  values[VD_CFG_REMOTE_UNITS][0] = '\0';
  clear_output();
  assert(!cmd_mount(0, NULL, false));
  assert(strstr(captured, "F: share/saved0\n"));
  assert(!strstr(captured, "D:") && !strstr(captured, "nextboot"));
  strcpy(values[VD_CFG_REMOTE_UNITS], "0");
  clear_output();
  assert(!cmd_mount(0, NULL, false) && !captured[0]);
  status_units = 0;
  status_flags = 0;
  clear_output();
  assert(!cmd_stat());
  assert(!strstr(captured, "share/running") && !strstr(captured, "share/inactive"));
  status_units = 2;
  strcpy(values[VD_CFG_REMOTE_UNITS], "2");

  no_drives = true;
  clear_output();
  assert(!cmd_mount(0, NULL, false));
  assert(strstr(captured, "未割当(ユニット0): share/saved0\n"));
  assert(!strstr(captured, "F:") && !strstr(captured, "D:"));
  no_drives = false;

  service_error = VDERR_EIO;
  clear_output();
  assert(cmd_mount(0, NULL, false));
  service_error = 0;
}

static void test_password_display(void)
{
  secret_reads = 0;
  clear_output();
  assert(!cmd_wifi(0, NULL));
  assert(strstr(captured, "WiFi SSID:"));
  assert(!strstr(captured, "パスワード"));
  clear_output();
  assert(!cmd_server(0, NULL));
  assert(strstr(captured, "時刻補正(秒):"));
  assert(strstr(captured, "タイムゾーン:"));
  assert(!strstr(captured, "TADJUST:"));
  assert(!strstr(captured, "TZ:"));
  assert(!strstr(captured, "パスワード"));
  clear_output();
  assert(!cmd_stat());
  assert(strstr(captured, "WiFi SSID"));
  assert(strstr(captured, "時刻補正(秒)"));
  assert(strstr(captured, "タイムゾーン"));
  assert(!secret_reads);
}

static void test_shared_status_display(void)
{
  char stat_output[sizeof(captured)];

  strcpy(values[VD_CFG_REMOTE_UNITS], "2");
  strcpy(values[VD_CFG_REMOTE0], "share/first");
  strcpy(values[VD_CFG_REMOTE0 + 1], "share/second");
  memcpy(running_values, values, sizeof(values));
  status_units = 2;
  status_flags = 0;
  clear_output();
  assert(!cmd_stat());
  strcpy(stat_output, captured);

  for (unsigned command = 0; command < 3; command++) {
    clear_output();
    if (command == 0) {
      assert(!cmd_wifi(0, NULL));
    } else if (command == 1) {
      assert(!cmd_server(0, NULL));
    } else {
      assert(!cmd_mount(0, NULL, false));
    }
    assert(captured[0]);
    for (char *line = strtok(captured, "\n"); line; line = strtok(NULL, "\n")) {
      char expected[VD_CFG_VALUE_MAX + 128];

      snprintf(expected, sizeof(expected), "  %s\n", line);
      assert(strstr(stat_output, expected));
    }
  }
}

static void test_tools_display_and_mount(void)
{
  char *enable[] = {"1"};
  char *disable[] = {"0"};
  char *invalid[] = {"2"};
  char *tool_mount[] = {"D:", "share/rejected"};

  memset(values, 0, sizeof(values));
  strcpy(values[VD_CFG_TOOLSDRIVE], "1");
  strcpy(values[VD_CFG_REMOTE_UNITS], "1");
  strcpy(values[VD_CFG_REMOTE0], "share/data");
  memcpy(running_values, values, sizeof(values));
  status_flags = VD_STAT_TOOLS;
  status_units = 1;
  clear_output();
  assert(!cmd_tools(0, NULL));
  assert(strstr(captured, "D: MemoLinkZTools (読み取り専用)"));
  unsigned old_flushes = flushes;
  char old_mounted[sizeof(mounted)];

  strcpy(old_mounted, mounted);
  assert(cmd_mount(2, tool_mount, false));
  assert(cmd_mount(1, tool_mount, true));
  assert(flushes == old_flushes && !strcmp(mounted, old_mounted));
  assert(!cmd_tools(1, disable));
  assert(!strcmp(values[VD_CFG_TOOLSDRIVE], "0"));
  assert(!strcmp(running_values[VD_CFG_TOOLSDRIVE], "1"));
  assert(cmd_tools(1, invalid));
  assert(!cmd_tools(1, enable));

  strcpy(values[VD_CFG_REMOTE_UNITS], "8");
  for (unsigned i = 0; i < 8; i++) {
    snprintf(values[VD_CFG_REMOTE0 + i], VD_CFG_VALUE_MAX, "share/drive%u", i);
  }
  memcpy(running_values, values, sizeof(values));
  status_units = 7;
  clear_output();
  assert(!cmd_mount(0, NULL, false));
  assert(strstr(captured, "share/drive6") && !strstr(captured, "share/drive7"));
  clear_output();
  assert(!cmd_stat());
  assert(strstr(captured, "SMBドライブ数: 7"));
  assert(strstr(captured, "合計ドライブ数: 8"));
  assert(!strstr(captured, "share/drive7"));
  assert(!cmd_tools(1, disable));
  clear_output();
  assert(!cmd_mount(0, NULL, false));
  assert(strstr(captured, "share/drive7"));
  assert(!strcmp(values[VD_CFG_REMOTE0 + 7], "share/drive7"));
}

static void test_standalone_setup(void)
{
  char *wifi[] = {"setup-ssid", "-p", "setup-password"};
  char *server[] = {"setup-server", "setup-user", "-p", "setup-password"};
  char *count[] = {"-n", "1"};
  char *mount[] = {"F:", "setup-share/folder"};

  memset(values, 0, sizeof(values));
  memset(running_values, 0, sizeof(running_values));
  status_units = 0;
  status_flags = VD_STAT_TOOLS;
  clear_output();
  assert(!cmd_tools(0, NULL));
  assert(strstr(captured, "F: MemoLinkZTools"));
  assert(!cmd_wifi(3, wifi));
  assert(!cmd_server(4, server));
  assert(!strcmp(values[VD_CFG_WIFI_SSID], "setup-ssid"));
  assert(!strcmp(values[VD_CFG_SMB_SERVER], "setup-server"));
  assert(!cmd_mount(2, count, false));
  assert(status_units == 0 && !strcmp(values[VD_CFG_REMOTE_UNITS], "1"));
  assert(cmd_mount(2, mount, false));

  /* Simulate the next boot: F: becomes SMB, D: becomes tools. */
  memcpy(running_values, values, sizeof(values));
  status_units = 1;
  clear_output();
  assert(!cmd_tools(0, NULL));
  assert(strstr(captured, "D: MemoLinkZTools"));
  assert(!cmd_mount(2, mount, false));
  assert(!mount_unit && !strcmp(mounted, "setup-share/folder"));
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int _iocs_b_super(int stack)
{
  (void)stack;
  supervisor_calls++;
  return -1;
}

int _iocs_b_keyinp(void)
{
  return 27;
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
  dpb->unit = drive == 6 ? 0 : drive == 7 ? REMOTE_MAX : 1;
  return 0;
}

int _dos_drvctrl(int mode, int drive)
{
  assert(mode == 9 && (drive == 4 || drive == 6));
  return busy_drive ? -1 : 0;
}

void _dos_fflush(void)
{
  flushes++;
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

int zusbcomm_connect(void)
{
  return -1;
}

void zusbcomm_disconnect(void)
{
}
int zusbcomm_service(int id, void *w, size_t ws, void *r, size_t rs)
{
  return service(id, w, ws, r, rs);
}

int main(void)
{
  char *help[] = {"zremotecli", "--help"};

  assert(!zremotecli_main(2, help));
  assert(supervisor_calls == 1);
  assert(!strstr(captured, "reboot"));
  g_service = service;
  test_settings();
  test_mounts();
  test_drive_display();
  test_password_display();
  test_shared_status_display();
  test_tools_display_and_mount();
  test_standalone_setup();
  assert(flushes >= 3);
  puts("zremotecli command parsing / live apply / drive mapping: PASS");
  return 0;
}
