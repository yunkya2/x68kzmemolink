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
#include <fcntl.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "lwip/sockets.h"
#include "main.h"
#include "libsmb2-raw.h"
#include "libsmb2-dcerpc.h"
#include "libsmb2-dcerpc-srvsvc.h"
#include "config_file.h"
#include "remote_disk.h"
#include "net_service.h"
#include "config.h"
#include "vd_command.h"
#include "vd_scsi.h"
#include "x68kremote.h"
#include "remoteserv.h"
#include "fileop.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define KEEPALIVE_INTERVAL_MS (5 * 60 * 1000)
#define KEEPALIVE_WAIT_MS     15000
#define LINK_CHECK_MS         5000
#define WIFI_SCAN_TIMEOUT_MS  15000
#define SMB_ENUM_TIMEOUT_MS   15000

/****************************************************************************
 * Public Data
 ****************************************************************************/

const char *rootpath[8];
SemaphoreHandle_t remote_sem;

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* Normalizing only shortens a path, so the configured length is enough */
static char normalized_roots[ML_SMB_MAX][ML_CONFIG_REMOTE_MAX + 2];
static unsigned runtime_units;
static atomic_uint pending_unmounts;
static bool units_initialized;
static volatile bool ready;
static volatile bool connecting;
static atomic_uint connection_phase = VD_PHASE_WIFI_DISCONNECTED;
static volatile bool wifi_ready;
static int64_t time_offset_us;
static volatile bool time_valid;

/* HUMAN.SYS handle used while booting from ID6; guarded by remote_sem. */
static struct smb2_context *mounted_smb2[ML_SMB_MAX];
static struct smb2_context *human_smb2;
static struct smb2fh *human_fh;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static bool normalize_root(const char *source, char *path)
{
  if (strlen(source) > ML_CONFIG_REMOTE_MAX) {
    return false;
  }
  strcpy(path, source);
  for (char *p = path; *p; p++) {
    /* Do not treat a CP932 trail byte as a path separator. */
    unsigned char c = *p;
    if ((c >= 0x81 && c <= 0x9f) || (c >= 0xe0 && c <= 0xfc)) {
      if (!p[1]) {
        return false;
      }
      p++;
    } else if (*p == '\\') {
      *p = '/';
    }
  }
  if (path[0] == '/' && path[1] == '/') {
    char *share = strchr(path + 2, '/');
    if (!share) {
      return false;
    }
    *share = 0;
    if (strcasecmp(path + 2, config.smb2_server)) {
      return false;
    }
    memmove(path, share + 1, strlen(share + 1) + 1);
  } else {
    while (path[0] == '/') {
      memmove(path, path + 1, strlen(path));
    }
  }
  if (!path[0] || strchr(path, ':')) {
    return false;
  }
  if (!strchr(path, '/')) {
    strcat(path, "/");
  }
  return true;
}

static void human_close(void)
{
  if (human_fh) {
    smb2_close(human_smb2, human_fh);
    human_fh = NULL;
  }
}

/* Setup jobs (Wi-Fi scan, SMB share enumeration) are run by the network task
 * on request of the service handlers, which wait for the result. The task
 * checks for a job whenever it would sleep.
 */
enum { JOB_WIFI_SCAN = 1, JOB_SMB_ENUM, JOB_MOUNT, JOB_APPLY, JOB_SMB_LIST };

static struct {
  int kind;
  void *res;
  int ret;
} g_job;
static SemaphoreHandle_t job_done;
static TaskHandle_t net_task;
static atomic_bool wifi_inited;
static struct res_wifi_scan *scan_res;

static int wifi_ensure_init(void)
{
  if (!wifi_inited) {
    if (cyw43_arch_init()) {
      puts("WiFi initialization failed");
      return VDERR_ENET;
    }
    cyw43_arch_enable_sta_mode();
    wifi_inited = true;
  }

  return VDERR_OK;
}

static int scan_result(void *env, const cyw43_ev_scan_result_t *r)
{
  struct res_wifi_scan *res = scan_res;
  struct wifi_ap *ap = NULL;

  (void)env;
  if (!r || !res || r->ssid_len == 0 || r->ssid[0] == '\0') {
    return 0;
  }

  for (unsigned i = 0; i < res->n_items; i++) {
    if (!strncmp(res->ap[i].ssid, (const char *)r->ssid, r->ssid_len) &&
        res->ap[i].ssid[r->ssid_len] == '\0') {
      /* Keep the strongest signal of the same SSID */
      if (r->rssi > res->ap[i].rssi) {
        res->ap[i].rssi = r->rssi;
      }
      return 0;
    }
  }

  if (res->n_items < VD_WIFI_AP_MAX) {
    ap = &res->ap[res->n_items++];
  } else {
    /* Replace the weakest one if this is stronger */
    ap = &res->ap[0];
    for (int i = 1; i < VD_WIFI_AP_MAX; i++) {
      if (res->ap[i].rssi < ap->rssi) {
        ap = &res->ap[i];
      }
    }
    if (r->rssi <= ap->rssi) {
      return 0;
    }
  }

  memset(ap->ssid, 0, sizeof(ap->ssid));
  memcpy(ap->ssid, r->ssid, r->ssid_len);
  ap->rssi = r->rssi;
  ap->secured = r->auth_mode != 0;
  return 0;
}

static int ap_compare(const void *a, const void *b)
{
  return ((const struct wifi_ap *)b)->rssi - ((const struct wifi_ap *)a)->rssi;
}

static int job_wifi_scan(struct res_wifi_scan *res)
{
  cyw43_wifi_scan_options_t options = {0};
  int err;
  int waited = 0;

  memset(res, 0, sizeof(*res));
  if (wifi_ensure_init() != VDERR_OK) {
    return VDERR_ENET;
  }

  scan_res = res;
  cyw43_arch_lwip_begin();
  err = cyw43_wifi_scan(&cyw43_state, &options, NULL, scan_result);
  cyw43_arch_lwip_end();
  if (err) {
    printf("WiFi scan failed to start: %d\r\n", err);
    scan_res = NULL;
    return VDERR_ENET;
  }

  while (cyw43_wifi_scan_active(&cyw43_state) && waited < WIFI_SCAN_TIMEOUT_MS) {
    vTaskDelay(pdMS_TO_TICKS(100));
    waited += 100;
  }

  scan_res = NULL;
  qsort(res->ap, res->n_items, sizeof(res->ap[0]), ap_compare);
  return VDERR_OK;
}

struct enum_state {
  struct res_smb_enum *res;
  bool finished;
  int status;
};

static void share_enum_cb(struct smb2_context *smb2, int status,
                          void *command_data, void *private_data)
{
  struct enum_state *st = private_data;
  struct srvsvc_NetrShareEnum_rep *rep = command_data;

  st->finished = true;
  st->status = status;
  if (status) {
    printf("Share enumeration failed: %d NTSTATUS=0x%08lx: %s\r\n",
           status, (unsigned long)smb2_get_nterror(smb2),
           smb2_get_error(smb2));
    return;
  }

  for (uint32_t i = 0; i < rep->ses.ShareInfo.Level1.EntriesRead; i++) {
    struct srvsvc_SHARE_INFO_1 *e = &rep->ses.ShareInfo.Level1.Buffer->share_info_1[i];
    const unsigned char *n = (const unsigned char *)e->netname.utf8;
    bool ascii = n && n[0] && strlen((const char *)n) < VD_SMB_SHARE_LEN;

    for (const unsigned char *c = n; ascii && *c; c++) {
      ascii = *c >= 0x20 && *c < 0x7f;
    }
    if (ascii && (e->type & 3) == SHARE_TYPE_DISKTREE &&
        !(e->type & SHARE_TYPE_HIDDEN) &&
        st->res->n_items < VD_SMB_SHARE_MAX) {
      strcpy(st->res->share[st->res->n_items++], (const char *)n);
    }
  }

  smb2_free_data(smb2, rep);
}

static int connect_wifi(const struct ml_config *cfg)
{
  printf("WiFi connecting: SSID=%s\n", cfg->wifi_ssid);
  int ret = cyw43_arch_wifi_connect_timeout_ms(cfg->wifi_ssid, cfg->wifi_password,
                                              CYW43_AUTH_WPA2_AES_PSK, 15000);

  if (ret == 0) {
    ip4_addr_t *address = &(cyw43_state.netif[0].ip_addr);
    printf("WiFi connected to %s as %d.%d.%d.%d as host %s\n",
           cfg->wifi_ssid,
           ip4_addr1_16(address), ip4_addr2_16(address), ip4_addr3_16(address), ip4_addr4_16(address),
           cyw43_state.netif[0].hostname);
  } else {
    printf("WiFi connection failed\n");
  }
  return ret;
}

/* Reads the saved SMB settings and brings up Wi-Fi for a setup job */
static int smb_prepare(struct ml_config *cfg, struct ml_remote_config *rc)
{
  /* The setup is done on the saved settings, which may not be running yet */
  ml_config_read_saved(cfg);
  rc->smb2_user = cfg->smb_user;
  rc->smb2_passwd = cfg->smb_password;
  rc->smb2_workgroup = cfg->smb_workgroup;
  rc->smb2_server = cfg->smb_server;

  if (!cfg->smb_server[0]) {
    return VDERR_EINVAL;
  }
  if (wifi_ensure_init() != VDERR_OK) {
    return VDERR_ENET;
  }

  if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {
    if (!cfg->wifi_ssid[0]) {
      return VDERR_EINVAL;
    }
    if (connect_wifi(cfg)) {
      puts("WiFi unavailable for share enumeration");
      return VDERR_ENET;
    }
  }

  return VDERR_OK;
}

static int smb_enum_once(const struct ml_remote_config *rc, struct res_smb_enum *res,
                         uint32_t start, bool *disconnected)
{
  struct enum_state st = {.res = res};
  struct smb2_context *smb2 = connect_smb2_with(rc, "IPC$");
  int ret = VDERR_ENET;

  *disconnected = false;
  if (!smb2) {
    return ret;
  }

  if (smb2_share_enum_async(smb2, 1, share_enum_cb, &st) == 0) {
    while (!st.finished &&
           to_ms_since_boot(get_absolute_time()) - start < SMB_ENUM_TIMEOUT_MS) {
      struct pollfd pfd = {smb2_get_fd(smb2), smb2_which_events(smb2), 0};

      if (lwip_poll(&pfd, 1, 1000) < 0) {
        puts("Share enumeration poll failed");
        break;
      }
      if (pfd.revents && smb2_service(smb2, pfd.revents) < 0) {
        printf("Share enumeration service failed: %s\r\n",
               smb2_get_error(smb2));
        break;
      }
    }
    if (st.finished && st.status == 0) {
      ret = VDERR_OK;
    } else if (!st.finished) {
      puts("Share enumeration stopped before completion");
    }
  } else {
    printf("Share enumeration start failed: %s\r\n",
           smb2_get_error(smb2));
  }

  if (st.finished && st.status == -ENETRESET) {
    *disconnected = true;
    smb2_destroy_context(smb2);
  } else {
    disconnect_smb2(smb2);
  }
  return ret;
}

static int job_smb_enum(struct res_smb_enum *res)
{
  struct ml_config *cfg = malloc(sizeof(*cfg));
  struct ml_remote_config rc;

  memset(res, 0, sizeof(*res));
  if (!cfg) {
    return VDERR_EIO;
  }

  int ret = smb_prepare(cfg, &rc);
  if (ret == VDERR_OK) {
    bool disconnected;
    uint32_t start = to_ms_since_boot(get_absolute_time());

    ret = smb_enum_once(&rc, res, start, &disconnected);
    if (disconnected && to_ms_since_boot(get_absolute_time()) - start < SMB_ENUM_TIMEOUT_MS) {
      puts("Share enumeration: reconnecting after SMB reset");
      ret = smb_enum_once(&rc, res, start, &disconnected);
    }
  }
  free(cfg);
  return ret;
}

struct list_request {
  const struct cmd_smb_list *cmd;
  struct res_smb_list *res;
};

static int job_smb_list(struct list_request *req)
{
  struct ml_config *cfg = malloc(sizeof(*cfg));
  struct ml_remote_config rc;
  struct smb2_context *smb2;
  struct smb2dir *dir;
  struct smb2dirent *ent;
  char path[VD_CFG_VALUE_MAX * 2];
  char *dst = path;
  char *src = (char *)req->cmd->path;
  size_t dst_len = sizeof(path) - 1;
  size_t src_len = strlen(src);
  char *p = req->res->list;
  char *end = p + sizeof(req->res->list) - 1;
  int ret;

  memset(req->res, 0, sizeof(*req->res));
  if (!cfg) {
    return VDERR_EIO;
  }
  if (!req->cmd->share[0] || strchr(req->cmd->share, '/') ||
      strchr(req->cmd->share, '\\')) {
    free(cfg);
    return VDERR_EINVAL;
  }

  /* The path is CP932 from the host and UTF-8 in SMB */
  if (src_len && iconv_s2u(&src, &src_len, &dst, &dst_len) < 0) {
    free(cfg);
    return VDERR_EINVAL;
  }
  *dst = '\0';
  while (dst > path && dst[-1] == '/') {
    *--dst = '\0';
  }

  ret = smb_prepare(cfg, &rc);
  if (ret != VDERR_OK) {
    goto out;
  }

  smb2 = connect_smb2_with(&rc, req->cmd->share);
  if (!smb2) {
    ret = VDERR_ENET;
    goto out;
  }

  dir = smb2_opendir(smb2, path);
  if (!dir) {
    ret = VDERR_EINVAL;
  } else {
    ret = VDERR_OK;
    while ((ent = smb2_readdir(smb2, dir))) {
      char name[VD_CFG_VALUE_MAX];
      char *nd = name;
      char *ns = (char *)ent->name;
      size_t nd_len = sizeof(name) - 2;
      size_t ns_len = strlen(ent->name);

      if (ent->st.smb2_type != SMB2_TYPE_DIRECTORY ||
          !strcmp(ent->name, ".") || !strcmp(ent->name, "..") ||
          iconv_u2s(&ns, &ns_len, &nd, &nd_len) < 0) {
        continue;
      }
      *nd++ = '/';
      *nd = '\0';
      if (p + strlen(name) + 1 < end) {
        strcpy(p, name);
        p += strlen(name) + 1;
      }
    }
    smb2_closedir(smb2, dir);
  }

  disconnect_smb2(smb2);

out:
  free(cfg);
  return ret;
}

static void reset_unit(unsigned unit)
{
  struct cmd_init cmd = {0};
  struct res_init res;

  cmd.command = unit << 5;
  remote_serv((uint8_t *)&cmd, (uint8_t *)&res);
}

static void update_server_time(struct smb2_context *smb)
{
  int64_t server_us = (int64_t)(smb2_get_system_time(smb) / 10) -
                      11644473600LL * 1000000;
  time_t server_time = (time_t)(server_us / 1000000);
  struct tm tm;
  char text[32];

  time_offset_us = server_us - (int64_t)to_us_since_boot(get_absolute_time());
  time_valid = true;

  if (localtime_r(&server_time, &tm) &&
      strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm)) {
    printf("SMB2 server time: %s\n", text);
  }
}

static bool unmount_pending(unsigned unit)
{
  return (atomic_load(&pending_unmounts) & (1u << unit)) != 0;
}

/* Called with remote_sem held by the network task. */
static void finish_unmounts(void)
{
  unsigned pending = atomic_load(&pending_unmounts);
  for (unsigned i = 0; i < runtime_units; i++) {
    if (!(pending & (1u << i))) {
      continue;
    }
    reset_unit(i);
    if (i == 0) {
      human_close();
    }
    rootpath[i] = NULL;
    if (mounted_smb2[i]) {
      release_smb2(mounted_smb2[i]);
      mounted_smb2[i] = NULL;
    }
  }
  atomic_fetch_and(&pending_unmounts, ~pending);
}

/* remote_sem protects roots, imported service handles and shared SMB sessions. */
static int connect_roots(void)
{
  if (!ml_config_get()->wifi_ssid[0] ||
      wifi_ensure_init() != VDERR_OK) {
    return VDERR_ENET;
  }
  if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {
    wifi_ready = false;
    atomic_store(&connection_phase, VD_PHASE_WIFI_CONNECTING);
    if (connect_wifi(ml_config_get())) {
      return VDERR_ENET;
    }
  }
  wifi_ready = true;
  atomic_store(&connection_phase, VD_PHASE_WIFI_CONNECTED);
  if (!ml_config_get()->smb_server[0]) {
    connecting = false;
    return VDERR_OK;
  }
  atomic_store(&connection_phase, VD_PHASE_SMB_CONNECTING);
  cyw43_arch_lwip_begin();
  cyw43_wifi_pm(&cyw43_state,
                cyw43_pm_value(CYW43_NO_POWERSAVE_MODE, 20, 1, 1, 1));
  cyw43_arch_lwip_end();

  for (unsigned i = 0; i < runtime_units; i++) {
    char source[ML_CONFIG_REMOTE_MAX + 1];

    taskENTER_CRITICAL();
    strcpy(source, ml_config_get()->remote[i]);
    taskEXIT_CRITICAL();
    const char *path;
    struct smb2_stat_64 st;

    rootpath[i] = NULL;
    if (!*source || unmount_pending(i)) {
      continue;
    }
    if (!normalize_root(source, normalized_roots[i])) {
      printf("SMB2 unit %u left unmounted: invalid path\n", i);
      continue;
    }
    struct smb2_context *smb = connect_smb2_path(normalized_roots[i], &path);
    if (smb && !unmount_pending(i)) {
      atomic_store(&connection_phase, VD_PHASE_SMB_CONNECTED);
    }
    if (!smb || unmount_pending(i) || smb2_stat(smb, path, &st) < 0 ||
        st.smb2_type != SMB2_TYPE_DIRECTORY || unmount_pending(i)) {
      if (smb) {
        release_smb2(smb);
      }
      if (!unmount_pending(i)) {
        printf("SMB2 unit %u left unmounted: directory unavailable\n", i);
      }
      continue;
    }
    mounted_smb2[i] = smb;
    rootpath[i] = normalized_roots[i];
    if (!time_valid) {
      update_server_time(smb);
    }
  }
  if (!time_valid) {
    struct smb2_context *smb = connect_smb2("IPC$");
    if (!smb) {
      return VDERR_ENET;
    }
    atomic_store(&connection_phase, VD_PHASE_SMB_CONNECTED);
    update_server_time(smb);
    disconnect_smb2(smb);
  }
  ready = true;
  atomic_store(&connection_phase, VD_PHASE_CONFIGURED);
  connecting = false;
  return VDERR_OK;
}

static int job_mount(struct cmd_setconfig *cmd)
{
  char normalized[ML_CONFIG_REMOTE_MAX + 2];
  struct smb2_context *candidate = NULL;
  int ret;

  if (cmd->item >= runtime_units) {
    return VDERR_EINVAL;
  }
  TickType_t wait = pdMS_TO_TICKS(KEEPALIVE_WAIT_MS);
  if (xSemaphoreTake(remote_sem, wait) != pdTRUE) {
    return VDERR_EBUSY;
  }
  finish_unmounts();
  if (!ready) {
    ret = VDERR_ENET;
    goto out;
  }
  if (cmd->value[0]) {
    const char *path;
    struct smb2_stat_64 st;
    if (!normalize_root(cmd->value, normalized)) {
      ret = VDERR_EINVAL;
      goto out;
    }
    candidate = connect_smb2_path(normalized, &path);
    if (!candidate || smb2_stat(candidate, path, &st) < 0 || st.smb2_type != SMB2_TYPE_DIRECTORY) {
      ret = VDERR_ENET;
      goto out;
    }
  }
  ret = ml_config_set_mount(cmd->item, cmd->value, runtime_units);
  if (ret == VDERR_OK) {
    reset_unit(cmd->item);
    if (cmd->item == 0) {
      human_close();
    }
    if (mounted_smb2[cmd->item]) {
      release_smb2(mounted_smb2[cmd->item]);
    }
    mounted_smb2[cmd->item] = candidate;
    candidate = NULL;
    if (cmd->value[0]) {
      strcpy(normalized_roots[cmd->item], normalized);
      rootpath[cmd->item] = normalized_roots[cmd->item];
    } else {
      rootpath[cmd->item] = NULL;
    }
  }
out:
  if (candidate) {
    release_smb2(candidate);
  }
  xSemaphoreGive(remote_sem);
  return ret;
}

static int job_apply(unsigned group)
{
  int ret;

  if (xSemaphoreTake(remote_sem, pdMS_TO_TICKS(KEEPALIVE_WAIT_MS)) != pdTRUE) {
    return VDERR_EBUSY;
  }
  ret = ml_config_apply_saved(group);
  if (ret == VDERR_OK && group != VD_APPLY_TIME) {
    ready = false;
    connecting = true;
    atomic_store(&connection_phase, group != VD_APPLY_WIFI && wifi_ready
                 ? VD_PHASE_WIFI_CONNECTED : VD_PHASE_WIFI_DISCONNECTED);
    for (unsigned i = 0; i < runtime_units; i++) {
      reset_unit(i);
      rootpath[i] = NULL;
      mounted_smb2[i] = NULL;
    }
    human_close();
    disconnect_smb2_all();
    time_valid = false;
    if (group == VD_APPLY_WIFI && wifi_inited) {
      cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
      wifi_ready = false;
      ml_net_reset();
    }
    /* The network loop reconnects after acknowledging the request. Multiple
     * shares can take longer than the host's per-command transport timeout.
     */
  }
  xSemaphoreGive(remote_sem);
  return ret;
}

static void run_job(void)
{
  if (g_job.kind == JOB_WIFI_SCAN) {
    g_job.ret = job_wifi_scan(g_job.res);
  } else if (g_job.kind == JOB_SMB_ENUM) {
    g_job.ret = job_smb_enum(g_job.res);
  } else if (g_job.kind == JOB_SMB_LIST) {
    g_job.ret = job_smb_list(g_job.res);
  } else if (g_job.kind == JOB_MOUNT) {
    g_job.ret = job_mount(g_job.res);
  } else {
    g_job.ret = job_apply(*(unsigned *)g_job.res);
  }
}

/* Sleeps like vTaskDelay(), but runs a requested setup job meanwhile */
static void wait_or_job(TickType_t ticks)
{
  if (ulTaskNotifyTake(pdTRUE, ticks)) {
    run_job();
    xSemaphoreGive(job_done);
  }
}

static int request_job(int kind, void *res)
{
  if (!job_done || !net_task) {
    return VDERR_EBUSY;
  }

  /* Requests are served one at a time by the USB task */
  g_job.kind = kind;
  g_job.res = res;
  xTaskNotifyGive(net_task);
  xSemaphoreTake(job_done, portMAX_DELAY);
  return g_job.ret;
}

/* The error code goes in a different place for each command because the
 * response layout (res_*) differs: most carry an int8_t result first,
 * read/write carry a 16-bit length where a negative value is the error,
 * filedate has no error field (0xffff is the error), and dskfre has a 32-bit
 * result. The driver passes the value to Human68k as is, so it must be written
 * where the driver looks for it. The size returned is the one the response
 * would have, because the transport sizes the response pages from it.
 */
/****************************************************************************
 * Public Functions
 ****************************************************************************/

/* The imported service calls this even when runtime logging is disabled. */
void DPRINTF(int level, char *format, ...)
{
  (void)level;
  (void)format;
}

unsigned ml_remote_smb_units(void)
{
  return units_initialized ? runtime_units : ml_config_smb_units(ml_config_get());
}

bool ml_remote_tools_enabled(void)
{
  return ml_config_tools_enabled(ml_config_get());
}

unsigned ml_remote_units(void)
{
  return ml_remote_smb_units() + (ml_remote_tools_enabled() ? 1 : 0);
}

int ml_network_wifi_scan(struct res_wifi_scan *res)
{
  return request_job(JOB_WIFI_SCAN, res);
}

int ml_network_smb_enum(struct res_smb_enum *res)
{
  return request_job(JOB_SMB_ENUM, res);
}

int ml_network_smb_list(const struct cmd_smb_list *cmd, struct res_smb_list *res)
{
  struct list_request req = {cmd, res};

  return request_job(JOB_SMB_LIST, &req);
}

int ml_network_mount(struct cmd_setconfig *cmd)
{
  if (!cmd->value[0]) {
    int ret = ml_config_set_mount(cmd->item, "", ml_remote_smb_units());
    if (ret == VDERR_OK) {
      atomic_fetch_or(&pending_unmounts, 1u << cmd->item);
    }
    return ret;
  }
  return request_job(JOB_MOUNT, cmd);
}

int ml_network_apply(unsigned group)
{
  return request_job(JOB_APPLY, &group);
}

bool ml_network_wifi_initialized(void)
{
  return atomic_load_explicit(&wifi_inited, memory_order_acquire);
}

bool ml_network_ensure_wifi_init(void)
{
  return wifi_ensure_init() == VDERR_OK;
}

unsigned ml_remote_phase(void)
{
  return atomic_load(&connection_phase);
}

unsigned ml_remote_state(void)
{
  return ready ? VD_NET_READY : connecting ? VD_NET_CONNECTING :
         wifi_ready ? VD_NET_WIFI_READY : VD_NET_DISABLED;
}

bool ml_remote_time(time_t *local)
{
  if (!time_valid) {
    return false;
  }

  /* The offset is the server's UTC time minus the time since boot */
  *local = (time_t)((time_offset_us + (int64_t)to_us_since_boot(get_absolute_time())) / 1000000) +
           atoi(ml_config_get()->tadjust);
  return true;
}

void ml_network_task(void *unused)
{
  uint32_t last_keepalive = to_ms_since_boot(get_absolute_time());

  (void)unused;

  runtime_units = ml_remote_smb_units();
  units_initialized = true;
  job_done = xSemaphoreCreateBinary();
  net_task = xTaskGetCurrentTaskHandle();

  while (1) {
    if (ml_config_get()->wifi_ssid[0]) {
      connecting = !ready;
      xSemaphoreTake(remote_sem, portMAX_DELAY);
      finish_unmounts();
      if (!ready) {
        if (connect_roots() != VDERR_OK) {
          disconnect_smb2_all();
          memset(mounted_smb2, 0, sizeof(mounted_smb2));
          connecting = false;
          atomic_store(&connection_phase, wifi_ready ? VD_PHASE_WIFI_CONNECTED
                                                     : VD_PHASE_WIFI_DISCONNECTED);
        } else if (ready) {
          puts("Remote shares ready");
        }
        finish_unmounts();
      } else {
        human_close();
        if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {
          ready = false;
          wifi_ready = false;
          atomic_store(&connection_phase, VD_PHASE_WIFI_DISCONNECTED);
          ml_net_reset();
          time_valid = false;
          for (unsigned i = 0; i < runtime_units; i++) {
            reset_unit(i);
            rootpath[i] = NULL;
          }
          disconnect_smb2_all();
          memset(mounted_smb2, 0, sizeof(mounted_smb2));
        } else if (to_ms_since_boot(get_absolute_time()) - last_keepalive >=
                   KEEPALIVE_INTERVAL_MS) {
          keepalive_smb2_all();
          last_keepalive = to_ms_since_boot(get_absolute_time());
        }
      }
      xSemaphoreGive(remote_sem);
    } else {
      connecting = false;
      atomic_store(&connection_phase, VD_PHASE_WIFI_DISCONNECTED);
    }
    wait_or_job(pdMS_TO_TICKS(LINK_CHECK_MS));
  }
}

int ml_remote_smb_service(uint8_t *in, size_t length, uint8_t *out)
{
  (void)length;

  /* Do not wait behind WiFi/SMB connection attempts while booting from SD.
   * Once the shares are ready, only keepalive can hold the semaphore for a
   * short time, so wait for it instead of failing the request.
   */
  TickType_t wait = ready ? pdMS_TO_TICKS(KEEPALIVE_WAIT_MS) : 0;

  if (xSemaphoreTake(remote_sem, wait) != pdTRUE) {
    return ml_remote_error_response(in[0], out, _DOSE_BUSYDRV);
  }
  int result;
  if ((!ready || unmount_pending(in[0] >> 5)) && (in[0] & 31) != 0) {
    result = ml_remote_error_response(in[0], out, _DOSE_BUSYDRV);
  } else {
    result = remote_serv(in, out);
  }
  xSemaphoreGive(remote_sem);
  return result > 0 ? result : ml_remote_error_response(in[0], out, _DOSE_ILGFNC);
}

void ml_remote_human_read(uint32_t sector, uint8_t data[512], bool boot_wait)
{
  /* Only the boot loader's explicit request may wait for SMB. */
  if (boot_wait && !ready && ml_remote_smb_units()) {
    TickType_t start = xTaskGetTickCount();
    puts("HUMAN.SYS: waiting for remote shares");
    while (!ready && xTaskGetTickCount() - start < pdMS_TO_TICKS(60000)) {
      vTaskDelay(pdMS_TO_TICKS(20));
    }
  }

  TickType_t wait = (boot_wait || sector != 0) ? pdMS_TO_TICKS(KEEPALIVE_WAIT_MS) : 0;
  if (!ready || xSemaphoreTake(remote_sem, wait) != pdTRUE) {
    if (boot_wait) {
      puts("HUMAN.SYS: remote shares unavailable or busy");
    }
    return;
  }

  if (!ml_remote_smb_units() || unmount_pending(0) || !rootpath[0]) {
    xSemaphoreGive(remote_sem);
    return;
  }

  /* The loader starts reading from the first sector; reopen so that a handle
   * left by an earlier boot is never reused.
   */
  if (sector == 0) {
    human_close();
  }

  if (!human_fh) {
    char path[sizeof(normalized_roots[0]) + 16];
    const char *shpath;
    size_t n = strlen(rootpath[0]);

    snprintf(path, sizeof(path), "%s%sHUMAN.SYS", rootpath[0],
             n && rootpath[0][n - 1] == '/' ? "" : "/");
    human_smb2 = path2smb2(path, &shpath);
    if (human_smb2) {
      human_fh = smb2_open(human_smb2, shpath, O_RDONLY);
    }
    if (!human_fh) {
      puts("HUMAN.SYS open failure");
      xSemaphoreGive(remote_sem);
      return;
    }
  }

  uint64_t cur;
  int r = -1;
  if (smb2_lseek(human_smb2, human_fh, (int64_t)sector * 512, SEEK_SET,
                 &cur) >= 0) {
    r = smb2_read(human_smb2, human_fh, data, 512);
  }

  if (sector == 0) {
    printf("HUMAN.SYS first read: bytes=%d sector=%lu\n", r, sector);
  }

  /* A short read is the end of the file (data keeps the partial sector). */
  if (r != 512) {
    human_close();
  }
  if (r < 0) {
    memset(data, 0, 512);
  }
  xSemaphoreGive(remote_sem);
}
