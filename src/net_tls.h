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

#ifndef MEMOLINK_NET_TLS_H
#define MEMOLINK_NET_TLS_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stddef.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* Number of TLS sessions that can exist at the same time. Each one holds
 * mbedTLS record buffers, so the limit depends on the RAM of the board.
 */
#ifndef MEMOLINK_NO_TLS
#define NET_TLS_LIMIT 2
#endif

/* Results of the net_tls functions other than a byte count */
#define NET_TLS_OK 0
#define NET_TLS_WANT_IO (-1)    /* not done yet: try again when the socket is ready */
#define NET_TLS_CLOSED (-2)     /* the peer sent close_notify */
#define NET_TLS_NOMEM (-3)
#define NET_TLS_ERROR (-4)      /* handshake or record failure */

/****************************************************************************
 * Public Types
 ****************************************************************************/

struct net_tls;

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

#ifndef MEMOLINK_NO_TLS
/* Creates a client session over the non-blocking lwIP socket fd. The host
 * name (may be NULL or empty) is sent as SNI. Returns NULL if there is no
 * free session or memory.
 */
struct net_tls *net_tls_open(int fd, const char *hostname);

/* Advances the handshake. Returns NET_TLS_OK once it is complete. */
int net_tls_handshake(struct net_tls *tls);

/* Return the byte count, or a negative NET_TLS_* value. */
int net_tls_read(struct net_tls *tls, void *buf, size_t len);
int net_tls_write(struct net_tls *tls, const void *buf, size_t len);

/* Bytes that can be read without touching the socket */
size_t net_tls_pending(struct net_tls *tls);

/* Sends close_notify if possible, then releases the session. */
void net_tls_close(struct net_tls *tls);
#else
/* The socket service rejects TLS socket creation in this build. */
static inline struct net_tls *net_tls_open(int fd, const char *hostname)
{
  (void)fd;
  (void)hostname;
  return NULL;
}

static inline int net_tls_handshake(struct net_tls *tls)
{
  (void)tls;
  return NET_TLS_ERROR;
}

static inline int net_tls_read(struct net_tls *tls, void *buf, size_t len)
{
  (void)tls;
  (void)buf;
  (void)len;
  return NET_TLS_ERROR;
}

static inline int net_tls_write(struct net_tls *tls, const void *buf, size_t len)
{
  (void)tls;
  (void)buf;
  (void)len;
  return NET_TLS_ERROR;
}

static inline size_t net_tls_pending(struct net_tls *tls)
{
  (void)tls;
  return 0;
}

static inline void net_tls_close(struct net_tls *tls)
{
  (void)tls;
}
#endif

#endif
