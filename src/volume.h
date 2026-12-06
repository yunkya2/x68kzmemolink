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

#ifndef MEMOLINK_VOLUME_H
#define MEMOLINK_VOLUME_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

#define ML_PATH_MAX 512
#define ML_INI_MAX 8192
/* Generated pscsi.ini uses short image aliases. Native scsi.ini may retain
 * six original values plus the header and the remote image entry. */
#define ML_GENERATED_PSCSI_INI_MAX 256
#ifdef MEMOLINK_NO_SD
#define ML_GENERATED_SCSI_INI_MAX 256
#define ML_NODE_MAX 15   /* Root, system files/directories, and two remote images. */
#else
#define ML_GENERATED_SCSI_INI_MAX (6 * (ML_PATH_MAX + 6) + 32)
#define ML_NODE_MAX 35
#define ML_IMAGE_MAX 20
#define ML_EXTRA_INI_MAX 8
#endif
#define ML_CLUSTER_SECTORS 64u
#define ML_FAT_SECTORS 8192u
#define ML_DATA_START (32u + 2u * ML_FAT_SECTORS)
#define ML_SECTORS (ML_DATA_START + (0x100000u - 2u) * ML_CLUSTER_SECTORS)
#define ML_REMOTE_SIZE 0x80000000u

#define ML_CONFIG_TXT_PATH "/config.txt"
#define ML_CONFIG_TXT_MAX 2048
#define ML_BACKEND_ERASE_CONFIG (-7)
#define ML_BACKEND_ERASE_ALL (-8)
#define ML_BACKEND_README (-9)
#define ML_BACKEND_INDEX (-10)
#define ML_PROJECT_URL "https://github.com/yunkya2/x68kzmemolink"

/* Backends: >=0 SD handle, -1 directory, -2 pscsi.ini, -3 remote,
 * -4 scsi.ini, -5 log.txt, -6 config.txt, -7 erase_config.txt, -8 erase_all.txt,
 * -9 README.txt, -10 index.html.
 */
typedef struct {
  char name[11];
  uint8_t lowercase;
  uint32_t first, clusters, size;
  int16_t parent, backend;
} ml_node;

typedef struct {
  ml_node nodes[ML_NODE_MAX];
  unsigned count;
  uint32_t next_cluster;
  char ini[ML_GENERATED_PSCSI_INI_MAX];
  size_t ini_size;
  char scsi_ini[ML_GENERATED_SCSI_INI_MAX];
  size_t scsi_ini_size;
#ifndef MEMOLINK_NO_SD
  char paths[7][ML_PATH_MAX];
  bool assigned[7];
#endif
  bool remote_enabled;
  char error[128];
  int config_node;
  uint32_t config_size;
} ml_volume;

typedef int (*ml_open_fn)(void *ctx, const char *path, uint32_t *size);

typedef int (*ml_io_fn)(void *ctx, int backend, uint32_t sector, uint8_t *data,
                        bool write);

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* A NULL scsi input uses the pseudo-SCSI assignments. open returns -2 only
 * for a missing file, and -1 for other failures.
 */
bool ml_volume_init_pair_config_remote_id(ml_volume *v, const char *ini, size_t length,
                                          const char *scsi_ini, size_t scsi_length,
                                          ml_open_fn open, void *ctx,
                                          uint32_t config_size, unsigned remote_id);
bool ml_volume_init_config_remote_id(ml_volume *v, const char *ini, size_t length,
                                     ml_open_fn open, void *ctx,
                                     uint32_t config_size, unsigned remote_id);
bool ml_volume_init_config(ml_volume *v, const char *ini, size_t length,
                           ml_open_fn open, void *ctx, uint32_t config_size);
bool ml_volume_init_pair_remote_id(ml_volume *v, const char *ini, size_t length,
                                   const char *scsi_ini, size_t scsi_length,
                                   ml_open_fn open, void *ctx, unsigned remote_id);
bool ml_volume_init_remote_id(ml_volume *v, const char *ini, size_t length,
                              ml_open_fn open, void *ctx, unsigned remote_id);
bool ml_volume_init_pair(ml_volume *v, const char *ini, size_t length,
                         const char *scsi_ini, size_t scsi_length,
                         ml_open_fn open, void *ctx);

/* Adds a file backed by an SD handle to the X68000Z directory. */
bool ml_volume_add_x68000z_file(ml_volume *v, const char name[11],
                                uint8_t lowercase, int handle, uint32_t size);

bool ml_volume_init(ml_volume *v, const char *ini, size_t length,
                    ml_open_fn open, void *ctx);

int ml_volume_read(ml_volume *v, uint32_t lba, uint8_t data[512], ml_io_fn io,
                   void *ctx);

int ml_volume_write(ml_volume *v, uint32_t lba, uint8_t data[512], ml_io_fn io,
                    void *ctx);

#endif
