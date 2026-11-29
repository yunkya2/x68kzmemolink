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

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>

#include <x68k/dos.h>
#include <x68k/iocs.h>

#include "zinetd.h"

//****************************************************************************
// Macros and definitions
//****************************************************************************

//****************************************************************************
// Global variables
//****************************************************************************

static rtable joyrtable;
static struct route defroute;
static int rip_mode;

//****************************************************************************
// Private functions
//****************************************************************************

//****************************************************************************
// Public functions
//****************************************************************************

struct route **do_rt_top(struct route **def)
{
    PRINTF("zinetd: rt_top(%p)\n", def);

    if (def) {
        defroute.iface = do_get_iface_list();
        defroute.gateway = *(long *)zi_info.gateway;
        *def = &defroute;
    }

    return (struct route **)&joyrtable;
}

struct route *do_rt_lookup(long ip)
{
    PRINTF("zinetd: rt_lookup(%08lx)\n", ip);

    do_get_iface_list();
    defroute.gateway = *(long *)zi_info.gateway;

    return &defroute;
}

struct route *do_rt_lookupb(long ip, unsigned int bits)
{
    PRINTF("zinetd: rt_lookupb(%08lx/%u)\n", ip, bits);

    do_get_iface_list();
    defroute.gateway = *(long *)zi_info.gateway;

    return &defroute;
}

int do_rt_drop(long target, unsigned int bits)
{
    PRINTF("zinetd: rt_drop(%08lx/%u)\n", target, bits);

    return 0;
}

struct route *do_rt_add(long ip, unsigned int bits, long gateway, struct iface *i,
                        long metric, long ttl, char private)
{
    PRINTF("zinetd: rt_add(%08lx/%u, %08lx, %p, %ld, %ld, %d)\n",
           ip, bits, gateway, i, metric, ttl, private);

    // The route is managed by the Pico W; the request is accepted but ignored
    return NULL;
}

int do_rip(int mode)
{
    PRINTF("zinetd: rip(%d)\n", mode);

    if (mode == 0 || mode == 1) {
        rip_mode = mode;
    }
    return !rip_mode;
}
