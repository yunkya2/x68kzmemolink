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

#ifndef _VD_SERVICE_H_
#define _VD_SERVICE_H_

/* Service call interface of the resident driver "\x01ZREMOTE"
 *
 * Two longwords are placed just before the interrupt routine of the device
 * header:
 *
 *   interrupt - 8 : pointer to com_service()
 *   interrupt - 4 : VD_SERVICE_MAGIC
 *
 * An application finds the device header named CONFIG_DEVNAME in the device
 * chain and checks the magic number before the interrupt routine. If it
 * matches, the pointer can be called as an ordinary C function.
 */

#define VD_SERVICE_MAGIC    0x5a535643  // "ZSVC"

#ifndef __ASSEMBLER__

#include <stddef.h>
#include <stdint.h>

/* Returns 0 on success, or a negative value if the service is not available */
typedef int (*vd_service_func_t)(int service, void *wbuf, size_t wsize,
                                  void *rbuf, size_t rsize);

/* Get com_service() from the interrupt routine address of the device header */
static inline vd_service_func_t vd_service_get(void *interrupt)
{
    uint32_t *p = (uint32_t *)interrupt;

    return p[-1] == VD_SERVICE_MAGIC ? (vd_service_func_t)(uintptr_t)p[-2] : NULL;
}

#endif /* __ASSEMBLER__ */

#endif /* _VD_SERVICE_H_ */
