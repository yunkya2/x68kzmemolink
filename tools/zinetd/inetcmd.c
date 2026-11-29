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
// Macros and definitions
//****************************************************************************

#ifndef SOCK_STREAM_TLS
#define SOCK_STREAM_TLS     (SOCK_STREAM + 8)
#endif

#define NOTUSED             0
#define TYPE_TCP            1
#define TYPE_UDP            2
#define TYPE_RAW            3

#define SOCK_BINARY         0   /* socket in raw (binary) mode */
#define SOCK_ASCII          1   /* socket in cooked (newline mapping) mode */
#define SOCK_QUERY          2   /* Return setting without change */

#define SOCKBASE            128
#define DEFNSOCK            32

#define RECVCHAR_BUFSIZE    128

typedef struct usock
{
    int     refcnt;
    char    noblock;
    char    type;           // 未使用なら0(NOTUSED)
    int     rdysock;
    void    *p;
    char    *name;
    int     namelen;
    char    *peername;
    int     peernamelen;
    char    errcodes[4];    /* Protocol-specific error codes */
    void    *obuf;          /* Output buffer */
    void    *ibuf;          /* Input buffer */
    char    eol[3];         /* Text mode end-of-line sequence, if any */
    int     flag;           /* Mode flags, defined in socket.h */
    int     flush;          /* Character to trigger flush, if any */
    int     event;
} usock;

// 1文字受信用の先読みバッファ (1文字ごとに通信路を往復しないため)
struct rxbuf {
    uint16_t pos;
    uint16_t len;
    uint8_t data[RECVCHAR_BUFSIZE];
};

//****************************************************************************
// Global variables
//****************************************************************************

struct mib_array dummy_mib_array[4] = {
    { NULL, 0, "IP" },
    { NULL, 0, "ICMP" },
    { NULL, 0, "UDP" },
    { NULL, 0, "TCP" }
};

usock usock_array[DEFNSOCK];

//****************************************************************************
// Private data
//****************************************************************************

// do_command() は再入しないので、要求・応答バッファは共用する
static union {
    struct cmd_net_send send;
    struct cmd_net_sendto sendto;
    uint8_t raw[16 + VDNET_DATA_MAX];
} wbuf;

static union {
    struct res_net_recv recv;
    struct res_net_recvfrom recvfrom;
    struct res_net_info info;
    uint8_t raw[16 + VDNET_DATA_MAX];
} rbuf;

static struct rxbuf rxbufs[VDNET_SOCK_MAX];

//****************************************************************************
// Private functions
//****************************************************************************

static int set_errno(int status)
{
    switch (status) {
    case VDNET_EAGAIN:          errno = EAGAIN; break;
    case VDNET_ECLOSED:         errno = EPIPE; break;
    case VDNET_ECONNREFUSED:    errno = ECONNREFUSED; break;
    case VDNET_ETIMEDOUT:       errno = ETIMEDOUT; break;
    case VDNET_EBADF:           errno = EBADF; break;
    case VDNET_ENOMEM:          errno = ENOMEM; break;
    case VDNET_EINVAL:          errno = EINVAL; break;
    case VDNET_ENETDOWN:        errno = ENETDOWN; break;
    case VDNET_ECONNRESET:      errno = ECONNRESET; break;
    case VDNET_EADDRINUSE:      errno = EADDRINUSE; break;
    case VDNET_EISCONN:         errno = EISCONN; break;
    case VDNET_ENOTCONN:        errno = ENOTCONN; break;
    default:                    errno = EIO; break;
    }
    return -1;
}

// 要求を送り、応答の status を返す
static int request(size_t wsize, size_t rsize)
{
    rbuf.raw[0] = (uint8_t)VDNET_EIO;
    int n = zi_call(wbuf.raw, wsize, rbuf.raw, rsize);
    if (n < 0) {
        return VDNET_EIO;
    }
    return (int8_t)rbuf.raw[0];
}

// 待ち合わせ中にCtrl-Cを受け付けるため、キー入力の確認(BREAKチェック付き)を行う
static void check_break(void)
{
    _dos_keysns();
}

static usock *get_usock(int sockfd)
{
    if (sockfd < SOCKBASE || sockfd >= SOCKBASE + VDNET_SOCK_MAX) {
        errno = EBADF;
        return NULL;
    }

    usock *u = &usock_array[sockfd - SOCKBASE];
    if (u->type == NOTUSED) {
        errno = EBADF;
        return NULL;
    }
    return u;
}

static void init_usock(int sock, int type, const usock *parent)
{
    usock *u = &usock_array[sock];

    memset(u, 0, sizeof(usock));
    u->type = type;
    u->refcnt = 1;
    u->noblock = 0;
    u->flush = '\n';
    strcpy(u->eol, parent ? parent->eol : "\r\n");
    u->flag = parent ? parent->flag : SOCK_BINARY;
    rxbufs[sock].pos = rxbufs[sock].len = 0;
}

static void addr_to_vd(struct vdnet_addr *va, const struct sockaddr_in *sin)
{
    // sockaddr_in と vdnet_addr はどちらもネットワークバイトオーダー
    memcpy(va->ip, &sin->sin_addr.s_addr, 4);
    va->port = sin->sin_port;
}

static void addr_from_vd(struct sockaddr *sa, socklen_t *salen, const struct vdnet_addr *va)
{
    if (sa != NULL && salen != NULL && *salen >= sizeof(struct sockaddr_in)) {
        struct sockaddr_in *sin = (struct sockaddr_in *)sa;

        memset(sin, 0, sizeof(*sin));
        sin->sin_family = AF_INET;
        memcpy(&sin->sin_addr.s_addr, va->ip, 4);
        sin->sin_port = va->port;
        *salen = sizeof(struct sockaddr_in);
    }
}

static int sock_addr_command(int sockfd, int command, char *name, int *namelen)
{
    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    if (name == NULL || namelen == NULL || *namelen < (int)sizeof(struct sockaddr_in)) {
        errno = EINVAL;
        return -1;
    }

    struct cmd_net_close *cmd = (struct cmd_net_close *)wbuf.raw;
    cmd->command = command;
    cmd->sock = sockfd - SOCKBASE;
    int st = request(sizeof(*cmd), sizeof(struct res_net_addr));
    if (st < 0) {
        return set_errno(st);
    }

    socklen_t len = *namelen;
    addr_from_vd((struct sockaddr *)name, &len, &((struct res_net_addr *)rbuf.raw)->addr);
    *namelen = len;
    return 0;
}

// 先読みバッファのデータをユーザバッファに移す
static size_t drain_rxbuf(int sock, uint8_t *buf, size_t len)
{
    struct rxbuf *rx = &rxbufs[sock];
    size_t n = rx->len - rx->pos;

    if (n > len) {
        n = len;
    }
    memcpy(buf, &rx->data[rx->pos], n);
    rx->pos += n;
    return n;
}

//****************************************************************************
// Public functions
//****************************************************************************

int do_close_all(void)
{
    int result = 0;

    for (int i = 0; i < VDNET_SOCK_MAX; i++) {
        if (usock_array[i].type != NOTUSED) {
            usock_array[i].refcnt = 1;
            if (do_close(SOCKBASE + i) < 0) {
                result = -1;
            }
        }
    }
    return result;
}

int do_socket(int domain, int type, int protocol)
{
    PRINTF("zinetd: socket(%d, %d, %d)\n", domain, type, protocol);

    int vtype;
    int vproto = VDNET_PROTO_DEFAULT;
    int utype;

    switch (type) {
    case SOCK_STREAM:
        vtype = VDNET_SOCK_STREAM;
        utype = TYPE_TCP;
        break;
    case SOCK_STREAM_TLS:
        vtype = VDNET_SOCK_TLS;
        utype = TYPE_TCP;
        break;
    case SOCK_DGRAM:
        vtype = VDNET_SOCK_DGRAM;
        utype = TYPE_UDP;
        break;
    case SOCK_RAW:
        vtype = VDNET_SOCK_RAW;
        vproto = protocol;
        utype = TYPE_RAW;
        break;
    default:
        errno = EPROTOTYPE;
        return -1;
    }

    struct cmd_net_socket *cmd = (struct cmd_net_socket *)wbuf.raw;
    cmd->command = VDNET_CMD_SOCKET;
    cmd->type = vtype;
    cmd->protocol = vproto;
    cmd->reserved = 0;
    int st = request(sizeof(*cmd), sizeof(struct res_net_socket));
    if (st < 0) {
        return set_errno(st);
    }

    int sock = ((struct res_net_socket *)rbuf.raw)->sock;
    if (sock >= VDNET_SOCK_MAX) {
        errno = EIO;
        return -1;
    }
    init_usock(sock, utype, NULL);
    return SOCKBASE + sock;
}

int do_bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen)
{
    PRINTF("zinetd: bind(%d, %p, %lu)\n", sockfd, addr, addrlen);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    if (addr == NULL || addrlen < sizeof(struct sockaddr_in)) {
        errno = EINVAL;
        return -1;
    }

    struct cmd_net_bind *cmd = (struct cmd_net_bind *)wbuf.raw;
    cmd->command = VDNET_CMD_BIND;
    cmd->sock = sockfd - SOCKBASE;
    addr_to_vd(&cmd->addr, (const struct sockaddr_in *)addr);
    int st = request(sizeof(*cmd), sizeof(struct res_net_addr));
    return st < 0 ? set_errno(st) : 0;
}

int do_listen(int sockfd, int backlog)
{
    PRINTF("zinetd: listen(%d, %d)\n", sockfd, backlog);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    if (u->type != TYPE_TCP) {
        errno = EOPNOTSUPP;
        return -1;
    }

    struct cmd_net_listen *cmd = (struct cmd_net_listen *)wbuf.raw;
    cmd->command = VDNET_CMD_LISTEN;
    cmd->sock = sockfd - SOCKBASE;
    cmd->backlog = backlog > 255 ? 255 : (backlog < 0 ? 0 : backlog);
    cmd->reserved = 0;
    int st = request(sizeof(*cmd), sizeof(struct res_net_simple));
    return st < 0 ? set_errno(st) : 0;
}

int do_accept(int sockfd, struct sockaddr *addr, socklen_t *addrlen)
{
    PRINTF("zinetd: accept(%d, %p, %p)\n", sockfd, addr, addrlen);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    if (u->type != TYPE_TCP) {
        errno = EOPNOTSUPP;
        return -1;
    }

    while (1) {
        struct cmd_net_accept *cmd = (struct cmd_net_accept *)wbuf.raw;
        cmd->command = VDNET_CMD_ACCEPT;
        cmd->sock = sockfd - SOCKBASE;
        cmd->wait_ms = VDNET_WAIT_MS_MAX;
        cmd->reserved = 0;
        int st = request(sizeof(*cmd), sizeof(struct res_net_accept));
        if (st == VDNET_EAGAIN) {
            if (u->noblock) {
                errno = EAGAIN;
                return -1;
            }
            check_break();
            continue;
        }
        if (st < 0) {
            return set_errno(st);
        }

        struct res_net_accept *res = (struct res_net_accept *)rbuf.raw;
        if (res->sock >= VDNET_SOCK_MAX) {
            errno = EIO;
            return -1;
        }
        init_usock(res->sock, TYPE_TCP, u);
        addr_from_vd(addr, addrlen, &res->addr);
        return SOCKBASE + res->sock;
    }
}

int do_connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen)
{
    PRINTF("zinetd: connect(%d, %p, %lu)\n", sockfd, addr, addrlen);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    if (addr == NULL || addrlen < sizeof(struct sockaddr_in)) {
        errno = EINVAL;
        return -1;
    }

    while (1) {
        struct cmd_net_connect *cmd = (struct cmd_net_connect *)wbuf.raw;
        cmd->command = VDNET_CMD_CONNECT;
        cmd->sock = sockfd - SOCKBASE;
        addr_to_vd(&cmd->addr, (const struct sockaddr_in *)addr);
        int st = request(sizeof(*cmd), sizeof(struct res_net_simple));
        if (st == VDNET_EAGAIN) {
            // 接続中。もう一度要求すると結果が得られる
            if (u->noblock) {
                errno = EINPROGRESS;
                return -1;
            }
            check_break();
            continue;
        }
        if (st == VDNET_EISCONN && u->type == TYPE_TCP) {
            return 0;
        }
        return st < 0 ? set_errno(st) : 0;
    }
}

ssize_t do_recvfrom(int sockfd, void *buf, size_t len,
                    int flags, struct sockaddr *src_addr, socklen_t *addrlen)
{
    PRINTF("zinetd: recvfrom(%d, %p, %lu, %d, %p, %p)\n", sockfd, buf, len, flags, src_addr, addrlen);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    int sock = sockfd - SOCKBASE;

    if (len == 0) {
        return 0;
    }

    if (u->type == TYPE_TCP && rxbufs[sock].pos < rxbufs[sock].len) {
        return drain_rxbuf(sock, buf, len);
    }

    while (1) {
        struct cmd_net_recv *cmd = (struct cmd_net_recv *)wbuf.raw;
        cmd->command = (u->type == TYPE_TCP) ? VDNET_CMD_RECV : VDNET_CMD_RECVFROM;
        cmd->sock = sock;
        // RAW は IP ヘッダ付きで受信するので、ヘッダ分を含めて受信する
        cmd->maxlen = (u->type == TYPE_RAW || len > VDNET_DATA_MAX) ? VDNET_DATA_MAX : len;
        cmd->wait_ms = VDNET_WAIT_MS_MAX;
        cmd->reserved = 0;
        int st = request(sizeof(*cmd), sizeof(rbuf));
        if (st == VDNET_EAGAIN) {
            if (u->noblock) {
                errno = EAGAIN;
                return -1;
            }
            check_break();
            continue;
        }
        if (st == VDNET_ECLOSED) {
            return 0;       // end of stream
        }
        if (st < 0) {
            return set_errno(st);
        }

        const uint8_t *data;
        size_t n;

        if (u->type == TYPE_TCP) {
            n = rbuf.recv.len;
            data = rbuf.recv.data;
        } else {
            n = rbuf.recvfrom.len;
            data = rbuf.recvfrom.data;
            addr_from_vd(src_addr, addrlen, &rbuf.recvfrom.addr);
            if (src_addr != NULL && u->type == TYPE_RAW) {
                ((struct sockaddr_in *)src_addr)->sin_port = 0;
            }
            if (u->type == TYPE_RAW) {
                // W5500のIPRAWソケットと同様にIPヘッダを除いたデータを返す
                size_t hlen = (data[0] & 0x0f) * 4;
                if (n < hlen) {
                    continue;
                }
                data += hlen;
                n -= hlen;
            }
        }

        if (n > len) {
            n = len;
        }
        memcpy(buf, data, n);
        return n;
    }
}

ssize_t do_sendto(int sockfd, const void *buf, size_t len,
                  int flags, struct sockaddr *dest_addr, socklen_t addrlen)
{
    PRINTF("zinetd: sendto(%d, %p, %lu, %d, %p, %lu)\n", sockfd, buf, len, flags, dest_addr, addrlen);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    int sock = sockfd - SOCKBASE;

    if (u->type == TYPE_TCP) {
        size_t written = 0;

        while (written < len) {
            size_t n = len - written;
            if (n > VDNET_DATA_MAX) {
                n = VDNET_DATA_MAX;
            }

            wbuf.send.command = VDNET_CMD_SEND;
            wbuf.send.sock = sock;
            wbuf.send.len = n;
            memcpy(wbuf.send.data, (const uint8_t *)buf + written, n);
            int st = request(sizeof(struct cmd_net_send) + n, sizeof(struct res_net_send));
            if (st == VDNET_EAGAIN) {
                if (written > 0) {
                    break;
                }
                if (u->noblock) {
                    errno = EAGAIN;
                    return -1;
                }
                check_break();
                continue;
            }
            if (st < 0) {
                if (written > 0) {
                    break;
                }
                return set_errno(st);
            }
            written += ((struct res_net_send *)rbuf.raw)->len;
        }
        return written;
    }

    if (len > VDNET_DATA_MAX) {
        errno = EMSGSIZE;
        return -1;
    }

    int st;
    while (1) {
        if (dest_addr != NULL && addrlen >= sizeof(struct sockaddr_in)) {
            wbuf.sendto.command = VDNET_CMD_SENDTO;
            wbuf.sendto.sock = sock;
            addr_to_vd(&wbuf.sendto.addr, (const struct sockaddr_in *)dest_addr);
            wbuf.sendto.len = len;
            memcpy(wbuf.sendto.data, buf, len);
            st = request(sizeof(struct cmd_net_sendto) + len, sizeof(struct res_net_send));
        } else {
            wbuf.send.command = VDNET_CMD_SEND;
            wbuf.send.sock = sock;
            wbuf.send.len = len;
            memcpy(wbuf.send.data, buf, len);
            st = request(sizeof(struct cmd_net_send) + len, sizeof(struct res_net_send));
        }
        if (st == VDNET_EAGAIN && !u->noblock) {
            check_break();
            continue;
        }
        break;
    }
    return st < 0 ? set_errno(st) : (ssize_t)len;
}

int do_close(int sockfd)
{
    PRINTF("zinetd: close(%d)\n", sockfd);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }

    if (--u->refcnt > 0) {
        return 0;
    }

    struct cmd_net_close *cmd = (struct cmd_net_close *)wbuf.raw;
    cmd->command = VDNET_CMD_CLOSE;
    cmd->sock = sockfd - SOCKBASE;
    int status;
    do {
        cmd->command = VDNET_CMD_CLOSE;
        cmd->sock = sockfd - SOCKBASE;
        status = request(sizeof(*cmd), sizeof(struct res_net_simple));
        if (status == VDNET_EAGAIN) {
            check_break();
        }
    } while (status == VDNET_EAGAIN);
    if (status < 0 && status != VDNET_EBADF) {
        u->refcnt = 1;
        return set_errno(status);
    }

    u->type = NOTUSED;
    rxbufs[sockfd - SOCKBASE].pos = rxbufs[sockfd - SOCKBASE].len = 0;
    return 0;
}

int do_socklen(int sockfd, int mode)
{
    PRINTF("zinetd: socklen(%d, %d)\n", sockfd, mode);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    int sock = sockfd - SOCKBASE;

    switch (mode) {
    case 0:     // get receive data size
        break;
    case 1:     // get send data size (送信データはPico W側が受け付けるので常に0)
        return 0;
    default:
        errno = EINVAL;
        return -1;
    }

    struct cmd_net_sockstate *cmd = (struct cmd_net_sockstate *)wbuf.raw;
    cmd->command = VDNET_CMD_SOCKSTATE;
    cmd->sock = sock;
    int st = request(sizeof(*cmd), sizeof(struct res_net_sockstate));
    if (st < 0) {
        return set_errno(st);
    }

    struct res_net_sockstate *res = (struct res_net_sockstate *)rbuf.raw;
    int len = res->readable;
    if (u->type == TYPE_TCP) {
        len += rxbufs[sock].len - rxbufs[sock].pos;
    }
    if (len == 0 && (res->events & (VDNET_POLLIN | VDNET_POLLERR))) {
        // 受信データの大きさは不明だが読み出せる (UDPや切断)
        len = 1;
    }
    return len;
}

int do_getsockname(int sockfd, char *name, int *namelen)
{
    PRINTF("zinetd: getsockname(%d, %p, %p)\n", sockfd, name, namelen);

    return sock_addr_command(sockfd, VDNET_CMD_GETSOCKNAME, name, namelen);
}

int do_getpeername(int sockfd, char *peer, int *peerlen)
{
    PRINTF("zinetd: getpeername(%d, %p, %p)\n", sockfd, peer, peerlen);

    return sock_addr_command(sockfd, VDNET_CMD_GETPEERNAME, peer, peerlen);
}

int do_sockkick(int sockfd)
{
    PRINTF("zinetd: sockkick(%d)\n", sockfd);

    return get_usock(sockfd) ? 0 : -1;
}

int do_shutdown(int sockfd, int how)
{
    PRINTF("zinetd: shutdown(%d, %d)\n", sockfd, how);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    if (u->type != TYPE_TCP) {
        return 0;
    }

    struct cmd_net_shutdown *cmd = (struct cmd_net_shutdown *)wbuf.raw;
    int status;
    do {
        cmd->command = VDNET_CMD_SHUTDOWN;
        cmd->sock = sockfd - SOCKBASE;
        cmd->how = (how == 0) ? VDNET_SHUT_RD : (how == 1) ? VDNET_SHUT_WR : VDNET_SHUT_RDWR;
        cmd->reserved = 0;
        status = request(sizeof(*cmd), sizeof(struct res_net_simple));
        if (status == VDNET_EAGAIN) {
            check_break();
        }
    } while (status == VDNET_EAGAIN);
    return status < 0 ? set_errno(status) : 0;
}

int do_usesock(int sockfd)
{
    PRINTF("zinetd: usesock(%d)\n", sockfd);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }

    u->refcnt++;
    return 0;
}

int do_rrecvchar(int sockfd)
{
    PRINTF("zinetd: rrecvchar(%d)\n", sockfd);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }
    int sock = sockfd - SOCKBASE;
    struct rxbuf *rx = &rxbufs[sock];

    if (rx->pos >= rx->len) {
        int n = do_recvfrom(sockfd, rx->data, sizeof(rx->data), 0, NULL, NULL);
        if (n <= 0) {
            return -1;
        }
        rx->pos = 0;
        rx->len = n;
    }
    return rx->data[rx->pos++];
}

int do_recvchar(int sockfd)
{
    PRINTF("zinetd: recvchar(%d)\n", sockfd);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }

    if (u->flag == SOCK_BINARY) {
        return do_rrecvchar(sockfd);
    } else {
        int c;
        c = do_rrecvchar(sockfd);
        if (c < 0) {
            return -1;
        } else if (c != u->eol[0]) {
            return c;
        } else if (u->eol[1] == '\0') {
            return '\n';
        }

        c = do_rrecvchar(sockfd);
        if (c < 0) {
            return -1;
        } else if (c != u->eol[1]) {
            return c;
        } else {
            return '\n';
        }
    }
}

int do_recvline(int sockfd, char *buf, size_t len)
{
    PRINTF("zinetd: recvline(%d, %p, %lu)\n", sockfd, buf, len);

    char *p = buf;
    while (len > 0) {
        int c = do_recvchar(sockfd);
        if (c < 0) {
            return -1;
        }
        *p++ = c;
        len--;
        if (c == '\n') {
            break;
        }
    }
    return p - buf;
}

int do_sendline(int sockfd, const char *buf, size_t len)
{
    PRINTF("zinetd: sendline(%d, %p, %lu)\n", sockfd, buf, len);
    errno = ENOSYS;
    return -1;
}

int do_usflush(int sockfd)
{
    PRINTF("zinetd: usflush(%d)\n", sockfd);

    return get_usock(sockfd) ? 0 : -1;
}

int do_seteol(int sockfd, char *seq)
{
    PRINTF("zinetd: seteol(%d, %02x:%02x)\n", sockfd, seq[0], seq[1]);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }

    strncpy(u->eol, seq, 2);
    u->eol[2] = '\0';
    return 0;
}

int do_sockmode(int sockfd, int mode)
{
    PRINTF("zinetd: sockmode(%d, %d)\n", sockfd, mode);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return -1;
    }

    int oldmode = u->flag;
    if (mode == SOCK_BINARY || mode == SOCK_ASCII) {
        u->flag = mode;
    }
    return oldmode;
}

int do_setflush(int sockfd, int chr)
{
    PRINTF("zinetd: setflush(%d, %d)\n", sockfd, chr);

    return get_usock(sockfd) ? 0 : -1;
}

char *do_psocket(long *arg)
{
    PRINTF("zinetd: psocket(%p)\n", arg);
    return "";
}

char *do_sockerr(int sockfd)
{
    PRINTF("zinetd: sockerr(%d)\n", sockfd);

    return get_usock(sockfd) ? "" : NULL;
}

char *do_sockstate(int sockfd)
{
    PRINTF("zinetd: sockstate(%d)\n", sockfd);

    usock *u = get_usock(sockfd);
    if (u == NULL) {
        return NULL;
    }

    if (u->type == TYPE_UDP) {
        return "UDP";
    } else if (u->type == TYPE_RAW) {
        return "IPRAW";
    }

    struct cmd_net_sockstate *cmd = (struct cmd_net_sockstate *)wbuf.raw;
    cmd->command = VDNET_CMD_SOCKSTATE;
    cmd->sock = sockfd - SOCKBASE;
    if (request(sizeof(*cmd), sizeof(struct res_net_sockstate)) < 0) {
        return "";
    }

    switch (((struct res_net_sockstate *)rbuf.raw)->state) {
    case VDNET_STATE_LISTEN:
        return "LISTEN";
    case VDNET_STATE_CONNECTING:
        return "SYN SENT";
    case VDNET_STATE_CONNECTED:
        return "ESTABLISHED";
    default:
        return "CLOSED";
    }
}

// ---------------------------------------------------------------------------

#ifdef __m68k__
int do_command(void)
{
    int cmd;
    long *arg;

    __asm__ volatile (
        "move.l %%d0,%0\n"
        "move.l %%a0,%1\n"
        : "=r" (cmd), "=r" (arg) : : "d0", "a0"
    );

    if (zi_stopping) {
        errno = EBUSY;
        return -1;
    }

    int res = -1;

    switch (cmd) {
    case -1:        // trap番号の取得
        res = trap_number;
        break;

    case _TI_get_version:
        res = ZINETD_VERSION;
        break;

    case _TI_add_arp_table:
        res = do_add_arp_table(arg[0], (char *)arg[1]);
        break;
    case _TI_del_arp_table:
        res = do_del_arp_table((long)arg);
        break;
    case _TI_search_arp_table:
        res = (int)do_search_arp_table((long)arg);
        break;
    case _TI_get_arp_table_top:
        res = (int)do_get_arp_table_top();
        break;
    case _TI_arp_request:
        res = do_arp_request((long)arg);
        break;

    case _TI_get_iface_list:
        res = (int)do_get_iface_list();
        break;
    case _TI_get_new_iface:
        res = (int)do_get_new_iface((const char *)arg);
        break;
    case _TI_link_new_iface:
        res = do_link_new_iface((const struct iface *)arg);
        break;

    case _TI_rt_top:
        res = (int)do_rt_top((struct route **)arg);
        break;
    case _TI_rt_lookup:
        res = (int)do_rt_lookup((long)arg);
        break;
    case _TI_rt_lookupb:
        res = (int)do_rt_lookupb((long)arg[0], (unsigned int)arg[1]);
        break;
    case _TI_rt_drop:
        res = do_rt_drop((long)arg[0], (unsigned int)arg[1]);
        break;
    case _TI_rt_add:
        res = (int)do_rt_add((long)arg[0], (unsigned int)arg[1], (long)arg[2], (struct iface *)arg[3],
                             (long)arg[4], (long)arg[5], (char)arg[6]);
        break;

    case _TI_dns_add:
        res = do_dns_add((long)arg);
        break;
    case _TI_dns_drop:
        res = do_dns_drop((long)arg);
        break;
    case _TI_dns_get:
        res = (int)do_dns_get();
        break;
    case _TI_set_domain_name:
        res = do_set_domain_name((char *)arg);
        break;
    case _TI_get_domain_name:
        res = (int)do_get_domain_name();
        break;
    case _TI_res_query:
        res = do_res_query((char *)arg[0], arg[1], arg[2], (unsigned char *)arg[3], arg[4]);
        break;
    case _TI_res_search:
        res = do_res_search((char *)arg[0], arg[1], arg[2], (unsigned char *)arg[3], arg[4]);
        break;
    case _TI_res_mkquery:
        res = do_res_mkquery(arg[0], (char *)arg[1], arg[2], arg[3],
                             (char *)arg[4], arg[5],
                             (struct rrec *)arg[6],
                             (char *)arg[7], arg[8]);
        break;
    case _TI_res_sendquery:
        res = do_res_send((char *)arg[0], arg[1], (char *)arg[2], arg[3]);
        break;

    case _TI_get_MIB:
        res = (int)&dummy_mib_array;
        break;

    case _TI_socket:
        res = do_socket(arg[0], arg[1], arg[2]);
        break;
    case _TI_bind:
        res = do_bind(arg[0], (const struct sockaddr *)arg[1], arg[2]);
        break;
    case _TI_listen:
        res = do_listen(arg[0], arg[1]);
        break;
    case _TI_accept:
        res = do_accept(arg[0], (struct sockaddr *)arg[1], (socklen_t *)arg[2]);
        break;
    case _TI_connect:
        res = do_connect(arg[0], (const struct sockaddr *)arg[1], arg[2]);
        break;
    case _TI_read_s:
        res = do_recvfrom(arg[0], (void *)arg[1], arg[2], 0, NULL, NULL);
        break;
    case _TI_write_s:
        res = do_sendto(arg[0], (const void *)arg[1], arg[2], 0, NULL, 0);
        break;
    case _TI_recvfrom:
        res = do_recvfrom(arg[0], (void *)arg[1], arg[2],
                          arg[3], (struct sockaddr *)arg[4], (socklen_t *)arg[5]);
        break;
    case _TI_sendto:
        res = do_sendto(arg[0], (const void *)arg[1], arg[2],
                        arg[3], (struct sockaddr *)arg[4], arg[5]);
        break;
    case _TI_close_s:
        res = do_close((int)arg);
        break;
    case _TI_socklen:
        res = do_socklen(arg[0], arg[1]);
        break;
    case _TI_getsockname:
        res = do_getsockname(arg[0], (char *)arg[1], (int *)arg[2]);
        break;
    case _TI_getpeername:
        res = do_getpeername(arg[0], (char *)arg[1], (int *)arg[2]);
        break;
    case _TI_sockkick:
        res = do_sockkick(arg[0]);
        break;
    case _TI_shutdown:
        res = do_shutdown(arg[0], arg[1]);
        break;
    case _TI_usesock:
        res = do_usesock(arg[0]);
        break;
    case _TI_recvline:
        res = do_recvline(arg[0], (char *)arg[1], arg[2]);
        break;
    case _TI_sendline:
        res = do_sendline(arg[0], (const char *)arg[1], arg[2]);
        break;
    case _TI_rrecvchar:
        res = do_rrecvchar(arg[0]);
        break;
    case _TI_recvchar:
        res = do_recvchar(arg[0]);
        break;
    case _TI_usflush:
        res = do_usflush(arg[0]);
        break;
    case _TI_seteol:
        res = do_seteol(arg[0], (char *)arg[1]);
        break;
    case _TI_sockmode:
        res = do_sockmode(arg[0], arg[1]);
        break;
    case _TI_setflush:
        res = do_setflush(arg[0], arg[1]);
        break;
    case _TI_psocket:
        res = (int)do_psocket(arg);
        break;
    case _TI_sockerr:
        res = (int)do_sockerr((int)arg);
        break;
    case _TI_sockstate:
        res = (int)do_sockstate((int)arg);
        break;

    case _TI_sock_top:
        res = (int)&usock_array;
        break;
    case _TI_ntoa_sock:
        res = 0;
        break;

    case _TI_gethostbyname:
        res = (int)do_gethostbyname((const char *)arg);
        break;
    case _TI_gethostbyaddr:
        res = (int)do_gethostbyaddr((const char *)arg[0], arg[1], arg[2]);
        break;
    case _TI_getnetbyname:
        res = (int)do_getnetbyname((const char *)arg);
        break;
    case _TI_getnetbyaddr:
        res = (int)do_getnetbyaddr(arg[0], arg[1]);
        break;
    case _TI_getservbyname:
        res = (int)do_getservbyname((const char *)arg[0], (const char *)arg[1]);
        break;
    case _TI_getservbyport:
        res = (int)do_getservbyport(arg[0], (const char *)arg[1]);
        break;
    case _TI_getprotobyname:
        res = (int)do_getprotobyname((const char *)arg);
        break;
    case _TI_getprotobynumber:
        res = (int)do_getprotobynumber((int)arg);
        break;

    case _TI_rip:
        res = do_rip((int)arg);
        break;

    default:
        break;
    }

    return res;
}

#endif
