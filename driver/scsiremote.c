/*
 * Copyright (c) 2023 Yuichi Nakamura (@yunkya2)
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

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <setjmp.h>
#include <x68k/dos.h>
#include <x68k/iocs.h>

#include <config.h>
#include <vd_command.h>
#include <vd_scsi.h>
#include <vd_service.h>
#include <x68kremote.h>
#include <remotedrv.h>
#include "../transport/transport.h"

//****************************************************************************
// Global variables
//****************************************************************************

int scsiid;

#ifdef DEBUG
int debuglevel = 0;
#endif

//****************************************************************************
// for debugging
//****************************************************************************

#ifdef DEBUG
char heap[1024];                // temporary heap for debug print
void *_HSTA = heap;
void *_HEND = heap + 1024;
void *_PSP;

void DPRINTF(int level, char *fmt, ...)
{
  char buf[256];
  va_list ap;

  if (debuglevel < level)
    return;

  va_start(ap, fmt);
  vsiprintf(buf, fmt, ap);
  va_end(ap);
  _iocs_b_print(buf);
}

void DNAMEPRINT(void *n, bool full, char *head)
{
  struct dos_namestbuf *b = (struct dos_namestbuf *)n;

  DPRINTF1("%s%c:", head, b->drive + 'A');
  for (int i = 0; i < 65 && b->path[i]; i++) {
      DPRINTF1("%c", (uint8_t)b->path[i] == 9 ? '\\' : (uint8_t)b->path[i]);
  }
  if (full)
    DPRINTF1("%.8s%.10s.%.3s", b->name1, b->name2, b->ext);
}
#endif

//****************************************************************************
// Communication
//****************************************************************************

static struct ml_transport transport;

int com_service(int service, void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  return ml_transport_call(&transport, service, wbuf, wsize, rbuf, rsize);
}

/* リモートドライブ (service 1) 用。remotedrv.c から呼ばれる */
void com_cmdres(void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  if (com_service(VD_SERVICE_REMOTE, wbuf, wsize, rbuf, rsize) < 0) {
    // 各応答形式の符号付きエラー値を -1 にする。
    memset(rbuf, 0xff, rsize);
  }
}

//****************************************************************************
// Utility routine
//****************************************************************************

static int my_atoi(char *p)
{
  int res = 0;
  while (*p >= '0' && *p <= '9') {
    res = res * 10 + *p++ - '0';
  }
  return res;
}

//****************************************************************************
// Device driver interrupt rountine
//****************************************************************************

int com_timeout(struct dos_req_header *req)
{
  return 0x7002;
}

/* SCHDISK uses this error when there are no usable partitions. */
#define SCSI_INIT_ERROR 0x700c

int com_init(struct dos_req_header *req)
{
#ifndef CONFIG_BOOTDRIVER
  if (ml_transport_find_zinetd()) {
    _dos_print("先に zinetd の常駐を解除してください\r\n");
    return -SCSI_INIT_ERROR;
  }
#endif
#ifdef CONFIG_BOOTDRIVER
  _iocs_b_print
#else
  _dos_print
#endif
    ("\r\nX68000 Z Remote Drive Driver (version " GIT_REPO_VERSION ") ID=");

#ifdef CONFIG_BOOTDRIVER
  extern uint8_t scsiidd2;
#else
  int scsiidd2 = 1;
#endif
  scsiid = scsiidd2 - 1;

#ifdef CONFIG_BOOTDRIVER
  _iocs_b_putc
#else
  _dos_putchar
#endif
    ('0' + scsiid);

#ifdef CONFIG_BOOTDRIVER
  _iocs_b_print
#else
  _dos_print
#endif
    ("\r\n");

  struct res_getinfo info;
  if (ml_transport_open(&transport, scsiid, &info) < 0) {
    return -SCSI_INIT_ERROR;
  }

  struct cmd_init cmd = { 0x00 };
  struct res_init res;
  /* Human68k 3.02 builds DPBs even for zero units if ROM driver init succeeds. */
  if (info.unit == 0 ||
      com_service(VD_SERVICE_REMOTE, &cmd, sizeof(cmd), &res, sizeof(res)) < 0) {
    ml_transport_close(&transport);
    return -SCSI_INIT_ERROR;
  }

  volatile uint8_t *scsidrvflg = (volatile uint8_t *)0x000cec;
  *scsidrvflg |= (1 << scsiid);

  if (info.year > 0 && !(info.flags & GETINFO_FLAG_NO_TIMESYNC)) {
    *(volatile uint8_t *)0xe8e000 = 'T';
    *(volatile uint8_t *)0xe8e000 = 'W';
    *(volatile uint8_t *)0xe8e000 = 0;    // disable RTC auto adjust
    _iocs_timeset(_iocs_timebcd((info.hour << 16) | (info.min << 8) | info.sec));
    _iocs_bindateset(_iocs_bindatebcd((info.year << 16) | (info.mon << 8) | info.day));
  }

#ifndef CONFIG_BOOTDRIVER
  char *p = (char *)req->status;
  p += strlen(p) + 1;
  while (*p != '\0') {
    if (*p == '/' || *p =='-') {
      p++;
      switch (*p | 0x20) {
#ifdef DEBUG
      case 'd':         // /D .. デバッグレベル増加
        debuglevel++;
        break;
#endif
      }
    }
    p += strlen(p) + 1;
  }
#endif

#ifndef CONFIG_BOOTDRIVER
  _dos_print("ドライブ");
  _dos_putchar('A' + *(char *)&req->fcb);
  _dos_print(":でSCSIに接続したリモートドライブが利用可能です\r\n");
#endif
  DPRINTF1("Debug level: %d\r\n", debuglevel);

#ifdef CONFIG_BOOTDRIVER
  /* SCSI ROM のデバイスドライバ組み込み処理から渡される値
   *「何番目のパーティションから起動するか」を Human68k のドライバ初期化処理に返す
   * この値に基づいてどのドライブから起動するか (CONFIG.SYSをどのドライブから読むか) が決まる
   */
  extern char _end;
  extern uint8_t bootpart;
  *(char *)&req->fcb = bootpart;
  req->addr = &_end;
#endif

  return info.unit;
}
