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

/* Fake TLS layer for the host tests of net_service.c. The handshake takes two
 * calls (the host name "fail" makes it fail) and the data is XORed with 0x55
 * so that the tests can tell it went through the TLS path.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "net_tls.h"

struct net_tls {
  bool used;
  int fd;
  int calls;
  bool fail;
};

static struct net_tls sessions[NET_TLS_LIMIT];

struct net_tls *net_tls_open(int fd, const char *hostname)
{
  for (unsigned i = 0; i < NET_TLS_LIMIT; i++) {
    if (!sessions[i].used) {
      sessions[i] = (struct net_tls){true, fd, 0, hostname && !strcmp(hostname, "fail")};
      return &sessions[i];
    }
  }
  return NULL;
}

int net_tls_handshake(struct net_tls *tls)
{
  if (tls->fail) {
    return NET_TLS_ERROR;
  }
  return ++tls->calls < 2 ? NET_TLS_WANT_IO : NET_TLS_OK;
}

int net_tls_read(struct net_tls *tls, void *buf, size_t len)
{
  unsigned char *p = buf;
  int n = recv(tls->fd, buf, len, MSG_DONTWAIT);

  if (n < 0) {
    return NET_TLS_WANT_IO;
  }
  if (n == 0) {
    return NET_TLS_CLOSED;
  }
  for (int i = 0; i < n; i++) {
    p[i] ^= 0x55;
  }
  return n;
}

int net_tls_write(struct net_tls *tls, const void *buf, size_t len)
{
  unsigned char tmp[4096];

  for (size_t i = 0; i < len; i++) {
    tmp[i] = ((const unsigned char *)buf)[i] ^ 0x55;
  }
  int n = send(tls->fd, tmp, len, MSG_DONTWAIT);

  return n < 0 ? NET_TLS_WANT_IO : n;
}

size_t net_tls_pending(struct net_tls *tls)
{
  (void)tls;
  return 0;
}

void net_tls_close(struct net_tls *tls)
{
  if (tls) {
    tls->used = false;
  }
}
