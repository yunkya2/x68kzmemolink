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

#include "tcpipdrv.h"
#include "zinetd.h"

//****************************************************************************
// Global variables
//****************************************************************************

struct res_net_info zi_info;

static int iface_dummy(struct iface *i);

static iface zif = {
    .next = NULL,

    .config = (void *)iface_dummy,
    .stop = iface_dummy,
    .update = iface_dummy,
    .send = (void *)iface_dummy,
    .output = (void *)iface_dummy,
    .input = (void *)iface_dummy,
    .fprint = (void *)iface_dummy,
    .sprint = (void *)iface_dummy,
    .fscan = NULL,
    .sscan = NULL,

    .mtu = 1500,
    .arp_type = 0x0806,
    .arp_ip_type = 0x0800,
    .arp_hw_type = 1,
    .hw_addr_len = 6,
    .my_hw_broad_addr = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff },
};

//****************************************************************************
// Private functions
//****************************************************************************

static int iface_dummy(struct iface *i)
{
    return 0;
}

//****************************************************************************
// Public functions
//****************************************************************************

bool zi_refresh(void)
{
    struct cmd_net_info cmd = { VDNET_CMD_INFO };

    memset(&zi_info, 0, sizeof(zi_info));
    if (zi_call(&cmd, sizeof(cmd), &zi_info, sizeof(zi_info)) < 0) {
      zi_info.status = VDNET_EIO;
      zi_info.link = 0;
    }
    return zi_info.link != 0;
}

struct iface *do_get_iface_list(void)
{
    PRINTF("zinetd: do_get_iface_list()\n");

    bool up = zi_refresh();

    zif.name = ifname;
    memcpy(zif.my_hw_addr, zi_info.mac, 6);
    memcpy(&zif.my_ip_addr, zi_info.ip, 4);
    memcpy(&zif.net_mask, zi_info.mask, 4);
    zif.broad_cast = (zif.my_ip_addr & zif.net_mask) | (0xffffffff & ~zif.net_mask);
    zif.flag = up ? (IFACE_UP | IFACE_RUNNING | IFACE_NOTRAIL | IFACE_BROAD) : 0;

    long dns;
    memcpy(&dns, zi_info.dns, 4);
    if (dns != 0) {
        do_dns_add(ntohl(dns));
    }

    return &zif;
}

struct iface *do_get_new_iface(const char *name)
{
    PRINTF("zinetd: do_get_new_iface(%s)\n", name);

    return strcmp(name, ifname) == 0 ? do_get_iface_list() : NULL;
}

int do_link_new_iface(const struct iface *i)
{
    PRINTF("zinetd: do_link_new_iface(%p)\n", i);

    // The address is assigned by DHCP on the Pico W and cannot be changed
    return i == &zif ? 0 : -1;
}
