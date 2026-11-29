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

#ifndef _VD_NET_H_
#define _VD_NET_H_

#include <stdint.h>

/* Network service (service 2) protocol definition. See
 * docs/network-service-design.md.
 *
 * Every request starts with the command byte and every response starts with
 * an int8_t status. Multi-byte values are big endian. IPv4 only.
 *
 * When the status is negative, only the first two bytes of the response
 * (status and reserved) are valid. Exception: VDNET_CMD_INFO always returns
 * the whole response.
 */

#define VDNET_CMD_INFO          0x01
#define VDNET_CMD_RESET         0x02    // reset network sessions before installing zinetd
#define VDNET_CMD_SOCKET        0x10
#define VDNET_CMD_BIND          0x11
#define VDNET_CMD_LISTEN        0x12
#define VDNET_CMD_ACCEPT        0x13
#define VDNET_CMD_CONNECT       0x14
#define VDNET_CMD_CLOSE         0x15
#define VDNET_CMD_SHUTDOWN      0x16
#define VDNET_CMD_SEND          0x20
#define VDNET_CMD_RECV          0x21
#define VDNET_CMD_SENDTO        0x22
#define VDNET_CMD_RECVFROM      0x23
#define VDNET_CMD_GETSOCKNAME   0x30
#define VDNET_CMD_GETPEERNAME   0x31
#define VDNET_CMD_SOCKOPT       0x32
#define VDNET_CMD_SOCKSTATE     0x33
#define VDNET_CMD_TLSHOST       0x34
#define VDNET_CMD_POLL          0x40
#define VDNET_CMD_RESOLVE       0x50

/* Status. Zero or a positive value is success. */
#define VDNET_OK                0
#define VDNET_EAGAIN            -1      // not done yet: request again
#define VDNET_ECLOSED           -2      // the peer closed the connection
#define VDNET_ECONNREFUSED      -3
#define VDNET_ETIMEDOUT         -4
#define VDNET_EBADF             -5      // invalid socket
#define VDNET_ENOMEM            -6      // no free socket or memory
#define VDNET_EINVAL            -7      // invalid argument or unsupported
#define VDNET_ENETDOWN          -8      // Wi-Fi is not connected
#define VDNET_ECONNRESET        -9
#define VDNET_EADDRINUSE        -10
#define VDNET_EISCONN           -11
#define VDNET_ENOTCONN          -12
#define VDNET_EIO               -13     // any other error
#define VDNET_ENOTFOUND         -14     // host name not found
#define VDNET_ETLS              -15     // TLS handshake or protocol failure

#define VDNET_SOCK_STREAM       1
#define VDNET_SOCK_DGRAM        2
#define VDNET_SOCK_RAW          3       // protocol must be VDNET_PROTO_ICMP
#define VDNET_SOCK_TLS          4       // TLS client over TCP; no BIND / LISTEN / ACCEPT

#define VDNET_PROTO_DEFAULT     0
#define VDNET_PROTO_ICMP        1

#define VDNET_SHUT_RD           0
#define VDNET_SHUT_WR           1
#define VDNET_SHUT_RDWR         2

#define VDNET_OPT_REUSEADDR     1       // value 0 or 1
#define VDNET_OPT_KEEPALIVE     2       // value 0 or 1
#define VDNET_OPT_NODELAY       3       // value 0 or 1 (TCP)
#define VDNET_OPT_BROADCAST     4       // value 0 or 1 (UDP)
#define VDNET_OPT_ERROR         5       // get only: pending error (VDNET_*)

#define VDNET_POLLIN            0x01
#define VDNET_POLLOUT           0x02
#define VDNET_POLLERR           0x04    // error or hang up (output only)

#define VDNET_STATE_CLOSED      0       // free or not connected
#define VDNET_STATE_LISTEN      1
#define VDNET_STATE_CONNECTING  2
#define VDNET_STATE_CONNECTED   3

#define VDNET_SOCK_MAX          16      // protocol limit; INFO reports board limit
#define VDNET_DATA_MAX          4096    // max data of one send / recv
#define VDNET_WAIT_MS_MAX       5       // max wait_ms; larger values are limited
#define VDNET_POLL_MAX          VDNET_SOCK_MAX
#define VDNET_NAME_MAX          64      // host name for RESOLVE, including the NUL
#define VDNET_HOSTNAME_MAX      16

struct vdnet_addr {
    uint8_t ip[4];
    uint16_t port;
};

struct cmd_net_info {
    uint8_t command;
};
struct res_net_info {
    int8_t status;              // VDNET_ENETDOWN if there is no link
    uint8_t link;               // 1 if Wi-Fi is connected and has an address
    uint8_t ip[4];
    uint8_t mask[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    uint8_t mac[6];
    int8_t rssi;                // dBm
    uint8_t socket_limit;        // usable service sockets for this board
    char hostname[VDNET_HOSTNAME_MAX];
};

struct cmd_net_socket {
    uint8_t command;
    uint8_t type;               // VDNET_SOCK_*
    uint8_t protocol;           // VDNET_PROTO_*
    uint8_t reserved;
};
struct res_net_socket {
    int8_t status;
    uint8_t sock;
};

// The port 0 is assigned automatically. The bound address is returned.
struct cmd_net_bind {
    uint8_t command;
    uint8_t sock;
    struct vdnet_addr addr;
};
struct res_net_addr {           // BIND, GETSOCKNAME and GETPEERNAME
    int8_t status;
    uint8_t reserved;
    struct vdnet_addr addr;
};

struct cmd_net_listen {
    uint8_t command;
    uint8_t sock;
    uint8_t backlog;
    uint8_t reserved;
};
struct res_net_simple {         // LISTEN, CONNECT, CLOSE, SHUTDOWN
    int8_t status;
    uint8_t reserved;
};

// Returns VDNET_EAGAIN if no connection has arrived within wait_ms.
struct cmd_net_accept {
    uint8_t command;
    uint8_t sock;
    uint8_t wait_ms;
    uint8_t reserved;
};
struct res_net_accept {
    int8_t status;
    uint8_t sock;               // the new socket
    struct vdnet_addr addr;     // peer
};

// For TCP, returns VDNET_EAGAIN while connecting. Request again to see the
// result. For UDP and RAW it sets the default peer.
struct cmd_net_connect {
    uint8_t command;
    uint8_t sock;
    struct vdnet_addr addr;
};

struct cmd_net_close {          // CLOSE, GETSOCKNAME, GETPEERNAME, SOCKSTATE
    uint8_t command;
    uint8_t sock;
};

struct cmd_net_shutdown {
    uint8_t command;
    uint8_t sock;
    uint8_t how;                // VDNET_SHUT_*
    uint8_t reserved;
};

// Sends the data as far as it is accepted. Returns the length sent.
struct cmd_net_send {
    uint8_t command;
    uint8_t sock;
    uint16_t len;
    uint8_t data[];
};
struct res_net_send {
    int8_t status;
    uint8_t reserved;
    uint16_t len;
};

struct cmd_net_sendto {
    uint8_t command;
    uint8_t sock;
    struct vdnet_addr addr;
    uint16_t len;
    uint8_t data[];
};

// Returns VDNET_EAGAIN if no data has arrived within wait_ms, or
// VDNET_ECLOSED at the end of a TCP stream. The data of a RAW socket
// includes the IP header.
struct cmd_net_recv {           // RECV and RECVFROM
    uint8_t command;
    uint8_t sock;
    uint16_t maxlen;            // up to VDNET_DATA_MAX
    uint8_t wait_ms;
    uint8_t reserved;
};
struct res_net_recv {
    int8_t status;
    uint8_t reserved;
    uint16_t len;
    uint8_t data[];
};
struct res_net_recvfrom {
    int8_t status;
    uint8_t reserved;
    struct vdnet_addr addr;
    uint16_t len;
    uint8_t data[];
};

struct cmd_net_sockopt {
    uint8_t command;
    uint8_t sock;
    uint8_t opt;                // VDNET_OPT_*
    uint8_t set;                // 1 to set, 0 to get
    int32_t value;
};
struct res_net_sockopt {
    int8_t status;
    uint8_t reserved[3];
    int32_t value;
};

struct cmd_net_sockstate {
    uint8_t command;
    uint8_t sock;
};
struct res_net_sockstate {
    int8_t status;
    uint8_t state;              // VDNET_STATE_*
    uint16_t readable;          // bytes that can be read (0 if unknown)
    uint8_t events;             // VDNET_POLLIN / OUT / ERR
    uint8_t reserved;
};

// Sets the server name sent as SNI. Only for a TLS socket before CONNECT.
struct cmd_net_tlshost {
    uint8_t command;
    uint8_t sock;
    char name[VDNET_NAME_MAX];
};

struct vdnet_pollfd {
    uint8_t sock;
    uint8_t events;             // request: VDNET_POLLIN / OUT. response: also ERR
};
struct cmd_net_poll {
    uint8_t command;
    uint8_t n;                  // up to VDNET_POLL_MAX
    uint8_t wait_ms;
    uint8_t reserved;
    struct vdnet_pollfd fd[];
};
struct res_net_poll {           // fd[] has the same order as the request
    int8_t status;
    uint8_t n;
    struct vdnet_pollfd fd[];
};

// Returns VDNET_EAGAIN while the query is running. Request again with the
// same name to see the result.
struct cmd_net_resolve {
    uint8_t command;
    uint8_t reserved;
    char name[VDNET_NAME_MAX];
};
struct res_net_resolve {
    int8_t status;
    uint8_t reserved;
    uint8_t ip[4];
};

#endif  /* _VD_NET_H_ */
