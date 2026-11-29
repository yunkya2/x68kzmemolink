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

#ifndef MEMOLINK_ZUSBCOMM_H
#define MEMOLINK_ZUSBCOMM_H

#include <stddef.h>

/* Connects to the vendor interface of the MemoLink USB device through ZUSB.
 * Returns 0 on success, or < 0 if ZUSB or the device is not available.
 */
#include <stdbool.h>

int zusbcomm_connect_checked(bool (*validate)(void *), void *context);

/* Releases the ZUSB channel taken by zusbcomm_connect */
void zusbcomm_disconnect(void);

/* ZUSB version of com_service(). The response is read up to rsize bytes
 * (a shorter response is allowed). Returns 0 on success, or < 0 on a
 * communication error.
 */
int zusbcomm_service(int service, void *wbuf, size_t wsize,
                     void *rbuf, size_t rsize);

#endif
