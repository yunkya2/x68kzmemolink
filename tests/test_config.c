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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config_store.h"
#include "vd_command.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static uint8_t g_flash[ML_CONFIG_SLOTS][ML_CONFIG_SLOT_SIZE];
static int g_fail_write;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

#define CHECK(c) \
  do { \
    if (!(c)) { \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
      exit(1); \
    } \
  } while (0)

static const uint8_t *slot(int i)
{
  return g_flash[i];
}

static int write_slot(int i, const uint8_t *data, size_t size)
{
  CHECK(size % 256 == 0);
  memset(g_flash[i], 0xff, ML_CONFIG_SLOT_SIZE);
  memcpy(g_flash[i], data, size);
  if (g_fail_write) {
    g_flash[i][40] ^= 0x01;   /* programming error */
  }
  return 0;
}

static int erase_slot(int i)
{
  memset(g_flash[i], 0xff, ML_CONFIG_SLOT_SIZE);
  return 0;
}

static const struct ml_config_flash_ops g_ops = { slot, write_slot, erase_slot };

/* Sets the body length and CRC (header layout in docs/config-flash-design.md) */
static void seal(uint8_t *image, size_t length)
{
  uint32_t crc = 0xffffffff;

  for (size_t i = 0; i < length; i++) {
    crc ^= image[28 + i];
    for (int j = 0; j < 8; j++) {
      crc = (crc >> 1) ^ (0xedb88320 & -(crc & 1));
    }
  }
  crc = ~crc;

  image[18] = length & 0xff;
  image[19] = length >> 8;
  memcpy(image + 24, &crc, 4);   /* the host is little endian */
}

static void defaults(struct ml_config *cfg)
{
  memset(cfg, 0, sizeof(*cfg));
  strcpy(cfg->smb_workgroup, "WORKGROUP");
  strcpy(cfg->wifi_ssid, "default-ssid");
  strcpy(cfg->tz, ML_CONFIG_TZ_DEFAULT);
  strcpy(cfg->tadjust, "0");
  strcpy(cfg->timesync, "0");
  strcpy(cfg->usbid, "0");
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int main(void)
{
  struct ml_config cfg, saved, loaded;
  uint32_t seq = 0;
  int active;

  memset(g_flash, 0xff, sizeof(g_flash));

  /* Item access used by the config commands */
  {
    struct ml_config c;
    char v[VD_CFG_VALUE_MAX];
    const char *err;

    defaults(&c);
    strcpy(c.mimic, "1");
    CHECK(ml_config_item_get(&c, VD_CFG_USBID, v) && !strcmp(v, "0"));
    CHECK(ml_config_item_set(&c, VD_CFG_USBID, "1", &err));
    CHECK(ml_config_item_get(&c, VD_CFG_USBID, v) && !strcmp(v, "1"));
    CHECK(!ml_config_item_set(&c, VD_CFG_USBID, "2", &err));

    CHECK(!strcmp(ml_config_mimic_name(&c), "MemoLinkZ"));
    CHECK(ml_config_item_set(&c, VD_CFG_MIMICNAME, "X68k Pad", &err));
    CHECK(!strcmp(ml_config_mimic_name(&c), "X68k Pad"));
    CHECK(ml_config_item_get(&c, VD_CFG_MIMICNAME, v) && !strcmp(v, "X68k Pad"));
    CHECK(!ml_config_item_set(&c, VD_CFG_MIMICNAME, "caf\xe9", &err));
    CHECK(!ml_config_item_set(&c, VD_CFG_MIMICNAME,
                              "0123456789012345678901234567890", &err));
    CHECK(ml_config_item_set(&c, VD_CFG_MIMICNAME, "", &err));
    CHECK(!strcmp(ml_config_mimic_name(&c), "MemoLinkZ"));
    CHECK(!strcmp(c.usbid, "1"));
    CHECK(ml_config_item_set(&c, VD_CFG_USBID, "0", &err));
    CHECK(!strcmp(c.usbid, "0"));
    const char invalid[] = "USBID: 2\n";
    struct ml_config imported;
    CHECK(!ml_config_from_text(invalid, sizeof(invalid) - 1, &c, &imported, &err));
    const char disable_with_change[] = "USBID: 1\nMIMIC: 0\n";
    CHECK(!ml_config_from_text(disable_with_change, sizeof(disable_with_change) - 1,
                               &c, &imported, &err));
    strcpy(c.mimic, "0");
    char text[2048];
    CHECK(ml_config_to_text(&c, text, sizeof(text)) > 0);
    CHECK(strstr(text, "\nMIMIC: 0\r\n"));
    CHECK(strstr(text, "\nMIMICPAD: "));
    CHECK(strstr(text, "\nUSBID: "));
    const char enable_with_change[] = "USBID: 1\nMIMIC: 1\n";
    CHECK(ml_config_from_text(enable_with_change, sizeof(enable_with_change) - 1,
                              &c, &imported, &err));
    CHECK(!strcmp(imported.usbid, "1"));
    strcpy(c.mimic, "1");
    CHECK(ml_config_item_set(&c, VD_CFG_REMOTE0 + 1, "host/share", &err));
    CHECK(ml_config_item_get(&c, VD_CFG_REMOTE0 + 1, v) && !strcmp(v, "host/share"));
    CHECK(ml_config_item_set(&c, VD_CFG_WIFI_PASSWORD, "secret", &err));
    CHECK(ml_config_item_get(&c, VD_CFG_WIFI_PASSWORD, v) && !strcmp(v, "secret"));
    for (unsigned i = 0; i < 2; i++) {
      uint8_t id = i ? VD_CFG_SMB_PASSWORD : VD_CFG_WIFI_PASSWORD;
      const char *passwords[] = {"saved-password", "*", ""};

      for (unsigned j = 0; j < 3; j++) {
        CHECK(ml_config_item_set(&c, id, passwords[j], &err));
        CHECK(ml_config_item_get(&c, id, v) && !strcmp(v, passwords[j]));
      }
    }
    CHECK(!ml_config_item_set(&c, VD_CFG_WIFI_SSID, "a\tb", &err));
    CHECK(!ml_config_item_set(&c, VD_CFG_TADJUST, "12345678", &err));
    CHECK(!ml_config_item_set(&c, VD_CFG_REMOTE_UNITS, "9", &err));
    CHECK(!ml_config_item_set(&c, VD_CFG_REMOTE_UNITS, "8", &err));
    CHECK(!ml_config_item_set(&c, VD_CFG_REMOTE_UNITS, "x", &err));
    CHECK(ml_config_item_set(&c, VD_CFG_REMOTE_UNITS, "7", &err));
    CHECK(ml_config_units(&c) == 7 && ml_config_smb_units(&c) == 7);
    CHECK(ml_config_tools_enabled(&c));
    CHECK(!ml_config_item_set(&c, VD_CFG_TOOLSDRIVE, "2", &err));
    CHECK(!ml_config_item_set(&c, VD_CFG_TOOLSDRIVE, "yes", &err));
    CHECK(ml_config_item_set(&c, VD_CFG_TOOLSDRIVE, "0", &err));
    CHECK(!ml_config_tools_enabled(&c) && ml_config_smb_units(&c) == 7);
    CHECK(!ml_config_item_set(&c, VD_CFG_REMOTE0 + 7, "share/hidden", &err));
    CHECK(ml_config_item_set(&c, VD_CFG_TOOLSDRIVE, "", &err));
    CHECK(ml_config_smb_units(&c) == 7);
    CHECK(!ml_config_from_text("TOOLSDRIVE: 2\n", 14, &c, &loaded, &err));
    CHECK(ml_config_item_set(&c, VD_CFG_REMOTE_UNITS, "0", &err));
    CHECK(ml_config_units(&c) == 0);
    CHECK(!ml_config_from_text("REMOTEUNIT: x\n", 14, &c, &loaded, &err));
    CHECK(!ml_config_from_text("REMOTEUNIT: 8\n", 14, &c, &loaded, &err));
    CHECK(!ml_config_from_text("REMOTE7: share\n", 15, &c, &loaded, &err));
    CHECK(!ml_config_item_set(&c, 99, "x", &err));
    CHECK(!ml_config_item_get(&c, 99, v));
    CHECK(ml_config_item_set(&c, VD_CFG_TZ, "UTC0", &err));
    CHECK(ml_config_item_get(&c, VD_CFG_TZ, v) && !strcmp(v, "UTC0"));
    CHECK(!ml_config_item_set(&c, VD_CFG_TIMESYNC, "", &err));
    CHECK(!ml_config_item_set(&c, VD_CFG_TIMESYNC, "2", &err));
    CHECK(ml_config_item_set(&c, VD_CFG_TIMESYNC, "0", &err));
    CHECK(ml_config_item_get(&c, VD_CFG_TIMESYNC, v) && !strcmp(v, "0"));
    CHECK(!ml_config_from_text("TIMESYNC: 2\n", 12, &c, &loaded, &err));
  }

  /* No settings: the defaults stay */
  defaults(&loaded);
  CHECK(ml_config_load(&g_ops, &loaded, &seq) == -1);
  CHECK(strcmp(loaded.wifi_ssid, "default-ssid") == 0);
  CHECK(!strcmp(loaded.smb_workgroup, "WORKGROUP"));
  {
    char text[2048];
    size_t n = ml_config_to_text(&loaded, text, sizeof(text));

    CHECK(n > 0 && n < sizeof(text));
    text[n] = 0;
    CHECK(strstr(text, "SMB2_WORKGROUP: WORKGROUP\r\n"));
    CHECK(strstr(text, "TIMESYNC: 0\r\n"));
  }


  /* The first save goes to slot 0, the next alternates */
  defaults(&saved);
  strcpy(saved.wifi_ssid, "ssid1");
  strcpy(saved.wifi_password, "pass");
  strcpy(saved.smb_server, "server");
  strcpy(saved.tadjust, "-32400");
  strcpy(saved.remote[0], "share/a");
  strcpy(saved.remote[6], "share/h");
  active = ml_config_save(&g_ops, &saved, -1, 0);
  CHECK(active == 0);
  seq = 1;

  strcpy(saved.wifi_ssid, "ssid2");
  active = ml_config_save(&g_ops, &saved, active, seq);
  CHECK(active == 1);
  seq = 2;

  defaults(&loaded);
  CHECK(ml_config_load(&g_ops, &loaded, &seq) == 1);
  CHECK(seq == 2);
  CHECK(strcmp(loaded.wifi_ssid, "ssid2") == 0);
  CHECK(strcmp(loaded.remote[6], "share/h") == 0);
  CHECK(strcmp(loaded.tadjust, "-32400") == 0);
  CHECK(ml_config_units(&loaded) == 0);

  /* A corrupted newest slot falls back to the older one */
  g_flash[1][ML_CONFIG_SLOT_SIZE / 8] = 0;
  g_flash[1][30] ^= 0x55;
  defaults(&loaded);
  CHECK(ml_config_load(&g_ops, &loaded, &seq) == 0);
  CHECK(seq == 1);
  CHECK(strcmp(loaded.wifi_ssid, "ssid1") == 0);

  /* A failed programming is detected and the old slot stays in use */
  g_fail_write = 1;
  active = ml_config_save(&g_ops, &saved, 0, 1);
  CHECK(active == -1);
  g_fail_write = 0;
  defaults(&loaded);
  CHECK(ml_config_load(&g_ops, &loaded, &seq) == 0);
  CHECK(strcmp(loaded.wifi_ssid, "ssid1") == 0);

  /* A value is empty in flash: it overrides a non-empty default */
  memset(&cfg, 0, sizeof(cfg));
  strcpy(cfg.usbid, "0");
  CHECK(ml_config_save(&g_ops, &cfg, -1, 0) == 0);
  defaults(&loaded);
  CHECK(ml_config_load(&g_ops, &loaded, &seq) == 0);
  CHECK(loaded.wifi_ssid[0] == 0);
  CHECK(loaded.smb_workgroup[0] == 0);

  /* Unknown items are skipped; an overlong item rejects the slot */
  {
    uint8_t image[ML_CONFIG_SLOT_SIZE];
    struct ml_config probe;
    uint32_t s;

    memset(&cfg, 0, sizeof(cfg));
    size_t n = ml_config_encode(&cfg, 7, image);
    CHECK(n > 0);

    /* Replace the body with an unknown item followed by the SMB user */
    static const uint8_t unknown_then_user[] = { 99, 3, 'x', 'y', 'z', 4, 2, 'u', 'v' };
    memcpy(image + 28, unknown_then_user, sizeof(unknown_then_user));
    seal(image, sizeof(unknown_then_user));
    defaults(&probe);
    CHECK(ml_config_decode(image, &probe, &s));
    CHECK(strcmp(probe.smb_user, "uv") == 0);
    CHECK(strcmp(probe.wifi_ssid, "default-ssid") == 0);

    static const uint8_t invalid_mode[] = { VD_CFG_USBID, 1, '2' };
    memcpy(image + 28, invalid_mode, sizeof(invalid_mode));
    seal(image, sizeof(invalid_mode));
    CHECK(!ml_config_decode(image, &probe, &s));

    /* WIFI_SSID is limited to 32 characters */
    uint8_t *p = image + 28;
    p[0] = 1;
    p[1] = 33;
    memset(p + 2, 'a', 33);
    seal(image, 35);
    defaults(&probe);
    CHECK(!ml_config_decode(image, &probe, &s));
    CHECK(strcmp(probe.wifi_ssid, "default-ssid") == 0);

    /* An item running past the end of the body */
    p[1] = 10;
    seal(image, 5);
    CHECK(!ml_config_decode(image, &probe, &s));
  }

  /* Text form: passwords are hidden and "*" keeps the current value */
  {
    char text[2048];
    struct ml_config edited;
    const char *err = NULL;

    defaults(&cfg);
    strcpy(cfg.wifi_password, "secret");
    strcpy(cfg.remote[0], "share/a");
    size_t n = ml_config_to_text(&cfg, text, sizeof(text));
    CHECK(n > 0);
    text[n] = 0;
    CHECK(strstr(text, "WIFI_PASSWORD: ********\r\n"));
    CHECK(!strstr(text, "secret"));
    CHECK(strstr(text, "[MemoLink-Z Configuration]\r\n"));
    CHECK(strstr(text, "SMB2_USERNAME: "));
    CHECK(strstr(text, "\r\n\r\n# Time settings: POSIX timezone and additional adjustment in seconds.\r\nTZ: JST-9\r\nTADJUST: "));

    CHECK(strstr(text, "REMOTE0: share/a\r\n"));
    CHECK(ml_config_to_text(&cfg, text, 100) == 0);

    CHECK(ml_config_from_text(text, n, &cfg, &edited, &err));
    CHECK(memcmp(&edited, &cfg, sizeof(cfg)) == 0);

    const char edit[] = "# c\r\nwifi_ssid =  new ssid  \r\nWIFI_PASSWORD=pw2\r\n"
                        "SMB_PASSWORD=*\r\nTADJUST=32400\r\nREMOTE6=share/h   \r\n\r\n";
    strcpy(cfg.smb_password, "smbpw");
    CHECK(ml_config_from_text(edit, strlen(edit), &cfg, &edited, &err));
    CHECK(strcmp(edited.wifi_ssid, "new ssid") == 0);
    CHECK(strcmp(edited.wifi_password, "pw2") == 0);
    CHECK(strcmp(edited.smb_password, "smbpw") == 0);
    CHECK(strcmp(edited.tadjust, "32400") == 0);
    CHECK(strcmp(edited.remote[6], "share/h") == 0);
    CHECK(strcmp(edited.remote[0], "share/a") == 0);   /* absent lines keep the value */

    const char template_edit[] =
      "[MemoLink-Z Configuration]\r\n# connection\r\n"
      "WIFI_SSID: example\r\nWIFI_PASSWORD: ********\r\n"
      "SMB2_SERVER: 192.0.2.1\r\nSMB2_USERNAME: user\r\n"
      "SMB2_PASSWORD: ********\r\nSMB2_WORKGROUP: WORKGROUP\r\n"
      "REMOTE0: share/folder:with=marks\r\n";
    CHECK(ml_config_from_text(template_edit, strlen(template_edit), &cfg, &edited, &err));
    CHECK(!strcmp(edited.wifi_ssid, "example"));
    CHECK(!strcmp(edited.smb_user, "user"));
    CHECK(!strcmp(edited.wifi_password, cfg.wifi_password));
    CHECK(!strcmp(edited.smb_password, cfg.smb_password));
    CHECK(!strcmp(edited.remote[0], "share/folder:with=marks"));
    const char clear_passwords[] = "WIFI_PASSWORD: \nSMB2_PASSWORD: \n";
    CHECK(ml_config_from_text(clear_passwords, strlen(clear_passwords),
                               &cfg, &edited, &err));
    CHECK(!edited.wifi_password[0] && !edited.smb_password[0]);

    /* The empty configuration is the editable template, not an empty file. */
    memset(&edited, 0, sizeof(edited));
    strcpy(edited.timesync, "1");
    strcpy(edited.usbid, "0");
    n = ml_config_to_text(&edited, text, sizeof(text));
    CHECK(n > 0 && n < sizeof(text));
    text[n] = 0;
    CHECK(strstr(text, "WIFI_PASSWORD: \r\n"));
    CHECK(strstr(text, "REMOTE6: \r\n"));
    CHECK(ml_config_from_text(text, n, &edited, &loaded, &err));
    CHECK(!memcmp(&edited, &loaded, sizeof(edited)));

    /* Maximum-length values must still fit the virtual file buffer. */
    memset(&edited, 'x', sizeof(edited));
    edited.wifi_ssid[ML_CONFIG_SSID_MAX] = 0;
    edited.wifi_password[ML_CONFIG_PASSWORD_MAX] = 0;
    edited.smb_server[ML_CONFIG_SERVER_MAX] = 0;
    edited.smb_user[ML_CONFIG_USER_MAX] = 0;
    edited.smb_password[ML_CONFIG_PASSWORD_MAX] = 0;
    edited.smb_workgroup[ML_CONFIG_WORKGROUP_MAX] = 0;
    edited.tz[ML_CONFIG_TZ_MAX] = 0;
    strcpy(edited.tadjust, "0");
    strcpy(edited.remote_units, "7");
    strcpy(edited.tools_drive, "1");
    edited.mimic_name[ML_CONFIG_MIMICNAME_MAX] = 0;
    strcpy(edited.usbid, "1");
    strcpy(edited.mimic, "1");
    strcpy(edited.mimic_pad, "0");
    strcpy(edited.timesync, "1");
    for (unsigned i = 0; i < ML_SMB_MAX; i++) {
      edited.remote[i][ML_CONFIG_REMOTE_MAX] = 0;
    }
    n = ml_config_to_text(&edited, text, sizeof(text));
    CHECK(n > 0 && n < sizeof(text));
    CHECK(ml_config_from_text(text, n, &edited, &loaded, &err));
    CHECK(!memcmp(&edited, &loaded, sizeof(edited)));

    /* Failures leave the output untouched */
    memset(&edited, 'x', sizeof(edited));
    CHECK(!ml_config_from_text("BOGUS=1\n", 9, &cfg, &edited, &err));
    CHECK(!ml_config_from_text("REMOTE8=a\n", 10, &cfg, &edited, &err));
    CHECK(!ml_config_from_text("no equals\n", 10, &cfg, &edited, &err));
    CHECK(!ml_config_from_text("WIFI_SSID=a\001b\n", 14, &cfg, &edited, &err));
    CHECK(!ml_config_from_text("WIFI_SSID=a\0b\n", 14, &cfg, &edited, &err));
    {
      char longv[80] = "WIFI_SSID=";
      memset(longv + 10, 'a', 33);
      longv[43] = '\n';
      CHECK(!ml_config_from_text(longv, 44, &cfg, &edited, &err));
    }
    CHECK(edited.wifi_ssid[0] == 'x');
  }

  /* Older flash slots without TZ or TIMESYNC inherit their defaults. */
  {
    uint8_t image[ML_CONFIG_SLOT_SIZE];
    uint32_t sequence;
    const char *error;

    defaults(&cfg);
    CHECK(ml_config_encode(&cfg, 9, image) > 0);
    size_t length = image[18] | (image[19] << 8);
    size_t pos = 28;
    while (pos < 28 + length && image[pos] != 8) {
      pos += 2 + image[pos + 1];
    }
    CHECK(pos < 28 + length);
    size_t item_size = 2 + image[pos + 1];
    memmove(image + pos, image + pos + item_size, 28 + length - pos - item_size);
    length -= item_size;
    pos = 28;
    while (pos < 28 + length && image[pos] != VD_CFG_TIMESYNC) {
      pos += 2 + image[pos + 1];
    }
    CHECK(pos < 28 + length);
    item_size = 2 + image[pos + 1];
    memmove(image + pos, image + pos + item_size, 28 + length - pos - item_size);
    seal(image, length - item_size);
    defaults(&loaded);
    CHECK(ml_config_decode(image, &loaded, &sequence));
    CHECK(!strcmp(loaded.tz, "JST-9"));
    CHECK(!strcmp(loaded.timesync, "0"));
    const char utc[] = "TZ: UTC0\nTADJUST: 60\n";
    CHECK(ml_config_from_text(utc, strlen(utc), &cfg, &saved, &error));
    CHECK(ml_config_encode(&saved, 10, image) > 0);
    CHECK(ml_config_decode(image, &loaded, &sequence));
    CHECK(!strcmp(loaded.tz, "UTC0") && !strcmp(loaded.tadjust, "60"));
  }

  /* Clear removes both slots */
  CHECK(ml_config_clear(&g_ops) == 0);
  defaults(&loaded);
  CHECK(ml_config_load(&g_ops, &loaded, &seq) == -1);

  puts("config store: PASS");
  return 0;
}
