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

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "zinetd.h"
#include "vd_scsi.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static bool live[VDNET_SOCK_MAX];
static unsigned expected_type = VDNET_SOCK_STREAM;
static unsigned connect_attempts;
static unsigned close_attempts[VDNET_SOCK_MAX];
static unsigned shutdown_attempts, breaks, sent;
static int failing_socket = -1;
static uint8_t payload[VDNET_DATA_MAX];

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int _dos_keysns(void)
{
  breaks++;
  return 0;
}

int zi_call(const void *in, size_t length, void *out, size_t capacity)
{
  const struct cmd_net_close *base = in;
  struct res_net_simple *simple = out;

  assert(capacity >= 2 && length >= 2);
  simple->status = VDNET_OK;
  if (base->command == VDNET_CMD_SOCKET) {
    struct res_net_socket *response = out;

    assert(((const struct cmd_net_socket *)in)->type == expected_type);


    for (unsigned i = 0; i < VDNET_SOCK_MAX; i++) {
      if (!live[i]) {
        live[i] = true;
        close_attempts[i] = 0;
        response->sock = i;
        return 0;
      }
    }
    simple->status = VDNET_ENOMEM;
    return 0;
  }
  unsigned sock = base->sock;

  assert(sock < VDNET_SOCK_MAX && live[sock]);
  switch (base->command) {
  case VDNET_CMD_CONNECT:
    if (++connect_attempts == 1) {
      simple->status = VDNET_EAGAIN;
    }
    break;
  case VDNET_CMD_CLOSE:
    close_attempts[sock]++;
    if (failing_socket == (int)sock) {
      simple->status = VDNET_EIO;
    } else if (close_attempts[sock] == 1) {
      simple->status = VDNET_EAGAIN;
    } else {
      live[sock] = false;
    }
    break;
  case VDNET_CMD_SHUTDOWN:
    assert(((const struct cmd_net_shutdown *)in)->how == VDNET_SHUT_WR);
    if (++shutdown_attempts < 3) {
      simple->status = VDNET_EAGAIN;
    }
    break;
  case VDNET_CMD_SEND: {
    const struct cmd_net_send *cmd = in;
    struct res_net_send *response = out;
    unsigned count = cmd->len < 1024 ? cmd->len : 1024;

    assert(length == sizeof(*cmd) + cmd->len);
    assert(cmd->len <= VDNET_DATA_MAX);
    assert(!memcmp(cmd->data, payload + sent, count));
    response->len = count;
    sent += count;
    break;
  }
  case VDNET_CMD_RECV: {
    struct res_net_recv *response = out;

    unsigned count = ((const struct cmd_net_recv *)in)->maxlen;

    assert(count == VDNET_DATA_MAX);
    assert(capacity >= sizeof(*response) + count);
    response->len = count;
    memcpy(response->data, payload, count);
    break;
  }
  default:
    assert(!"unexpected client command");
  }
  return 0;
}

int main(void)
{
  assert(VDNET_SOCK_MAX == 16);
  for (unsigned i = 0; i < VDNET_SOCK_MAX; i++) {
    assert(do_socket(AF_INET, SOCK_STREAM, 0) == 128 + (int)i);
  }
  assert(do_socket(AF_INET, SOCK_STREAM, 0) == -1 && errno == ENOMEM);
  assert(!do_close_all());
  assert(breaks == VDNET_SOCK_MAX);
  for (unsigned i = 0; i < VDNET_SOCK_MAX; i++) {
    assert(!live[i] && close_attempts[i] == 2);
  }
  int sock = do_socket(AF_INET, SOCK_STREAM, 0);

  assert(sock == 128);
  assert(!do_shutdown(sock, 1) && shutdown_attempts == 3);
  for (unsigned i = 0; i < sizeof(payload); i++) {
    payload[i] = i;
  }
  assert(do_sendto(sock, payload, sizeof(payload), 0, NULL, 0) == sizeof(payload));
  assert(sent == sizeof(payload));
  uint8_t received[VDNET_DATA_MAX];

  assert(do_recvfrom(sock, received, sizeof(received), 0, NULL, NULL) == sizeof(received));
  assert(!memcmp(received, payload, sizeof(payload)));
  failing_socket = 0;
  assert(do_close_all() == -1 && live[0]);
  failing_socket = -1;
  assert(!do_close_all() && !live[0]);
  expected_type = VDNET_SOCK_TLS;
  sock = do_socket(AF_INET, SOCK_STREAM + 8, 0);
  assert(sock == 128);
  struct sockaddr_in addr = {0};

  addr.sin_family = AF_INET;
  assert(do_connect(sock, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
  assert(connect_attempts == 2);
  sent = 0;
  assert(do_sendto(sock, payload, sizeof(payload), 0, NULL, 0) == sizeof(payload));
  assert(sent == sizeof(payload));
  assert(do_recvfrom(sock, received, sizeof(received), 0, NULL, NULL) == sizeof(received));
  assert(!memcmp(received, payload, sizeof(payload)));
  assert(!do_close_all());
  puts("zinetd 16 sockets / close failure / shutdown retry / 4 KiB buffers: PASS");
  return 0;
}
