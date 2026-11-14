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

#ifndef MEMOLINK_SERVICE_H
#define MEMOLINK_SERVICE_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdint.h>
#include <stddef.h>

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

/* Service IDs are 0 to ML_SERVICE_MAX - 1 (VD_SERVICE_MAX in vd_scsi.h) */
#define ML_SERVICE_MAX 8

/* Handles a request and returns the response size, or <= 0 on failure */
typedef int (*ml_service_fn)(uint8_t *request, size_t length,
                             uint8_t *response);

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* Registers the system service (ID 0). Call once at startup. */
void ml_service_init(void);

/* Registers a handler at startup; handlers are not added or removed later. */
int ml_service_register(unsigned id, ml_service_fn handler);

/* Bitmap of the registered services (bit n = service n) */
uint8_t ml_service_bitmap(void);

/* Calls the handler of the service; usable as ml_dispatch_fn */
int ml_service_dispatch(uint8_t service, uint8_t *request, size_t length,
                        uint8_t *response);

/* Same as ml_service_dispatch() for a request received through ZUSB. The
 * system service reports the channel in the GETINFO flags.
 */
int ml_service_dispatch_zusb(uint8_t service, uint8_t *request, size_t length,
                             uint8_t *response);

#endif
