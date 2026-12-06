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

#include <stdlib.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "config_store.h"
#include "vd_command.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define CONFIG_MAGIC "MemoLinkConfig"
#define CONFIG_VERSION 1

#define OFF_VERSION 16
#define OFF_LENGTH 18
#define OFF_SEQUENCE 20
#define OFF_CRC 24
#define OFF_BODY 28

/* Flash programming unit: the image written is padded with 0xff to this */
#define PAGE_SIZE 256

struct item_desc {
  uint8_t id;
  const char *name;
  bool secret;
  size_t offset;
  size_t max;   /* maximum string length without the NUL */
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct item_desc g_fixed_items[] = {
  { VD_CFG_WIFI_SSID, "WIFI_SSID", false, offsetof(struct ml_config, wifi_ssid), ML_CONFIG_SSID_MAX },
  { VD_CFG_WIFI_PASSWORD, "WIFI_PASSWORD", true, offsetof(struct ml_config, wifi_password), ML_CONFIG_PASSWORD_MAX },
  { VD_CFG_SMB_SERVER, "SMB2_SERVER", false, offsetof(struct ml_config, smb_server), ML_CONFIG_SERVER_MAX },
  { VD_CFG_SMB_USER, "SMB2_USERNAME", false, offsetof(struct ml_config, smb_user), ML_CONFIG_USER_MAX },
  { VD_CFG_SMB_PASSWORD, "SMB2_PASSWORD", true, offsetof(struct ml_config, smb_password), ML_CONFIG_PASSWORD_MAX },
  { VD_CFG_SMB_WORKGROUP, "SMB2_WORKGROUP", false, offsetof(struct ml_config, smb_workgroup), ML_CONFIG_WORKGROUP_MAX },
  { VD_CFG_TZ, "TZ", false, offsetof(struct ml_config, tz), ML_CONFIG_TZ_MAX },
  { VD_CFG_TADJUST, "TADJUST", false, offsetof(struct ml_config, tadjust), ML_CONFIG_TADJUST_MAX },
  { VD_CFG_TIMESYNC, "TIMESYNC", false, offsetof(struct ml_config, timesync), 1 },
  { VD_CFG_TOOLSDRIVE, "TOOLSDRIVE", false, offsetof(struct ml_config, tools_drive), 1 },
  { VD_CFG_MIMIC, "MIMIC", false, offsetof(struct ml_config, mimic), 1 },
  { VD_CFG_MIMICPAD, "MIMICPAD", false, offsetof(struct ml_config, mimic_pad), 1 },
  { VD_CFG_USBID, "USBID", false, offsetof(struct ml_config, usbid), 1 },
  { VD_CFG_MIMICNAME, "MIMICNAME", false, offsetof(struct ml_config, mimic_name), ML_CONFIG_MIMICNAME_MAX },
  { VD_CFG_REMOTE_UNITS, "REMOTEUNIT", false, offsetof(struct ml_config, remote_units), 1 },
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static bool binary_flag_valid(const char *value)
{
  return !strcmp(value, "0") || !strcmp(value, "1");
}

static bool mimic_name_valid(const char *value)
{
  for (const unsigned char *c = (const unsigned char *)value; *c; c++) {
    if (*c < 0x20 || *c > 0x7e) {
      return false;
    }
  }

  return true;
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
  uint32_t crc = 0xffffffff;

  while (n--) {
    crc ^= *p++;
    for (int i = 0; i < 8; i++) {
      crc = (crc >> 1) ^ (0xedb88320 & -(crc & 1));
    }
  }

  return ~crc;
}

static void put16(uint8_t *p, uint16_t v)
{
  p[0] = v & 0xff;
  p[1] = v >> 8;
}

static void put32(uint8_t *p, uint32_t v)
{
  put16(p, v & 0xffff);
  put16(p + 2, v >> 16);
}

static uint16_t get16(const uint8_t *p)
{
  return p[0] | (p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
  return get16(p) | ((uint32_t)get16(p + 2) << 16);
}

/* Finds the destination string of an item. Returns NULL if unknown. */
static char *item_dest(struct ml_config *cfg, uint8_t id, size_t *max)
{
  for (size_t i = 0; i < sizeof(g_fixed_items) / sizeof(g_fixed_items[0]); i++) {
    if (g_fixed_items[i].id == id) {
      *max = g_fixed_items[i].max;
      return (char *)cfg + g_fixed_items[i].offset;
    }
  }

  if (id >= VD_CFG_REMOTE0 && id < VD_CFG_REMOTE0 + ML_SMB_MAX) {
    *max = ML_CONFIG_REMOTE_MAX;
    return cfg->remote[id - VD_CFG_REMOTE0];
  }

  return NULL;
}


static uint8_t *put_item(uint8_t *p, uint8_t id, const char *value)
{
  size_t n = strlen(value);

  p[0] = id;
  p[1] = n;
  memcpy(p + 2, value, n);
  return p + 2 + n;
}

static char *trim(char *s)
{
  while (*s && isspace((unsigned char)*s)) {
    s++;
  }

  size_t n = strlen(s);
  while (n && isspace((unsigned char)s[n - 1])) {
    s[--n] = '\0';
  }

  return s;
}

/* Appends a line "NAME: value" at *pos. Returns false if it does not fit. */
static bool put_text(char *buf, size_t size, size_t *pos, const char *text)
{
  size_t n = strlen(text);

  if (n >= size - *pos) {
    return false;
  }
  memcpy(buf + *pos, text, n);
  *pos += n;
  return true;
}

static bool put_line(char *buf, size_t size, size_t *pos, const char *name,
                     const char *value)
{
  int n = snprintf(buf + *pos, size - *pos, "%s: %s\r\n", name, value);

  if (n < 0 || (size_t)n >= size - *pos) {
    return false;
  }

  *pos += n;
  return true;
}

static const char *slot_bad_reason(const uint8_t *slot)
{
  if (memcmp(slot, CONFIG_MAGIC, sizeof(CONFIG_MAGIC) - 1) != 0) {
    return "magic";
  }
  if (get16(slot + OFF_VERSION) != CONFIG_VERSION) {
    return "version";
  }

  size_t length = get16(slot + OFF_LENGTH);
  if (OFF_BODY + length > ML_CONFIG_SLOT_SIZE) {
    return "length";
  }
  if (crc32(slot + OFF_BODY, length) != get32(slot + OFF_CRC)) {
    return "crc";
  }

  return NULL;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

size_t ml_config_encode(const struct ml_config *cfg, uint32_t sequence,
                        uint8_t *slot)
{
  uint8_t *p = slot + OFF_BODY;

  /* Every item is written, even when empty, so that it overrides the default */
  for (size_t i = 0; i < sizeof(g_fixed_items) / sizeof(g_fixed_items[0]); i++) {
    p = put_item(p, g_fixed_items[i].id, (const char *)cfg + g_fixed_items[i].offset);
  }
  for (int i = 0; i < ML_SMB_MAX; i++) {
    p = put_item(p, VD_CFG_REMOTE0 + i, cfg->remote[i]);
  }

  size_t length = p - (slot + OFF_BODY);
  if (OFF_BODY + length > ML_CONFIG_SLOT_SIZE) {
    return 0;
  }

  memset(slot, 0, OFF_BODY);
  memcpy(slot, CONFIG_MAGIC, sizeof(CONFIG_MAGIC) - 1);
  put16(slot + OFF_VERSION, CONFIG_VERSION);
  put16(slot + OFF_LENGTH, length);
  put32(slot + OFF_SEQUENCE, sequence);
  put32(slot + OFF_CRC, crc32(slot + OFF_BODY, length));

  return OFF_BODY + length;
}

bool ml_config_decode(const uint8_t *slot, struct ml_config *cfg,
                      uint32_t *sequence)
{
  if (slot_bad_reason(slot)) {
    return false;
  }

  struct ml_config work = *cfg;
  const uint8_t *p = slot + OFF_BODY;
  const uint8_t *end = p + get16(slot + OFF_LENGTH);

  while (p < end) {
    if (end - p < 2 || end - p < 2 + p[1]) {
      return false;
    }

    size_t max;
    char *dest = item_dest(&work, p[0], &max);
    if (dest) {
      if (p[1] > max || memchr(p + 2, 0, p[1])) {
        return false;
      }
      memcpy(dest, p + 2, p[1]);
      dest[p[1]] = '\0';
      if (p[0] == VD_CFG_USBID && !binary_flag_valid(dest)) {
        return false;
      }
      if (p[0] == VD_CFG_MIMICNAME && !mimic_name_valid(dest)) {
        return false;
      }
      if ((p[0] == VD_CFG_TOOLSDRIVE || p[0] == VD_CFG_MIMIC ||
           p[0] == VD_CFG_MIMICPAD) && dest[0] &&
          dest[0] != '0' && dest[0] != '1') {
        return false;
      }
      if (p[0] == VD_CFG_REMOTE_UNITS && dest[0] &&
          (dest[0] < '0' || dest[0] > '7')) {
        return false;
      }
    }
    p += 2 + p[1];
  }

  *cfg = work;
  *sequence = get32(slot + OFF_SEQUENCE);
  return true;
}

int ml_config_load(const struct ml_config_flash_ops *ops, struct ml_config *cfg,
                   uint32_t *sequence)
{
  int best = -1;
  uint32_t best_seq = 0;
  struct ml_config best_cfg = *cfg;

  for (int i = 0; i < ML_CONFIG_SLOTS; i++) {
    struct ml_config work = *cfg;
    uint32_t seq;

    if (!ml_config_decode(ops->slot(i), &work, &seq)) {
      continue;
    }
    /* Sequence numbers are compared with wraparound */
    if (best < 0 || (int32_t)(seq - best_seq) > 0) {
      best = i;
      best_seq = seq;
      best_cfg = work;
    }
  }

  if (best >= 0) {
    *cfg = best_cfg;
    *sequence = best_seq;
  }
  return best;
}

int ml_config_save(const struct ml_config_flash_ops *ops,
                   const struct ml_config *cfg, int active, uint32_t sequence)
{
  int target = (active == 0) ? 1 : 0;
  uint32_t next = (active < 0) ? 1 : sequence + 1;

  /* Allocated only while saving; a static image would cost 4 KiB of RAM */
  uint8_t *image = malloc(ML_CONFIG_SLOT_SIZE);
  if (!image) {
    return -1;
  }

  size_t size = ml_config_encode(cfg, next, image);
  if (size == 0) {
    free(image);
    return -1;
  }

  size_t padded = (size + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1);
  memset(image + size, 0xff, padded - size);

  int ret = ops->write(target, image, padded);
  free(image);
  if (ret != 0) {
    return -1;
  }

  /* Read back: the slot is valid only if it has the same contents */
  struct ml_config check = *cfg;
  uint32_t seq;
  if (!ml_config_decode(ops->slot(target), &check, &seq) || seq != next ||
      memcmp(&check, cfg, sizeof(check)) != 0) {
    return -1;
  }

  return target;
}

int ml_config_clear(const struct ml_config_flash_ops *ops)
{
  int ret = 0;

  for (int i = 0; i < ML_CONFIG_SLOTS; i++) {
    if (ops->erase(i) != 0) {
      ret = -1;
    }
  }

  return ret;
}

size_t ml_config_to_text(const struct ml_config *cfg, char *buf, size_t size)
{
  static const char header[] =
    "[MemoLink-Z Configuration]\r\n\r\n"
    "# Edit values and save. Changes are saved to flash, then the device restarts.\r\n"
    "# Password ******** keeps the saved value; blank clears it.\r\n\r\n"
    "# Wi-Fi connection\r\n";
  size_t pos = 0;

  if (!put_text(buf, size, &pos, header)) {
    return 0;
  }

  for (size_t i = 0; i < sizeof(g_fixed_items) / sizeof(g_fixed_items[0]); i++) {
    const char *value = (const char *)cfg + g_fixed_items[i].offset;

    if (g_fixed_items[i].id == VD_CFG_SMB_SERVER &&
        !put_text(buf, size, &pos, "\r\n# SMB file sharing connection\r\n")) {
      return 0;
    }
    if (g_fixed_items[i].id == VD_CFG_TZ &&
        !put_text(buf, size, &pos,
                  "\r\n# Time settings: POSIX timezone and additional adjustment in seconds.\r\n")) {
      return 0;
    }
    if (g_fixed_items[i].id == VD_CFG_TIMESYNC &&
        !put_text(buf, size, &pos, "# Automatic X68000 clock synchronization: 1=on, 0=off.\r\n")) {
      return 0;
    }
    if (g_fixed_items[i].id == VD_CFG_TOOLSDRIVE &&
        !put_text(buf, size, &pos,
                  "\r\n# Tools: 1=on, 0=off.\r\n")) {
      return 0;
    }
    if (g_fixed_items[i].id == VD_CFG_REMOTE_UNITS &&
        !put_text(buf, size, &pos,
                  "\r\n# Remote drive count: 0..7; blank disables remote drives.\r\n")) {
      return 0;
    }
    if (g_fixed_items[i].secret && value[0]) {
      value = "********";
    }
    if (!put_line(buf, size, &pos, g_fixed_items[i].name, value)) {
      return 0;
    }
  }

  if (!put_text(buf, size, &pos,
                "\r\n# Remote drives: share/folder; blank unmounts.\r\n")) {
    return 0;
  }

  for (int i = 0; i < ML_SMB_MAX; i++) {
    char name[16];

    snprintf(name, sizeof(name), "REMOTE%d", i);
    if (!put_line(buf, size, &pos, name, cfg->remote[i])) {
      return 0;
    }
  }

  return pos;
}

bool ml_config_from_text(const char *text, size_t length,
                         const struct ml_config *base, struct ml_config *out,
                         const char **error)
{
  struct ml_config work = *base;
  size_t pos = 0;

  if (memchr(text, 0, length)) {
    *error = "NUL in text";
    return false;
  }

  while (pos < length) {
    char line[ML_CONFIG_REMOTE_MAX + 32];
    size_t start = pos;

    while (pos < length && text[pos] != '\n') {
      pos++;
    }

    size_t n = pos - start;
    if (pos < length) {
      pos++;
    }
    if (n >= sizeof(line)) {
      *error = "line too long";
      return false;
    }

    memcpy(line, text + start, n);
    line[n] = '\0';

    char *s = trim(line);
    if (!*s || *s == '#' || *s == ';') {
      continue;
    }

    if (!strcmp(s, "[MemoLink-Z Configuration]")) {
      continue;
    }

    char *eq = strpbrk(s, ":=");
    if (!eq) {
      *error = "line without ':' or '='";
      return false;
    }
    *eq = '\0';

    char *key = trim(s);
    char *value = trim(eq + 1);

    /* Accept files saved before the SMB2 names were adopted. */
    if (!strcasecmp(key, "SMB_SERVER")) {
      key = "SMB2_SERVER";
    } else if (!strcasecmp(key, "SMB_USER")) {
      key = "SMB2_USERNAME";
    } else if (!strcasecmp(key, "SMB_PASSWORD")) {
      key = "SMB2_PASSWORD";
    } else if (!strcasecmp(key, "SMB_WORKGROUP")) {
      key = "SMB2_WORKGROUP";
    }

    char *dest = NULL;
    size_t max = 0;
    bool secret = false;

    for (size_t i = 0; i < sizeof(g_fixed_items) / sizeof(g_fixed_items[0]); i++) {
      if (!strcasecmp(key, g_fixed_items[i].name)) {
        dest = (char *)&work + g_fixed_items[i].offset;
        max = g_fixed_items[i].max;
        secret = g_fixed_items[i].secret;
      }
    }
    if (!dest && !strncasecmp(key, "REMOTE", 6) && key[6] >= '0' &&
        key[6] < '0' + ML_SMB_MAX && key[7] == '\0') {
      dest = work.remote[key[6] - '0'];
      max = ML_CONFIG_REMOTE_MAX;
    }
    if (!dest) {
      *error = "unknown item";
      return false;
    }

    for (const char *c = value; *c; c++) {
      if ((unsigned char)*c < 0x20) {
        *error = "control character in value";
        return false;
      }
    }
    if (strlen(value) > max) {
      *error = "value too long";
      return false;
    }

    if (secret && (!strcmp(value, "*") || !strcmp(value, "********"))) {
      continue;
    }
    if (dest == work.remote_units && value[0] &&
        (value[0] < '0' || value[0] > '0' + ML_SMB_MAX || value[1])) {
      *error = "invalid remote unit count";
      return false;
    }
    if (dest == work.tools_drive && value[0] && strcmp(value, "0") && strcmp(value, "1")) {
      *error = "invalid tools drive setting";
      return false;
    }
    if (dest == work.timesync && strcmp(value, "0") && strcmp(value, "1")) {
      *error = "invalid time sync setting";
      return false;
    }
    if ((dest == work.mimic || dest == work.mimic_pad) && value[0] && !binary_flag_valid(value)) {
      *error = "invalid Mimic setting";
      return false;
    }
    if (dest == work.usbid && !binary_flag_valid(value)) {
      *error = "invalid USB ID mode";
      return false;
    }
    if (dest == work.mimic_name && !mimic_name_valid(value)) {
      *error = "invalid Mimic device name";
      return false;
    }
    strcpy(dest, value);
  }

  if (!ml_config_mimic_enabled(&work) && strcmp(work.usbid, base->usbid)) {
    *error = "USBID requires MIMIC";
    return false;
  }

  *out = work;
  return true;
}

bool ml_config_item_get(const struct ml_config *cfg, uint8_t id, char *value)
{
  size_t max;
  const char *src = item_dest((struct ml_config *)cfg, id, &max);

  if (!src) {
    return false;
  }

  strcpy(value, src);
  return true;
}

bool ml_config_item_set(struct ml_config *cfg, uint8_t id, const char *value,
                        const char **error)
{
  size_t max;
  char *dest = item_dest(cfg, id, &max);

  if (!dest) {
    *error = "unknown item";
    return false;
  }

  for (const char *c = value; *c; c++) {
    if ((unsigned char)*c < 0x20) {
      *error = "control character in value";
      return false;
    }
  }
  if (strlen(value) > max) {
    *error = "value too long";
    return false;
  }


  if (id == VD_CFG_REMOTE_UNITS && value[0] &&
      (value[0] < '0' || value[0] > '0' + ML_SMB_MAX || value[1])) {
    *error = "invalid remote unit count";
    return false;
  }
  if (id == VD_CFG_TOOLSDRIVE && value[0] && strcmp(value, "0") && strcmp(value, "1")) {
    *error = "invalid tools drive setting";
    return false;
  }
  if (id == VD_CFG_TIMESYNC && strcmp(value, "0") && strcmp(value, "1")) {
    *error = "invalid time sync setting";
    return false;
  }
  if ((id == VD_CFG_MIMIC || id == VD_CFG_MIMICPAD) && value[0] && !binary_flag_valid(value)) {
    *error = "invalid Mimic setting";
    return false;
  }
  if (id == VD_CFG_USBID) {
    if (!ml_config_mimic_enabled(cfg)) {
      *error = "USBID requires MIMIC";
      return false;
    }
    if (!binary_flag_valid(value)) {
      *error = "invalid USB ID mode";
      return false;
    }
  }
  if (id == VD_CFG_MIMICNAME && !mimic_name_valid(value)) {
    *error = "invalid Mimic device name";
    return false;
  }
  strcpy(dest, value);
  return true;
}

unsigned ml_config_units(const struct ml_config *cfg)
{
  if (cfg->remote_units[0] >= '0' && cfg->remote_units[0] <= '7' &&
      !cfg->remote_units[1]) {
    return cfg->remote_units[0] - '0';
  }

  return 0;
}

bool ml_config_tools_enabled(const struct ml_config *cfg)
{
  return cfg->tools_drive[0] != '0';
}

bool ml_config_mimic_enabled(const struct ml_config *cfg)
{
  return cfg->mimic[0] == '1';
}

bool ml_config_mimic_pad_enabled(const struct ml_config *cfg)
{
  return ml_config_mimic_enabled(cfg) && cfg->mimic_pad[0] == '1';
}

const char *ml_config_mimic_name(const struct ml_config *cfg)
{
  return cfg->mimic_name[0] ? cfg->mimic_name : ML_CONFIG_MIMICNAME_DEFAULT;
}

unsigned ml_config_smb_units(const struct ml_config *cfg)
{
  unsigned units = ml_config_units(cfg);

  return units;
}
