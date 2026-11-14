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
#include "zusbcomm.h"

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

struct vdbuf vdbuf_read;
struct vdbuf vdbuf_write;

int seqtim = 0;
uint32_t rseq = 1;     // response sequence number
uint8_t services = 1;  // available services (bit n = service n), only service 0 until GETINFO

static int scsi_service(int service, void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  struct vdbuf_header *h;

  int wcnt = (wsize - 1) / (512 - 16);
  int rcnt = (rsize - 1) / (512 - 16);

  /* 応答の識別子 (シーケンス番号から決まる) をヘッダで Pico に知らせる */
  uint32_t seq = rseq;

  h = &vdbuf_write.header;
  h->signature = VD_SIGNATURE;
  h->session = seqtim;
  h->rlba = VD_RLBA_ID(seq);
  h->maxpage = wcnt;
  h->service = service;
  h->reserved = 0;
  for (int i = 0; i <= wcnt; i++) {
    h->page = i;
    int s = wsize > (512 - 16) ? 512 - 16 : wsize;
    memcpy(vdbuf_write.buf, wbuf, s);
    wsize -= s;
    wbuf += s;
    _iocs_s_writeext(0x20, 1, scsiid, 1, &vdbuf_write);
    for (int i = 0; i < 128; i++) {
      DPRINTF1("%02x ", ((uint8_t *)&vdbuf_write)[i]);
      if ((i % 16) == 15)
        DPRINTF1("\r\n");
    }
  }

  /* 要求は再送しない。応答は一致するまでシーケンス番号を進めて LBA を変え、読み直す */
  h = &vdbuf_read.header;
  for (int i = 0; i <= rcnt; i++) {
    while (1) {
      uint32_t sect = VD_RLBA_LBA(seq) + i;
      DPRINTF1("sect=0x%x\r\n", sect);
      _iocs_s_readext(sect, 1, scsiid, 1, &vdbuf_read);
      for (int i = 0; i < 64; i++) {
        DPRINTF1("%02x ", ((uint8_t *)&vdbuf_read)[i]);
        if ((i % 16) == 15)
          DPRINTF1("\r\n");
      }
      if (memcmp(&vdbuf_read, &vdbuf_write, 12) == 0 && vdbuf_read.header.page == i)
        break;
      seq++;
    }
    int s = rsize > (512 - 16) ? 512 - 16 : rsize;
    memcpy(rbuf, vdbuf_read.buf, s);
    rcnt = h->maxpage;
    rsize -= s;
    rbuf += s;
  }

  /* 次の要求は、最後に読んだ LBA の次の領域 (LBA が減る向き) から始める */
  rseq = seq + 1;
  return 0;
}

/* 通信路は com_init で一度だけ選ぶ (ZUSB があれば ZUSB、なければ SCSI) */
static int use_zusb;

int com_service(int service, void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  /* Pico が持たないサービスは呼び出さない */
  if (service < 0 || service >= VD_SERVICE_MAX || !(services & (1 << service))) {
    return _DOSE_ILGFNC;
  }

  if (use_zusb) {
    return zusbcomm_service(service, wbuf, wsize, rbuf, rsize);
  }
  return scsi_service(service, wbuf, wsize, rbuf, rsize);
}

/* リモートドライブ (service 1) 用。remotedrv.c から呼ばれる */
void com_cmdres(void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
  com_service(VD_SERVICE_REMOTE, wbuf, wsize, rbuf, rsize);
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

int com_init(struct dos_req_header *req)
{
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

  int unit = 0;

  volatile uint8_t *scsidrvflg = (volatile uint8_t *)0x000cec;
  *scsidrvflg |= (1 << scsiid);

  seqtim = _iocs_bindateget();
  seqtim ^= _iocs_timeget() << 8;
  struct iocs_time it = _iocs_ontime();
  seqtim ^= it.sec;
  if (seqtim == 0) {
    seqtim = 1;
  }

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

  {
    struct cmd_getinfo cmd;
    struct res_getinfo res;
    cmd.command = CMD_GETINFO;

    /* ZUSB 経由で GETINFO できなければ ZUSB は使わず SCSI に戻す */
    if (zusbcomm_connect() == 0) {
      memset(&res, 0, sizeof(res));
      use_zusb = (zusbcomm_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res)) == 0 &&
                  (res.services & (1 << VD_SERVICE_SYSTEM)));
      if (!use_zusb) {
        zusbcomm_disconnect();
      }
    }
    if (!use_zusb) {
      scsi_service(VD_SERVICE_SYSTEM, &cmd, sizeof(cmd), &res, sizeof(res));
    }
    services = res.services | (1 << VD_SERVICE_SYSTEM);
    if (res.year > 0) {
      *(volatile uint8_t *)0xe8e000 = 'T';
      *(volatile uint8_t *)0xe8e000 = 'W';
      *(volatile uint8_t *)0xe8e000 = 0;    // disable RTC auto adjust
      _iocs_timeset(_iocs_timebcd((res.hour << 16) | (res.min << 8) | res.sec));
      _iocs_bindateset(_iocs_bindatebcd((res.year << 16) | (res.mon << 8) | res.day));
    }
    unit = res.unit;
  }
  if (services & (1 << VD_SERVICE_REMOTE)) {
    struct cmd_init cmd;
    struct res_init res;
    cmd.command = 0x00; /* init */
    com_cmdres(&cmd, sizeof(cmd), &res, sizeof(res));
  } else {
    unit = 0;           /* リモートドライブサービスがない */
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

  return unit;
}
