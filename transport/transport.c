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

#include <string.h>
#include <x68k/dos.h>
#include <x68k/iocs.h>

#include "transport.h"
#ifndef BOOTSETTING
#include "zusbcomm.h"
#endif
#include "config.h"
#include "vd_resident.h"

#define PAGE_BYTES (sizeof(((struct vdbuf *)0)->buf))
#define TRANSFER_TIMEOUT_CS 3000
#define CENTISECONDS_PER_DAY 8640000u

bool ml_transport_try_lock(volatile uint8_t *lock)
{
  uint8_t busy;
  __asm__ volatile ("tas %1\n\tsne %0" : "=d"(busy), "+m"(*lock) : : "cc", "memory");
  return !busy;
}

void ml_transport_unlock(volatile uint8_t *lock)
{
  __asm__ volatile ("" : : : "memory");
  *lock = 0;
}

static int scsi_call(struct ml_transport *t, int service, const uint8_t *request,
                     size_t request_size, uint8_t *response, size_t response_size)
{
  struct vdbuf_header *req = &t->request.header;
  struct vdbuf_header *res = &t->response.header;
  unsigned send_pages = (request_size + PAGE_BYTES - 1) / PAGE_BYTES;
  unsigned receive_pages = (response_size + PAGE_BYTES - 1) / PAGE_BYTES;
  uint32_t start = _iocs_ontime().sec;
  uint32_t seq = t->sequence++;

  req->signature = VD_SIGNATURE;
  req->session = t->session;
  req->rlba = VD_RLBA_ID(seq);
  req->service = service;
  req->maxpage = send_pages - 1;
  req->reserved = 0;
  for (unsigned i = 0; i < send_pages; i++) {
    size_t bytes = request_size < PAGE_BYTES ? request_size : PAGE_BYTES;
    req->page = i;
    memcpy(t->request.buf, request, bytes);
    memset(t->request.buf + bytes, 0, PAGE_BYTES - bytes);
    if (_iocs_s_writeext(0x20, 1, t->scsi_id, 1, &t->request) < 0) {
      return -1;
    }
    request += bytes;
    request_size -= bytes;
  }

  memset(response, 0, response_size);
  for (unsigned i = 0; i < receive_pages; i++) {
    while (1) {
      uint32_t elapsed = (_iocs_ontime().sec + CENTISECONDS_PER_DAY - start) %
                         CENTISECONDS_PER_DAY;
      if (elapsed >= TRANSFER_TIMEOUT_CS ||
          _iocs_s_readext(VD_RLBA_LBA(seq) + i, 1, t->scsi_id, 1, &t->response) < 0) {
        return -1;
      }
      if (!memcmp(res, req, 12) && res->page == i && res->service == service) {
        break;
      }
      t->sequence = ++seq + 1;
    }
    size_t bytes = response_size < PAGE_BYTES ? response_size : PAGE_BYTES;
    memcpy(response, t->response.buf, bytes);
    if (res->maxpage <= i) {
      break;
    }
    response += bytes;
    response_size -= bytes;
  }
  return 0;
}

int ml_transport_call(struct ml_transport *t, int service, void *request,
                      size_t request_size, void *response, size_t response_size)
{
  if (t->channel == ML_TRANSPORT_CLOSED || service < 0 || service >= VD_SERVICE_MAX ||
      !(t->services & (1 << service)) || !request_size || !response_size ||
      request_size > VD_RLBA_ALIGN * PAGE_BYTES || response_size > VD_RLBA_ALIGN * PAGE_BYTES) {
    return _DOSE_ILGFNC;
  }
  if (!ml_transport_try_lock(&t->busy)) {
    return -1;
  }
#ifdef BOOTSETTING
  int result = scsi_call(t, service, request, request_size, response, response_size);
#else
  int result = t->channel == ML_TRANSPORT_ZUSB
               ? zusbcomm_service(service, request, request_size, response, response_size)
               : scsi_call(t, service, request, request_size, response, response_size);
#endif
  ml_transport_unlock(&t->busy);
  return result;
}

void ml_transport_close(struct ml_transport *t)
{
#ifndef BOOTSETTING
  if (t->channel == ML_TRANSPORT_ZUSB) {
    zusbcomm_disconnect();
  }
#endif
  t->channel = ML_TRANSPORT_CLOSED;
}

#ifndef BOOTSETTING
static bool probe(void *context)
{
  struct res_getinfo *info = context;
  struct cmd_getinfo command = { CMD_GETINFO };
  memset(info, 0, sizeof(*info));
  return zusbcomm_service(VD_SERVICE_SYSTEM, &command, sizeof(command), info, sizeof(*info)) == 0 &&
         info->magic == VD_INFO_MAGIC && info->version == PROTO_VERSION &&
         (info->services & (1 << VD_SERVICE_SYSTEM));
}
#endif

static bool scsi_signature(struct ml_transport *t, int id)
{
  return _iocs_s_readext(0, 1, id, 1, &t->response) >= 0 &&
         !memcmp(&t->response, "X68SCSI1", 8) &&
         !memcmp((const uint8_t *)&t->response + 16, "X68kZMemoLink001", 16);
}

int ml_transport_open(struct ml_transport *t, int scsi_id, struct res_getinfo *info)
{
  t->services = 1 << VD_SERVICE_SYSTEM;
#ifndef BOOTSETTING
  if (zusbcomm_connect_checked(probe, info) == 0) {
    t->channel = ML_TRANSPORT_ZUSB;
    t->services = info->services;
    return 0;
  }
#endif
  if (scsi_id == ML_SCSI_AUTO) {
    // 通信イメージはSD挿入時ID6、未挿入時ID0に現れる
    scsi_id = scsi_signature(t, 6) ? 6 : (scsi_signature(t, 0) ? 0 : -1);
  }
  if (scsi_id < 0 || scsi_id >= 7 || !scsi_signature(t, scsi_id)) {
    return -1;
  }

  t->channel = ML_TRANSPORT_SCSI;
  t->scsi_id = scsi_id;
  t->session = _iocs_bindateget() ^ _iocs_timeget() ^ _iocs_ontime().sec ^
               (uintptr_t)t;
  if (!t->session) {
    t->session = 1;
  }
  t->sequence = 1;
  struct cmd_getinfo command = { CMD_GETINFO };
  if (ml_transport_call(t, VD_SERVICE_SYSTEM, &command, sizeof(command), info, sizeof(*info)) < 0 ||
      info->magic != VD_INFO_MAGIC || info->version != PROTO_VERSION ||
      !(info->services & (1 << VD_SERVICE_SYSTEM))) {
    ml_transport_close(t);
    return -1;
  }
  t->services = info->services;
  return 0;
}

struct dos_devheader *ml_transport_device_before(const char name[8])
{
  const char *p = *(char **)0x1c20;
  while (memcmp(p, "NUL     ", 8)) {
    p += 2;
  }

  struct dos_devheader *device = (struct dos_devheader *)(p - 14);
  while ((intptr_t)device->next != -1) {
    if (name && !memcmp(device->next->name, name, 8)) {
      return device;
    }
    device = device->next;
  }
  return name ? NULL : device;
}

vd_service_func_t ml_transport_find_zremote(void)
{
  struct dos_devheader *previous = ml_transport_device_before(CONFIG_DEVNAME);
  return previous ? vd_service_get(previous->next->interrupt) : NULL;
}

vd_service_func_t ml_transport_find_zinetd(void)
{
  struct dos_devheader *previous = ml_transport_device_before("/zinet//");
  struct zinetd_data *data = previous ? previous->next->data : NULL;
  return data && data->magic == ZINET_MAGIC ? data->transport_service : NULL;
}
