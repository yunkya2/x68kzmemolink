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

#ifndef MEMOLINK_TRANSPORT_H
#define MEMOLINK_TRANSPORT_H

#include <stdbool.h>
#include "vd_command.h"
#include "vd_scsi.h"
#include "vd_service.h"

#define ML_SCSI_AUTO (-1)
#define ML_SCSI_DISABLED (-2)

struct ml_transport {
  enum { ML_TRANSPORT_CLOSED, ML_TRANSPORT_ZUSB, ML_TRANSPORT_SCSI } channel;
  uint8_t services;
  volatile uint8_t busy;
  int scsi_id;
  uint32_t session;
  uint32_t sequence;
  struct vdbuf request;
  struct vdbuf response;
};

int ml_transport_open(struct ml_transport *transport, int scsi_id, struct res_getinfo *info);
void ml_transport_close(struct ml_transport *transport);
int ml_transport_call(struct ml_transport *transport, int service,
                      void *request, size_t request_size, void *response, size_t response_size);
bool ml_transport_try_lock(volatile uint8_t *lock);
void ml_transport_unlock(volatile uint8_t *lock);
/* The predecessor of the named device, or the last device if name is NULL. */
struct dos_devheader *ml_transport_device_before(const char name[8]);
vd_service_func_t ml_transport_find_zremote(void);
vd_service_func_t ml_transport_find_zinetd(void);

#endif
