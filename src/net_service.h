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

#ifndef MEMOLINK_NET_SERVICE_H
#define MEMOLINK_NET_SERVICE_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stddef.h>

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* A shutdown's completion is published by the control task: -1 is pending,
 * zero is success, and positive values are lwIP errno values.
 */
#define ML_NET_CONTROL_PENDING (-1)
#define ML_NET_CONTROL_IDLE (-2)

bool ml_net_start(void);
void ml_net_maintenance(void);
bool ml_net_defer_close(int fd);
bool ml_net_defer_shutdown(int fd, int how, atomic_int *result);

/* Service 2 (network) handler; see service.h. It hands the request over to
 * a dedicated service task, which owns the socket table.
 */
int ml_net_service(uint8_t *request, size_t length, uint8_t *response);

/* Executes a request. Called by the service task only. Returns the response
 * size.
 */
int ml_net_execute(uint8_t *request, size_t length, uint8_t *response);

/* Requests closing all sockets. They are retired by the service task and
 * closed by the control task, so this can be called from any task without waiting.
 */
void ml_net_reset(void);

#endif
