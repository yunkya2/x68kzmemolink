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

#ifndef MEMOLINK_STORAGE_H
#define MEMOLINK_STORAGE_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* A remote SCSI write is running on the storage task. */
#define ML_STORAGE_WRITE_PENDING 1

bool ml_storage_start(void);
bool ml_storage_init(void);
bool ml_storage_ready(void);
void ml_storage_poll(void);
int ml_storage_read(uint32_t lba, uint8_t data[512]);
int ml_storage_write(uint32_t lba, uint8_t data[512]);
bool ml_storage_sync(void);
bool ml_storage_remote_write_pending(void);
int ml_storage_remote_write_result(void);
/* Called by the USB task while MSC remote I/O is excluded. */
bool ml_storage_zusb_submit(uint8_t service, uint8_t *request, size_t size,
                            uint8_t *response);
bool ml_storage_zusb_result(int *size);

#endif
