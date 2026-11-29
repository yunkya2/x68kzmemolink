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

#ifndef _VD_SCSI_H_
#define _VD_SCSI_H_

#include <stdint.h>

/* SCSI transport (virtual disk buffer) definition */

#define VD_SIGNATURE    0x5836385a  // "X68Z"

#define VD_SERVICE_SYSTEM   0       // system (identification, configuration)
#define VD_SERVICE_REMOTE   1       // remote drive
#define VD_SERVICE_NET      2       // network (vd_net.h)
#define VD_SERVICE_MAX      8       // service IDs are 0 to VD_SERVICE_MAX - 1

#define VD_RLBA_WINDOW  0x200000    // number of sectors in the response window
#define VD_RLBA_BASE    0x200000    // first sector of the response window
#define VD_RLBA_ALIGN   32          // rlba is aligned to the max pages

// The driver keeps a sequence number and derives both the response ID (rlba)
// and the LBA to read from it. The ID keeps counting beyond the window, so it
// does not repeat while the LBA wraps around within the window.
#define VD_RLBA_ID(seq)     ((uint32_t)(seq) * VD_RLBA_ALIGN)
#define VD_RLBA_LBA(seq)    (VD_RLBA_BASE + ((0 - VD_RLBA_ID(seq)) & (VD_RLBA_WINDOW - 1)))

struct vdbuf_header {
    uint32_t signature;         // "X68Z" signature
    uint32_t session;           // session ID (random value per driver start)
    uint32_t rlba;              // response ID (sequence number * VD_RLBA_ALIGN)
    uint8_t page;               // page number
    uint8_t maxpage;            // max page
    uint8_t service;            // service type
    uint8_t reserved;           // reserved (0)
};

struct vdbuf {
    struct vdbuf_header header;
    uint8_t buf[512 - sizeof(struct vdbuf_header)];
};

#endif  /* _VD_SCSI_H_ */
