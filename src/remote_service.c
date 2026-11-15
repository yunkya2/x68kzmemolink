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

#include <stddef.h>
#include <string.h>

#include "config.h"
#include "x68kremote.h"
#include "remote_disk.h"
#include "tools_drive.h"

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/* The request comes from the X68k over the SCSI channel and is not trusted.
 * remote_serv() reads the command structure and the lengths in it without any
 * checks, so a short or malformed request would make it read beyond the
 * received data or overflow its buffers. Reject such requests here.
 */
static bool request_valid(uint8_t *in, size_t length)
{
  unsigned op = in[0] & 31;
  size_t need = 0;

  switch (op) {
  case 0:
    need = sizeof(struct cmd_init);
    break;
  case 1:
  case 2:
  case 3:
  case 5:
    need = sizeof(struct cmd_dirop);
    break;
  case 4:
    need = sizeof(struct cmd_rename);
    break;
  case 6:
    need = sizeof(struct cmd_chmod);
    break;
  case 7:
    need = sizeof(struct cmd_files);
    break;
  case 8:
    need = sizeof(struct cmd_nfiles);
    break;
  case 9:
    need = sizeof(struct cmd_create);
    break;
  case 10:
    need = sizeof(struct cmd_open);
    break;
  case 11:
    need = sizeof(struct cmd_close);
    break;
  case 12:
    need = sizeof(struct cmd_read);
    break;
  case 13:
    need = offsetof(struct cmd_write, data);
    break;
  case 15:
    need = sizeof(struct cmd_filedate);
    break;
  case 16:
    need = sizeof(struct cmd_dskfre);
    break;
  default:
    return false;
  }

  if (length < need) {
    return false;
  }

  if (op == 7 && ((struct cmd_files *)in)->num > CONFIG_NFILEINFO) {
    return false;
  }
  if (op == 8 && ((struct cmd_nfiles *)in)->num > CONFIG_NFILEINFO) {
    return false;
  }

  if (op == 12 || op == 13) {
    const uint8_t *p = in + offsetof(struct cmd_read, len);
    unsigned n = (unsigned)p[0] << 8 | p[1];
    if (n > CONFIG_DATASIZE || (op == 13 && need + n > length)) {
      return false;
    }
  }

  return true;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int ml_remote_error_response(uint8_t command, uint8_t *out, int8_t error)
{
  unsigned op = command & 31;

  memset(out, 0, 16);
  if (op == 12 || op == 13) {
    out[0] = 0xff;
    out[1] = (uint8_t)error;
    return 2;
  }

  if (op == 16) {
    memset(out, 0xff, 4);
    out[3] = (uint8_t)error;
    return sizeof(struct res_dskfre);
  }

  if (op == 15) {
    memset(out, 0xff, 4);
    return 4;
  }

  out[0] = (uint8_t)error;
  return op == 10 ? sizeof(struct res_open) : (op == 7 || op == 8 ? 2 : 1);
}

int ml_remote_drive_service(uint8_t *in, size_t length, uint8_t *out)
{
  if (!length || !request_valid(in, length)) {
    return ml_remote_error_response(length ? in[0] : 0, out, _DOSE_ILGPARM);
  }
  if ((in[0] >> 5) >= ml_remote_units()) {
    return ml_remote_error_response(in[0], out, _DOSE_ILGDRV);
  }
  if (ml_remote_tools_enabled() && (in[0] >> 5) == ml_remote_smb_units()) {
    return ml_tools_drive_service(in, length, out);
  }
  if (!in[0] && ml_remote_tools_enabled()) {
    /* Driver startup initializes unit zero, even when the tools are later. */
    ml_tools_drive_reset();
  }
  return ml_remote_smb_service(in, length, out);
}
