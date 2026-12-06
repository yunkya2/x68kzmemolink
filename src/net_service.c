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

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <errno.h>
#if MEMOLINK_NET_TRACE
#include <stdio.h>
#include "pico/time.h"
#endif
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#include "pico/cyw43_arch.h"
#include "lwip/dns.h"
#include "lwip/netif.h"
#include "lwip/sockets.h"
#include "net_service.h"
#include "net_tls.h"
#include "remote_disk.h"
#include "vd_net.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#if PICO_RP2350
#define NET_SOCK_LIMIT VDNET_SOCK_MAX
#else
#define NET_SOCK_LIMIT 8
#endif

_Static_assert(VDNET_DATA_MAX + sizeof(struct cmd_net_sendto) <= ML_PAGE_DATA * ML_REMOTE_PAGES,
               "Network payload exceeds the transport buffers");
_Static_assert(NET_SOCK_LIMIT <= VDNET_SOCK_MAX, "Socket table exceeds protocol limit");

#define BE16(v) __builtin_bswap16(v)
#define BE32(v) __builtin_bswap32(v)

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct net_sock {
  int fd;
  bool used;
  uint8_t type;       /* VDNET_SOCK_* */
  uint8_t state;      /* VDNET_STATE_* */
  bool retiring;
  int8_t connect_status;
  bool tcp_up;        /* TLS: TCP is connected and the handshake is running */
  struct net_tls *tls;
  char host[VDNET_NAME_MAX];  /* TLS: server name for SNI */
#if MEMOLINK_NET_TRACE
  bool dns_trace;
#endif
  int shutdown_how;
  atomic_int shutdown_result;
};

enum dns_state { DNS_NONE, DNS_PENDING, DNS_DONE, DNS_FAILED };

/****************************************************************************
 * Private Data
 ****************************************************************************/

static struct net_sock g_socks[NET_SOCK_LIMIT];
static atomic_bool g_reset_pending;

/* The result of the latest name resolution. A query that is still running
 * when another name is requested is dropped.
 */
static struct {
  char name[VDNET_NAME_MAX];
  volatile enum dns_state state;
  ip_addr_t ip;
} g_dns;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

#if MEMOLINK_NET_TRACE
static void trace_packet(const char *operation, struct net_sock *sock,
                         const struct vdnet_addr *addr, const uint8_t *data,
                         unsigned count, int result)
{
  printf("NET %s t=%lu fd=%d type=%u addr=%u.%u.%u.%u port=%u bytes=%u result=%d hdr=",
         operation, (unsigned long)to_ms_since_boot(get_absolute_time()), sock->fd, sock->type,
         addr->ip[0], addr->ip[1], addr->ip[2], addr->ip[3], BE16(addr->port), count, result);
  for (unsigned i = 0; i < count && i < 12; i++) {
    printf("%02x", data[i]);
  }
  puts("");
}
#endif

static int8_t map_errno(int err)
{
  switch (err) {
  case EAGAIN:
  case EINPROGRESS:
  case EALREADY:
    return VDNET_EAGAIN;
  case ECONNREFUSED:
    return VDNET_ECONNREFUSED;
  case ETIMEDOUT:
    return VDNET_ETIMEDOUT;
  case EBADF:
    return VDNET_EBADF;
  case ENOMEM:
  case ENOBUFS:
  case EMFILE:
    return VDNET_ENOMEM;
  case EINVAL:
  case EAFNOSUPPORT:
  case EPROTONOSUPPORT:
  case EOPNOTSUPP:
  case ENOPROTOOPT:
    return VDNET_EINVAL;
  case ENETDOWN:
  case ENETUNREACH:
  case EHOSTUNREACH:
    return VDNET_ENETDOWN;
  case ECONNRESET:
  case ECONNABORTED:
    return VDNET_ECONNRESET;
  case EADDRINUSE:
    return VDNET_EADDRINUSE;
  case EISCONN:
    return VDNET_EISCONN;
  case ENOTCONN:
    return VDNET_ENOTCONN;
  default:
    return VDNET_EIO;
  }
}

static int8_t map_tls(int result)
{
  switch (result) {
  case NET_TLS_OK:
    return VDNET_OK;
  case NET_TLS_WANT_IO:
    return VDNET_EAGAIN;
  case NET_TLS_CLOSED:
    return VDNET_ECLOSED;
  case NET_TLS_NOMEM:
    return VDNET_ENOMEM;
  default:
    return VDNET_ETLS;
  }
}

static bool is_tls(const struct net_sock *s)
{
  return s->type == VDNET_SOCK_TLS;
}

static bool link_up(void)
{
  return ml_network_wifi_initialized() &&
         cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_UP;
}

static int error_response(uint8_t *out, int8_t status)
{
  out[0] = (uint8_t)status;
  out[1] = 0;
  return 2;
}

static struct net_sock *get_sock(unsigned index)
{
  if (index >= NET_SOCK_LIMIT || !g_socks[index].used || g_socks[index].retiring) {
    return NULL;
  }
  return &g_socks[index];
}

static struct net_sock *alloc_sock(void)
{
  for (unsigned i = 0; i < NET_SOCK_LIMIT; i++) {
    if (!g_socks[i].used) {
      return &g_socks[i];
    }
  }
  return NULL;
}

static void free_sock(struct net_sock *s)
{
  net_tls_close(s->tls);
  s->tls = NULL;
  s->retiring = true;
  if (atomic_load_explicit(&s->shutdown_result, memory_order_acquire) != ML_NET_CONTROL_PENDING &&
      ml_net_defer_close(s->fd)) {
    memset(s, 0, sizeof(*s));
  }
}

static void init_sock(struct net_sock *s, int fd, uint8_t type, uint8_t state)
{
  lwip_fcntl(fd, F_SETFL, O_NONBLOCK);
  s->fd = fd;
  s->used = true;
  s->type = type;
  s->state = state;
  s->connect_status = VDNET_OK;
  s->shutdown_how = -1;
  atomic_init(&s->shutdown_result, ML_NET_CONTROL_IDLE);
}

static void reset_all(void)
{
  for (unsigned i = 0; i < NET_SOCK_LIMIT; i++) {
    if (g_socks[i].used) {
      free_sock(&g_socks[i]);
    }
  }
  g_dns.state = DNS_NONE;
}

static unsigned limit_wait(uint8_t wait_ms)
{
  return wait_ms > VDNET_WAIT_MS_MAX ? VDNET_WAIT_MS_MAX : wait_ms;
}

/* Waits until the socket gets an event of poll(), up to wait_ms. */
static short wait_event(int fd, short events, unsigned wait_ms)
{
  struct pollfd pfd = {fd, events, 0};

  if (lwip_poll(&pfd, 1, wait_ms) <= 0) {
    return 0;
  }
  return pfd.revents;
}

static void to_sockaddr(const struct vdnet_addr *a, struct sockaddr_in *sa)
{
  memset(sa, 0, sizeof(*sa));
  sa->sin_len = sizeof(*sa);
  sa->sin_family = AF_INET;
  sa->sin_port = a->port;                 /* both are in network order */
  memcpy(&sa->sin_addr.s_addr, a->ip, 4);
}

static void from_sockaddr(const struct sockaddr_in *sa, struct vdnet_addr *a)
{
  a->port = sa->sin_port;
  memcpy(a->ip, &sa->sin_addr.s_addr, 4);
}

static int do_info(uint8_t *out)
{
  struct res_net_info *r = (struct res_net_info *)out;
  struct netif *netif;
  int32_t rssi;

  memset(r, 0, sizeof(*r));
  r->socket_limit = NET_SOCK_LIMIT;
  if (!ml_network_wifi_initialized()) {
    r->status = VDNET_ENETDOWN;
    return sizeof(*r);
  }

  cyw43_arch_lwip_begin();
  netif = netif_default;
  if (link_up() && netif) {
    const ip_addr_t *dns = dns_getserver(0);
    const char *name = netif_get_hostname(netif);

    r->link = 1;
    memcpy(r->ip, netif_ip4_addr(netif), 4);
    memcpy(r->mask, netif_ip4_netmask(netif), 4);
    memcpy(r->gateway, netif_ip4_gw(netif), 4);
    if (dns) {
      memcpy(r->dns, &ip_2_ip4(dns)->addr, 4);
    }
    memcpy(r->mac, netif->hwaddr, sizeof(r->mac));
    if (name) {
      strncpy(r->hostname, name, sizeof(r->hostname) - 1);
    }
  }
  cyw43_arch_lwip_end();

  if (!r->link) {
    r->status = VDNET_ENETDOWN;
    return sizeof(*r);
  }

#if MEMOLINK_NET_TRACE
  printf("NET info t=%lu dns=%u.%u.%u.%u ip=%u.%u.%u.%u\n",
         (unsigned long)to_ms_since_boot(get_absolute_time()),
         r->dns[0], r->dns[1], r->dns[2], r->dns[3],
         r->ip[0], r->ip[1], r->ip[2], r->ip[3]);
#endif
  if (cyw43_wifi_get_rssi(&cyw43_state, &rssi) == 0) {
    r->rssi = rssi;
  }
  return sizeof(*r);
}

static int do_socket(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_socket *c = (struct cmd_net_socket *)in;
  struct res_net_socket *r = (struct res_net_socket *)out;
  struct net_sock *s;
  int type;
  int protocol = 0;
  int fd;

  if (length < sizeof(*c)) {
    return error_response(out, VDNET_EINVAL);
  }

  switch (c->type) {
#ifndef MEMOLINK_NO_TLS
  case VDNET_SOCK_TLS:
#endif
  case VDNET_SOCK_STREAM:
    type = SOCK_STREAM;
    break;
  case VDNET_SOCK_DGRAM:
    type = SOCK_DGRAM;
    break;
  case VDNET_SOCK_RAW:
    if (c->protocol != VDNET_PROTO_ICMP) {
      return error_response(out, VDNET_EINVAL);
    }
    type = SOCK_RAW;
    protocol = IPPROTO_ICMP;
    break;
  default:
    return error_response(out, VDNET_EINVAL);
  }

  s = alloc_sock();
  if (!s) {
    return error_response(out, VDNET_ENOMEM);
  }

  fd = lwip_socket(AF_INET, type, protocol);
  if (fd < 0) {
    return error_response(out, map_errno(errno));
  }

  init_sock(s, fd, c->type, VDNET_STATE_CLOSED);
  r->status = VDNET_OK;
  r->sock = s - g_socks;
  return sizeof(*r);
}

static int addr_response(struct net_sock *s, uint8_t *out, bool peer)
{
  struct res_net_addr *r = (struct res_net_addr *)out;
  struct sockaddr_in sa;
  socklen_t len = sizeof(sa);
  int ret;

  ret = peer ? lwip_getpeername(s->fd, (struct sockaddr *)&sa, &len)
             : lwip_getsockname(s->fd, (struct sockaddr *)&sa, &len);
  if (ret < 0) {
    return error_response(out, map_errno(errno));
  }

  r->status = VDNET_OK;
  r->reserved = 0;
  from_sockaddr(&sa, &r->addr);
  return sizeof(*r);
}

static int do_bind(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_bind *c = (struct cmd_net_bind *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  struct sockaddr_in sa;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }

  to_sockaddr(&c->addr, &sa);
  if (lwip_bind(s->fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
    return error_response(out, map_errno(errno));
  }
  return addr_response(s, out, false);
}

static int do_listen(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_listen *c = (struct cmd_net_listen *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }
  if (s->type != VDNET_SOCK_STREAM) {
    return error_response(out, VDNET_EINVAL);
  }
  if (lwip_listen(s->fd, c->backlog ? c->backlog : 1) < 0) {
    return error_response(out, map_errno(errno));
  }

  s->state = VDNET_STATE_LISTEN;
  return error_response(out, VDNET_OK);
}

static int do_accept(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_accept *c = (struct cmd_net_accept *)in;
  struct res_net_accept *r = (struct res_net_accept *)out;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  struct net_sock *n;
  struct sockaddr_in sa;
  socklen_t len = sizeof(sa);
  int fd;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }
  if (s->state != VDNET_STATE_LISTEN) {
    return error_response(out, VDNET_EINVAL);
  }

  n = alloc_sock();
  if (!n) {
    return error_response(out, VDNET_ENOMEM);
  }

  if (!wait_event(s->fd, POLLIN, limit_wait(c->wait_ms))) {
    return error_response(out, VDNET_EAGAIN);
  }

  fd = lwip_accept(s->fd, (struct sockaddr *)&sa, &len);
  if (fd < 0) {
    return error_response(out, map_errno(errno));
  }

  init_sock(n, fd, VDNET_SOCK_STREAM, VDNET_STATE_CONNECTED);
  r->status = VDNET_OK;
  r->sock = n - g_socks;
  from_sockaddr(&sa, &r->addr);
  return sizeof(*r);
}

static int update_connect(struct net_sock *s)
{
  int err = 0;
  socklen_t len = sizeof(err);
  int status;

  if (s->state != VDNET_STATE_CONNECTING) {
    return s->connect_status;
  }

  if (!s->tcp_up) {
    if (!wait_event(s->fd, POLLOUT | POLLERR | POLLHUP, 0)) {
      return VDNET_EAGAIN;
    }
    if (lwip_getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0) {
      return map_errno(errno);
    }
#if MEMOLINK_NET_TRACE
    printf("NET connect done t=%lu fd=%d error=%d\n",
           (unsigned long)to_ms_since_boot(get_absolute_time()), s->fd, err);
#endif
    status = err ? map_errno(err) : VDNET_OK;
    if (status == VDNET_OK && is_tls(s)) {
      s->tcp_up = true;
    }
  } else {
    status = VDNET_OK;
  }

  /* The connection of a TLS socket is complete after the handshake */
  if (status == VDNET_OK && s->tcp_up) {
    status = map_tls(net_tls_handshake(s->tls));
    if (status == VDNET_ECLOSED) {
      status = VDNET_ETLS;
    }
    if (status == VDNET_EAGAIN) {
      return status;
    }
  }

  if (status != VDNET_EAGAIN) {
    if (status != VDNET_OK) {
      net_tls_close(s->tls);
      s->tls = NULL;
      s->tcp_up = false;
    }
    s->connect_status = status;
    s->state = status == VDNET_OK ? VDNET_STATE_CONNECTED : VDNET_STATE_CLOSED;
  }
  return status;
}

static int do_connect(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_connect *c = (struct cmd_net_connect *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  struct sockaddr_in sa;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }
  if (s->state == VDNET_STATE_CONNECTING || s->connect_status < 0) {
    return error_response(out, update_connect(s));
  }

  if (s->state != VDNET_STATE_CLOSED) {
    return error_response(out, VDNET_EISCONN);
  }

  if (is_tls(s)) {
    /* Reserve the session first so that a shortage is reported before connecting */
    s->tls = net_tls_open(s->fd, s->host);
    if (!s->tls) {
      return error_response(out, VDNET_ENOMEM);
    }
  }

  to_sockaddr(&c->addr, &sa);
  if (lwip_connect(s->fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
    int error = errno;

#if MEMOLINK_NET_TRACE
    printf("NET connect start t=%lu fd=%d addr=%u.%u.%u.%u port=%u error=%d\n",
           (unsigned long)to_ms_since_boot(get_absolute_time()), s->fd,
           c->addr.ip[0], c->addr.ip[1], c->addr.ip[2], c->addr.ip[3], BE16(c->addr.port), error);
#endif
    if (error == EINPROGRESS || error == EALREADY) {
      s->state = VDNET_STATE_CONNECTING;
      return error_response(out, VDNET_EAGAIN);
    }
    net_tls_close(s->tls);
    s->tls = NULL;
    return error_response(out, map_errno(error));
  }

  if (is_tls(s)) {
    s->tcp_up = true;
    s->state = VDNET_STATE_CONNECTING;
    return error_response(out, VDNET_EAGAIN);
  }

  s->state = VDNET_STATE_CONNECTED;
  return error_response(out, VDNET_OK);
}

static int do_tlshost(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_tlshost *c = (struct cmd_net_tlshost *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }
  if (!is_tls(s) || s->state != VDNET_STATE_CLOSED || !memchr(c->name, 0, sizeof(c->name))) {
    return error_response(out, VDNET_EINVAL);
  }

  strcpy(s->host, c->name);
  return error_response(out, VDNET_OK);
}

static int do_close(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_close *c = (struct cmd_net_close *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }

  free_sock(s);
  return error_response(out, VDNET_OK);
}

static int do_shutdown(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_shutdown *c = (struct cmd_net_shutdown *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  static const int how[] = {SHUT_RD, SHUT_WR, SHUT_RDWR};

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }
  if (c->how > VDNET_SHUT_RDWR) {
    return error_response(out, VDNET_EINVAL);
  }
  int result = atomic_load_explicit(&s->shutdown_result, memory_order_acquire);

  if (s->shutdown_how == c->how && result != ML_NET_CONTROL_IDLE) {
    if (result > 0 && map_errno(result) == VDNET_EAGAIN) {
      s->shutdown_how = -1;
      atomic_store_explicit(&s->shutdown_result, ML_NET_CONTROL_IDLE, memory_order_release);
    }
    return error_response(out, result == ML_NET_CONTROL_PENDING ? VDNET_EAGAIN :
                              result ? map_errno(result) : VDNET_OK);
  }
  s->shutdown_how = c->how;
  atomic_store_explicit(&s->shutdown_result, ML_NET_CONTROL_PENDING, memory_order_release);
  if (!ml_net_defer_shutdown(s->fd, how[c->how], &s->shutdown_result)) {
    atomic_store_explicit(&s->shutdown_result, ML_NET_CONTROL_IDLE, memory_order_release);
    s->shutdown_how = -1;
  }
  return error_response(out, VDNET_EAGAIN);
}

static int send_response(uint8_t *out, int sent)
{
  struct res_net_send *r = (struct res_net_send *)out;

  if (sent < 0) {
    return error_response(out, map_errno(errno));
  }

  r->status = VDNET_OK;
  r->reserved = 0;
  r->len = BE16(sent);
  return sizeof(*r);
}

static int do_send(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_send *c = (struct cmd_net_send *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  unsigned len;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }

  len = BE16(c->len);
  if (len > VDNET_DATA_MAX || sizeof(*c) + len > length) {
    return error_response(out, VDNET_EINVAL);
  }

  if (is_tls(s)) {
    int n;

    if (s->state != VDNET_STATE_CONNECTED) {
      return error_response(out, VDNET_ENOTCONN);
    }
    n = net_tls_write(s->tls, c->data, len);
    if (n < 0) {
      return error_response(out, n == NET_TLS_CLOSED ? VDNET_ECONNRESET : map_tls(n));
    }
    errno = 0;
    return send_response(out, n);
  }

  return send_response(out, lwip_send(s->fd, c->data, len, MSG_DONTWAIT));
}

static int do_sendto(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_sendto *c = (struct cmd_net_sendto *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  struct sockaddr_in sa;
  unsigned len;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }

  len = BE16(c->len);
  if (is_tls(s) || len > VDNET_DATA_MAX || sizeof(*c) + len > length) {
    return error_response(out, VDNET_EINVAL);
  }

  to_sockaddr(&c->addr, &sa);
  int result = lwip_sendto(s->fd, c->data, len, MSG_DONTWAIT,
                           (struct sockaddr *)&sa, sizeof(sa));
#if MEMOLINK_NET_TRACE
  int error = errno;

  s->dns_trace = s->dns_trace || BE16(c->addr.port) == 53;
  if (s->dns_trace || s->type == VDNET_SOCK_RAW) {
    trace_packet("send", s, &c->addr, c->data, len, result);
  }
  errno = error;
#endif
  return send_response(out, result);
}

static int do_recv(uint8_t *in, size_t length, uint8_t *out, bool from)
{
  struct cmd_net_recv *c = (struct cmd_net_recv *)in;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  struct res_net_recv *r = (struct res_net_recv *)out;
  struct res_net_recvfrom *rf = (struct res_net_recvfrom *)out;
  struct sockaddr_in sa;
  socklen_t salen = sizeof(sa);
  unsigned maxlen;
  uint8_t *data = from ? rf->data : r->data;
  int n;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }

  maxlen = BE16(c->maxlen);
  if (maxlen > VDNET_DATA_MAX) {
    maxlen = VDNET_DATA_MAX;
  }

  if (is_tls(s)) {
    if (from) {
      return error_response(out, VDNET_EINVAL);
    }
    if (s->state != VDNET_STATE_CONNECTED) {
      return error_response(out, VDNET_ENOTCONN);
    }
    if (c->wait_ms && net_tls_pending(s->tls) == 0) {
      wait_event(s->fd, POLLIN, limit_wait(c->wait_ms));
    }
    n = net_tls_read(s->tls, data, maxlen);
    if (n < 0) {
      return error_response(out, map_tls(n));
    }
    r->status = VDNET_OK;
    r->reserved = 0;
    r->len = BE16(n);
    return sizeof(*r) + n;
  }

  if (c->wait_ms) {
    wait_event(s->fd, POLLIN, limit_wait(c->wait_ms));
  }

  if (from) {
    n = lwip_recvfrom(s->fd, data, maxlen, MSG_DONTWAIT,
                      (struct sockaddr *)&sa, &salen);
  } else {
    n = lwip_recv(s->fd, data, maxlen, MSG_DONTWAIT);
  }

  if (n < 0) {
    return error_response(out, map_errno(errno));
  }
  if (n == 0 && s->type == VDNET_SOCK_STREAM) {
    return error_response(out, VDNET_ECLOSED);
  }

  if (from) {
    rf->status = VDNET_OK;
    rf->reserved = 0;
    from_sockaddr(&sa, &rf->addr);
#if MEMOLINK_NET_TRACE
    if (s->dns_trace || s->type == VDNET_SOCK_RAW) {
      trace_packet("recv", s, &rf->addr, data, n, n);
    }
#endif
    rf->len = BE16(n);
    return sizeof(*rf) + n;
  }

  r->status = VDNET_OK;
  r->reserved = 0;
  r->len = BE16(n);
  return sizeof(*r) + n;
}

static int do_sockopt(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_sockopt *c = (struct cmd_net_sockopt *)in;
  struct res_net_sockopt *r = (struct res_net_sockopt *)out;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  int level = SOL_SOCKET;
  int name;
  int value;
  socklen_t len = sizeof(value);

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }

  switch (c->opt) {
  case VDNET_OPT_REUSEADDR:
    name = SO_REUSEADDR;
    break;
  case VDNET_OPT_KEEPALIVE:
    name = SO_KEEPALIVE;
    break;
  case VDNET_OPT_NODELAY:
    level = IPPROTO_TCP;
    name = TCP_NODELAY;
    break;
  case VDNET_OPT_BROADCAST:
    name = SO_BROADCAST;
    break;
  case VDNET_OPT_ERROR:
    name = SO_ERROR;
    break;
  default:
    return error_response(out, VDNET_EINVAL);
  }

  if (c->set) {
    value = BE32(c->value) ? 1 : 0;
    if (c->opt == VDNET_OPT_ERROR ||
        lwip_setsockopt(s->fd, level, name, &value, sizeof(value)) < 0) {
      return error_response(out, c->opt == VDNET_OPT_ERROR ? VDNET_EINVAL
                                                         : map_errno(errno));
    }
    value = BE32(c->value);
  } else {
    if (lwip_getsockopt(s->fd, level, name, &value, &len) < 0) {
      return error_response(out, map_errno(errno));
    }
    if (c->opt == VDNET_OPT_ERROR) {
      value = value ? map_errno(value) : 0;
    }
  }

  memset(r, 0, sizeof(*r));
  r->status = VDNET_OK;
  r->value = BE32(value);
  return sizeof(*r);
}

static uint8_t revents_to_events(short revents)
{
  uint8_t events = 0;

  if (revents & POLLIN) {
    events |= VDNET_POLLIN;
  }
  if (revents & POLLOUT) {
    events |= VDNET_POLLOUT;
  }
  if (revents & (POLLERR | POLLHUP | POLLNVAL)) {
    events |= VDNET_POLLERR;
  }
  return events;
}

static int do_sockstate(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_sockstate *c = (struct cmd_net_sockstate *)in;
  struct res_net_sockstate *r = (struct res_net_sockstate *)out;
  struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;
  int avail = 0;

  if (!s) {
    return error_response(out, VDNET_EBADF);
  }

  update_connect(s);
  memset(r, 0, sizeof(*r));
  r->status = VDNET_OK;
  r->state = s->state;
  r->events = revents_to_events(wait_event(s->fd, POLLIN | POLLOUT, 0));
  if (s->connect_status < 0) {
    r->events |= VDNET_POLLERR;
  }

  if (is_tls(s)) {
    /* The bytes on the socket are encrypted, so only decrypted data counts */
    if (s->tls) {
      avail = net_tls_pending(s->tls);
      if (avail > 0) {
        r->events |= VDNET_POLLIN;
      }
    }
  } else if (lwip_ioctl(s->fd, FIONREAD, &avail) != 0) {
    avail = 0;
  }
  if (avail > 0) {
    r->readable = BE16(avail > 0xffff ? 0xffff : avail);
  }
  return sizeof(*r);
}

static int do_poll(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_poll *c = (struct cmd_net_poll *)in;
  struct res_net_poll *r = (struct res_net_poll *)out;
  struct pollfd pfd[VDNET_POLL_MAX];
  struct net_sock *s[VDNET_POLL_MAX];
  unsigned n;

  if (length < sizeof(*c)) {
    return error_response(out, VDNET_EINVAL);
  }

  n = c->n;
  if (n > VDNET_POLL_MAX || sizeof(*c) + n * sizeof(c->fd[0]) > length) {
    return error_response(out, VDNET_EINVAL);
  }

  for (unsigned i = 0; i < n; i++) {
    s[i] = get_sock(c->fd[i].sock);
    bool pending = s[i] && atomic_load_explicit(&s[i]->shutdown_result, memory_order_acquire) ==
                              ML_NET_CONTROL_PENDING;

    pfd[i].fd = s[i] && !pending ? s[i]->fd : -1;
    pfd[i].events = 0;
    pfd[i].revents = 0;
    if (c->fd[i].events & VDNET_POLLIN) {
      pfd[i].events |= POLLIN;
    }
    if (c->fd[i].events & VDNET_POLLOUT) {
      pfd[i].events |= POLLOUT;
    }
  }

  /* Data that mbedTLS already decrypted is ready without the socket */
  unsigned wait_ms = limit_wait(c->wait_ms);
  bool tls_ready[VDNET_POLL_MAX] = {false};

  for (unsigned i = 0; i < n; i++) {
    if (s[i] && is_tls(s[i]) && s[i]->tls && (c->fd[i].events & VDNET_POLLIN) &&
        net_tls_pending(s[i]->tls) > 0) {
      tls_ready[i] = true;
      wait_ms = 0;
    }
  }

  if (n > 0) {
    lwip_poll(pfd, n, wait_ms);
  }

  r->status = VDNET_OK;
  r->n = n;
  for (unsigned i = 0; i < n; i++) {
    r->fd[i].sock = c->fd[i].sock;
    r->fd[i].events = s[i] ? revents_to_events(pfd[i].revents) : VDNET_POLLERR;
    if (tls_ready[i]) {
      r->fd[i].events |= VDNET_POLLIN;
    }
  }
  return sizeof(*r) + n * sizeof(r->fd[0]);
}

static void dns_found(const char *name, const ip_addr_t *ip, void *arg)
{
  (void)arg;

  /* The result of a query that was replaced by another name is ignored */
  if (g_dns.state != DNS_PENDING || strcmp(name, g_dns.name)) {
    return;
  }

  if (ip) {
    g_dns.ip = *ip;
    g_dns.state = DNS_DONE;
  } else {
    g_dns.state = DNS_FAILED;
  }
}

static int resolve_response(uint8_t *out, const ip_addr_t *ip)
{
  struct res_net_resolve *r = (struct res_net_resolve *)out;

  if (!IP_IS_V4(ip)) {
    return error_response(out, VDNET_ENOTFOUND);
  }

  r->status = VDNET_OK;
  r->reserved = 0;
  memcpy(r->ip, &ip_2_ip4(ip)->addr, 4);
  return sizeof(*r);
}

static int do_resolve(uint8_t *in, size_t length, uint8_t *out)
{
  struct cmd_net_resolve *c = (struct cmd_net_resolve *)in;
  ip_addr_t ip;
  err_t err;

  if (length < sizeof(*c) || !memchr(c->name, 0, sizeof(c->name)) ||
      !c->name[0]) {
    return error_response(out, VDNET_EINVAL);
  }

  /* A numeric address needs no query */
  if (ipaddr_aton(c->name, &ip)) {
    return resolve_response(out, &ip);
  }

  if (!strcmp(c->name, g_dns.name)) {
    enum dns_state state = g_dns.state;

    if (state == DNS_PENDING) {
      return error_response(out, VDNET_EAGAIN);
    }
    if (state == DNS_DONE || state == DNS_FAILED) {
      /* The result is returned once; the next request queries again */
      g_dns.state = DNS_NONE;
      return state == DNS_DONE ? resolve_response(out, &g_dns.ip)
                               : error_response(out, VDNET_ENOTFOUND);
    }
  }

  strcpy(g_dns.name, c->name);
  g_dns.state = DNS_PENDING;

  cyw43_arch_lwip_begin();
  err = dns_gethostbyname(g_dns.name, &ip, dns_found, NULL);
  cyw43_arch_lwip_end();

  if (err == ERR_OK) {
    g_dns.state = DNS_NONE;
    return resolve_response(out, &ip);
  }
  if (err == ERR_INPROGRESS) {
    return error_response(out, VDNET_EAGAIN);
  }

  g_dns.state = DNS_NONE;
  return error_response(out, VDNET_ENOTFOUND);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int ml_net_service(uint8_t *in, size_t length, uint8_t *out)
{
  if (length && in[0] == VDNET_CMD_RESET) {
    ml_net_reset();
    return error_response(out, VDNET_OK);
  }

  int size = ml_network_net_request(in, length, out);

  if (size > 0) {
    return size;
  }
  if (length && in[0] == VDNET_CMD_INFO) {
    struct res_net_info *r = (struct res_net_info *)out;

    memset(r, 0, sizeof(*r));
    r->status = VDNET_EAGAIN;
    r->socket_limit = NET_SOCK_LIMIT;
    return sizeof(*r);
  }
  return error_response(out, VDNET_EAGAIN);
}

void ml_net_reset(void)
{
  atomic_store_explicit(&g_reset_pending, true, memory_order_release);
}

void ml_net_maintenance(void)
{
  if (atomic_exchange_explicit(&g_reset_pending, false, memory_order_acq_rel)) {
    reset_all();
  }
  for (unsigned i = 0; i < NET_SOCK_LIMIT; i++) {
    if (g_socks[i].used && g_socks[i].retiring) {
      free_sock(&g_socks[i]);
    }
  }
}

int ml_net_execute(uint8_t *in, size_t length, uint8_t *out)
{
  ml_net_maintenance();

  if (length < 1) {
    return error_response(out, VDNET_EINVAL);
  }

  if (in[0] == VDNET_CMD_INFO) {
    return do_info(out);
  }

  /* Closing works without a link so that the sockets can always be released */
  if (in[0] != VDNET_CMD_CLOSE && !link_up()) {
    return error_response(out, VDNET_ENETDOWN);
  }

  /* Do not use a netconn while its shutdown is running on the control task.
   * CLOSE can retire it immediately, but its slot stays reserved until done.
   */
  if (length >= 2 && in[0] != VDNET_CMD_CLOSE && in[0] != VDNET_CMD_SOCKET &&
      in[0] != VDNET_CMD_POLL && in[0] != VDNET_CMD_RESOLVE) {
    struct net_sock *s = get_sock(in[1]);

    if (s && atomic_load_explicit(&s->shutdown_result, memory_order_acquire) ==
             ML_NET_CONTROL_PENDING) {
      return error_response(out, VDNET_EAGAIN);
    }
  }

  switch (in[0]) {
  case VDNET_CMD_SOCKET:
    return do_socket(in, length, out);
  case VDNET_CMD_BIND:
    return do_bind(in, length, out);
  case VDNET_CMD_LISTEN:
    return do_listen(in, length, out);
  case VDNET_CMD_ACCEPT:
    return do_accept(in, length, out);
  case VDNET_CMD_CONNECT:
    return do_connect(in, length, out);
  case VDNET_CMD_CLOSE:
    return do_close(in, length, out);
  case VDNET_CMD_SHUTDOWN:
    return do_shutdown(in, length, out);
  case VDNET_CMD_SEND:
    return do_send(in, length, out);
  case VDNET_CMD_RECV:
    return do_recv(in, length, out, false);
  case VDNET_CMD_SENDTO:
    return do_sendto(in, length, out);
  case VDNET_CMD_RECVFROM:
    return do_recv(in, length, out, true);
  case VDNET_CMD_GETSOCKNAME:
  case VDNET_CMD_GETPEERNAME: {
    struct cmd_net_close *c = (struct cmd_net_close *)in;
    struct net_sock *s = length >= sizeof(*c) ? get_sock(c->sock) : NULL;

    if (!s) {
      return error_response(out, VDNET_EBADF);
    }
    return addr_response(s, out, in[0] == VDNET_CMD_GETPEERNAME);
  }
  case VDNET_CMD_SOCKOPT:
    return do_sockopt(in, length, out);
  case VDNET_CMD_SOCKSTATE:
    return do_sockstate(in, length, out);
  case VDNET_CMD_TLSHOST:
    return do_tlshost(in, length, out);
  case VDNET_CMD_POLL:
    return do_poll(in, length, out);
  case VDNET_CMD_RESOLVE:
    return do_resolve(in, length, out);
  default:
    return error_response(out, VDNET_EINVAL);
  }
}
