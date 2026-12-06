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

#include <x68k/dos.h>
#include <x68k/iocs.h>

#include "zinetd.h"
#include "vd_scsi.h"
#include "vd_service.h"
#include "vd_command.h"
#include "config.h"
#include "../../transport/transport.h"

//****************************************************************************
// Macros and definitions
//****************************************************************************

#include "resident.h"

//****************************************************************************
// Global variables
//****************************************************************************

extern struct dos_devheader devheader;  // Human68kのデバイスヘッダ

static int close_resident(void);

struct zinetd_data zinetd_data = {
    .magic = ZINET_MAGIC,
    .vectno = 0,
    .close_all = close_resident,
};

int trap_number = DEFAULT_TRAP;
char *ifname = DEFAULT_IFNAME;

//****************************************************************************
// Private data
//****************************************************************************

static bool opt_r = false;  // -r option
static vd_service_func_t com_service;
static volatile uint8_t in_service;
volatile bool zi_stopping;
static int scsi_id = ML_SCSI_AUTO;
static struct ml_transport direct_transport;

//****************************************************************************
// Private functions
//****************************************************************************

// TCP/IPスタックが存在するか確認する
static void *find_tcpip(void)
{
    struct dos_psp *psp;
    struct dos_mep *mep;

    psp = _dos_getpdb();
    mep = &((struct dos_mep *)psp)[-1];

    while ((mep = mep->prev_mp)) {
        if (((int)mep->parent_mp & 0xff000000) == 0xff000000) {
            if (memcmp((uint8_t *)((int)mep + 0x100), "TCP/IP", 6) == 0) {
                return mep;  // TCP/IPスタックが存在する
            }
        }
    }
    return NULL;
}

static int get_arg_opt(char **opt, int index, int argc, char **argv)
{
    if (argv[index][2] != '\0') {
        *opt = &argv[index][2];
        return index;
    } else if (index + 1 < argc) {
        *opt = argv[index + 1];
        return index + 1;
    } else {
        return -1;
    }
}

static int parse_cmdline(int argc, char **argv)
{
    char *p;
    int v;

    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' || argv[i][0] == '/') {
            switch (argv[i][1]) {
            case 'r':
                opt_r = true;
                break;
            case 't':
                if ((i = get_arg_opt(&p, i, argc, argv)) < 0) {
                    return -1;
                }
                v = atoi(p);
                if (v > 7) {
                    return -1;
                }
                trap_number = v;
                break;
            case 'i':
                if ((i = get_arg_opt(&p, i, argc, argv)) < 0) {
                    return -1;
                }
                ifname = p;
                break;
            case 's':
                if ((i = get_arg_opt(&p, i, argc, argv)) < 0 ||
                    p[0] < '0' || p[0] > '6' || p[1]) {
                    return -1;
                }
                scsi_id = p[0] - '0';
                break;
            default:
                return -1;
            }
        }
    }
    return 0;
}

static void help(void)
{
    printf(
        "使用法: zinetd [オプション]\n"
        "オプション:\n"
        "  -r                 常駐解除\n"
        "  -t<trap number>    APIのtrap番号 (0～7/-1(none)/-2(auto)) (default: -2)\n"
        "  -i<interface name> ネットワークインターフェース名 (default: en0)\n"
        "  -s<SCSI ID>        直接SCSI接続のID (0～6)\n"
    );
    exit(1);
}

static int direct_service(int service, void *request, size_t request_size,
                          void *response, size_t response_size)
{
    return ml_transport_call(&direct_transport, service, request, request_size,
                             response, response_size);
}

static int resident_service(int service, void *request, size_t request_size,
                            void *response, size_t response_size)
{
    if (service != VD_SERVICE_SYSTEM || !ml_transport_try_lock(&in_service)) {
        return -1;
    }
    int result = zi_stopping ? -1 : direct_service(service, request, request_size,
                                                 response, response_size);
    ml_transport_unlock(&in_service);
    return result;
}

//****************************************************************************
// Public functions
//****************************************************************************

int zi_call(const void *wbuf, size_t wsize, void *rbuf, size_t rsize)
{
    if (!ml_transport_try_lock(&in_service)) {
        return -1;
    }
    int n = com_service(VD_SERVICE_NET, (void *)wbuf, wsize, rbuf, rsize);
    ml_transport_unlock(&in_service);
    return n;
}

static int close_resident(void)
{
    if (!ml_transport_try_lock(&in_service)) {
        return -1;
    }
    zi_stopping = true;
    ml_transport_unlock(&in_service);

    if (do_close_all() < 0) {
        zi_stopping = false;
        return -1;
    }
    ml_transport_close(&direct_transport);
    return 0;
}

int zi_unload(struct dos_devheader *prev)
{
    struct zinetd_data *data = prev->next->data;
    if (!data || data->magic != ZINET_MAGIC || !data->close_all) {
        _dos_print("常駐している zinetd のバージョンが異なります\r\n");
        return 1;
    }

    if (data->close_all() < 0) {
        _dos_print("ソケットを解放できないため常駐解除を中止しました\r\n");
        return 1;
    }

    if (data->vectno != 0) {
        _dos_intvcs(data->vectno, data->oldvect);
    }
    prev->next = prev->next->next;
    _dos_print("zinetd を常駐解除しました\r\n");
    _dos_mfree(data->memblock);
    return 0;
}

static void show_config(void)
{
    const uint8_t *mac = zi_info.mac;
    char buf[32];

    printf("Interface : %s\t\t\tMAC addr: %02x:%02x:%02x:%02x:%02x:%02x\r\n",
           ifname, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    snprintf(buf, sizeof(buf), "IP addr : %u.%u.%u.%u",
             zi_info.ip[0], zi_info.ip[1], zi_info.ip[2], zi_info.ip[3]);
    printf("%-32sNetmask : %u.%u.%u.%u\r\n", buf,
           zi_info.mask[0], zi_info.mask[1], zi_info.mask[2], zi_info.mask[3]);

    snprintf(buf, sizeof(buf), "Gateway : %u.%u.%u.%u",
             zi_info.gateway[0], zi_info.gateway[1], zi_info.gateway[2], zi_info.gateway[3]);
    printf("%-32sDNS     : %u.%u.%u.%u\r\n", buf,
           zi_info.dns[0], zi_info.dns[1], zi_info.dns[2], zi_info.dns[3]);

    const char *domain = do_get_domain_name();
    if (domain[0]) {
        printf("Domain  : %s\r\n", domain);
    }
}

//****************************************************************************
// Program entry
//****************************************************************************

#ifndef GIT_REPO_VERSION
#define GIT_REPO_VERSION "unknown"
#endif

int main(int argc, char **argv)
{
    _dos_print("X68000 Z Remote Drive Network driver version " GIT_REPO_VERSION "\r\n");

    if (parse_cmdline(argc, argv) < 0) {
        help();
    }

    _dos_super(0);

    // 常駐解除処理

    if (opt_r) {
        struct dos_devheader *prev = ml_transport_device_before("/zinet//");
        if (prev == NULL) {
            _dos_print("zinetd は常駐していません\r\n");
            return 0;
        }

        return zi_unload(prev);
    }

    // 常駐処理

    if (ml_transport_device_before("/zinet//") != NULL) {
        _dos_print("既に zinetd が常駐しています\r\n");
        return 0;
    }
    if (find_tcpip() != NULL) {
        _dos_print("既に他のTCP/IPドライバが常駐しています\r\n");
        return 1;
    }

    com_service = ml_transport_find_zremote();
    if (!com_service) {
        struct res_getinfo info;
        int result = ml_transport_open(&direct_transport, scsi_id, &info);
        if (result < 0) {
            _dos_print(result == -2 ? "候補が複数あります。-s でSCSI IDを指定してください\r\n" :
                       "MemoLinkZに接続できません。接続とファームウェアを確認してください\r\n");
            return 1;
        }
        com_service = direct_service;
        zinetd_data.transport_service = resident_service;
    }

    struct cmd_getinfo command = { CMD_GETINFO };
    struct res_getinfo info = {0};
    if (com_service(VD_SERVICE_SYSTEM, &command, sizeof(command), &info, sizeof(info)) < 0 ||
        info.magic != VD_INFO_MAGIC || info.version != PROTO_VERSION ||
        !(info.services & (1 << VD_SERVICE_NET))) {
        ml_transport_close(&direct_transport);
        _dos_print("MemoLinkZのネットワークサービスを利用できません\r\n");
        return 1;
    }

    if (!zi_refresh()) {
        _dos_print(zi_info.status == VDNET_ENETDOWN ?
                   "WiFiが接続されていません\r\n" :
                   "ネットワークの接続状態を取得できません\r\n");
        _dos_print("常駐せずに終了します\r\n");
        ml_transport_close(&direct_transport);
        return 1;
    }

    uint8_t reset = VDNET_CMD_RESET;
    struct res_net_simple reset_result = { .status = VDNET_EIO };
    if (zi_call(&reset, sizeof(reset), &reset_result, sizeof(reset_result)) < 0 ||
        reset_result.status != VDNET_OK) {
        ml_transport_close(&direct_transport);
        _dos_print("ネットワークサービスの初期化に失敗しました\r\n");
        return 1;
    }

    init_etc_files();
    show_config();

    if (trap_number < -1) {    // 未使用のtrap番号を探す
        for (trap_number = 0; trap_number < 8; trap_number++) {
            if ((int)_dos_intvcg(trap_number + 0x20) >= 0x01000000) {
                break;
            }
        }
        if (trap_number >= 8) {
            trap_number = -1;  // trapが空いていないので使用しない
        }
    }
    if (trap_number >= 0) {
        if ((int)_dos_intvcg(trap_number + 0x20) < 0x01000000) {
            _dos_print("指定されたtrap番号は既に使用されています\r\n");
            ml_transport_close(&direct_transport);
            return 1;
        }
        extern int trap_entry(void);
        zinetd_data.vectno = trap_number + 0x20;
        zinetd_data.oldvect = _dos_intvcs(zinetd_data.vectno, trap_entry);
    }
    PRINTF("zinetd: using trap number %d\n", trap_number);

    zinetd_data.memblock = _dos_getpdb();

    struct dos_devheader *last = ml_transport_device_before(NULL);
    last->next = &devheader;

    _dos_print("zinetd が常駐しました\r\n");

    // ヒープ領域の末尾までを常駐して終了する
    // (ヒープの後ろにあるスタック領域は常駐しない)
    extern char *tcpip_magic;
    extern char *_HEND;
    _dos_keeppr((int)_HEND - (int)&tcpip_magic, 0);
}
