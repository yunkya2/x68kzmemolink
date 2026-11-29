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

/* The write path uses the record flush of the library internals */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS

#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include "lwip/sockets.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/ssl.h"
#include "ssl_misc.h"
#include "net_tls.h"

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct net_tls {
  bool used;
  bool handshaken;
  int fd;
  mbedtls_ssl_context ssl;
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* All the functions run on the network service task, so none of this needs
 * a lock. The configuration and the random generator are shared.
 */
static struct net_tls g_tls[NET_TLS_LIMIT];
static mbedtls_ssl_config g_conf;
static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static bool g_ready;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
  struct net_tls *tls = ctx;
  int n = lwip_send(tls->fd, buf, len, MSG_DONTWAIT);

  if (n < 0) {
    return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE
                                                   : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  }
  return n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
  struct net_tls *tls = ctx;
  int n = lwip_recv(tls->fd, buf, len, MSG_DONTWAIT);

  if (n < 0) {
    return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_READ
                                                   : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  }
  return n;
}

static bool global_init(void)
{
  if (g_ready) {
    return true;
  }

  mbedtls_ssl_config_init(&g_conf);
  mbedtls_entropy_init(&g_entropy);
  mbedtls_ctr_drbg_init(&g_drbg);
  if (mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
                            (const unsigned char *)"memolink", 8) != 0 ||
      mbedtls_ssl_config_defaults(&g_conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                  MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
    return false;
  }

  /* The server certificate is not verified yet. */
  mbedtls_ssl_conf_authmode(&g_conf, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_rng(&g_conf, mbedtls_ctr_drbg_random, &g_drbg);
  g_ready = true;
  return true;
}

static int map_result(int ret)
{
  switch (ret) {
  case MBEDTLS_ERR_SSL_WANT_READ:
  case MBEDTLS_ERR_SSL_WANT_WRITE:
    return NET_TLS_WANT_IO;
  case MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY:
    return NET_TLS_CLOSED;
  case MBEDTLS_ERR_SSL_ALLOC_FAILED:
    return NET_TLS_NOMEM;
  default:
    return NET_TLS_ERROR;
  }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

struct net_tls *net_tls_open(int fd, const char *hostname)
{
  struct net_tls *tls = NULL;

  if (!global_init()) {
    return NULL;
  }

  for (unsigned i = 0; i < NET_TLS_LIMIT; i++) {
    if (!g_tls[i].used) {
      tls = &g_tls[i];
      break;
    }
  }
  if (!tls) {
    return NULL;
  }

  memset(tls, 0, sizeof(*tls));
  mbedtls_ssl_init(&tls->ssl);
  tls->used = true;
  tls->fd = fd;

  if (mbedtls_ssl_setup(&tls->ssl, &g_conf) != 0 ||
      (hostname && hostname[0] && mbedtls_ssl_set_hostname(&tls->ssl, hostname) != 0)) {
    net_tls_close(tls);
    return NULL;
  }

  mbedtls_ssl_set_bio(&tls->ssl, tls, bio_send, bio_recv, NULL);
  return tls;
}

int net_tls_handshake(struct net_tls *tls)
{
  int ret;

  if (tls->handshaken) {
    return NET_TLS_OK;
  }

  ret = mbedtls_ssl_handshake(&tls->ssl);
  if (ret == 0) {
    tls->handshaken = true;
    return NET_TLS_OK;
  }
  return map_result(ret);
}

int net_tls_read(struct net_tls *tls, void *buf, size_t len)
{
  int ret = mbedtls_ssl_read(&tls->ssl, buf, len);

  if (ret > 0) {
    return ret;
  }
  return ret == 0 ? NET_TLS_CLOSED : map_result(ret);
}

int net_tls_write(struct net_tls *tls, const void *buf, size_t len)
{
  int ret;

  /* mbedTLS must be called again with the same data after WANT_WRITE, which
   * a socket user does not guarantee. Flush the record queued by the previous
   * call first, and treat data as accepted once it is in the record buffer.
   */
  ret = mbedtls_ssl_flush_output(&tls->ssl);
  if (ret != 0) {
    return map_result(ret);
  }

  ret = mbedtls_ssl_write(&tls->ssl, buf, len);
  if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
    if (tls->ssl.out_left == 0) {
      return NET_TLS_WANT_IO;
    }
    int max = mbedtls_ssl_get_max_out_record_payload(&tls->ssl);

    return len > (size_t)max ? max : (int)len;
  }
  return ret >= 0 ? ret : map_result(ret);
}

size_t net_tls_pending(struct net_tls *tls)
{
  return mbedtls_ssl_get_bytes_avail(&tls->ssl);
}

void net_tls_close(struct net_tls *tls)
{
  if (!tls || !tls->used) {
    return;
  }

  if (tls->handshaken) {
    mbedtls_ssl_close_notify(&tls->ssl);
  }
  mbedtls_ssl_free(&tls->ssl);
  memset(tls, 0, sizeof(*tls));
}
