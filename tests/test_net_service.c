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
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "net_sdk_stubs.h"
#include "net_service.h"
#include "net_tls.h"
#include "vd_net.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static atomic_bool wifi_initialized;
static atomic_bool block_close, close_entered, block_shutdown, shutdown_entered;
static atomic_bool block_poll, poll_entered;
static atomic_uint closed_count, shutdown_count, sdk_calls;
static atomic_int shutdown_error;
static struct netif iface;
struct cyw43_t cyw43_state;
struct netif *netif_default = &iface;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void wait_true(atomic_bool *flag)
{
  for (unsigned i = 0; i < 2000 && !atomic_load(flag); i++) {
    usleep(1000);
  }
  assert(atomic_load(flag));
}

static void wait_closed(unsigned count)
{
  for (unsigned i = 0; i < 2000 && atomic_load(&closed_count) < count; i++) {
    usleep(1000);
  }
  assert(atomic_load(&closed_count) >= count);
}

static double now_ms(void)
{
  struct timespec t;

  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1000000.0;
}

static int call(void *cmd, size_t length, void *response)
{
  return ml_net_service(cmd, length, response);
}

static void info(void)
{
  struct cmd_net_info cmd = {VDNET_CMD_INFO};
  struct res_net_info response;
  double start = now_ms();

  assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
  assert(response.status == VDNET_OK && response.link);
  assert(response.socket_limit == (PICO_RP2350 ? 16 : 8));
  assert(now_ms() - start < 250);
}

static int create_socket(void)
{
  struct cmd_net_socket cmd = {VDNET_CMD_SOCKET, VDNET_SOCK_STREAM, 0, 0};
  struct res_net_socket response;

  assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
  return response.status ? response.status : response.sock;
}

static void close_socket(unsigned sock)
{
  struct cmd_net_close cmd = {VDNET_CMD_CLOSE, sock};
  struct res_net_simple response;

  assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
  assert(response.status == VDNET_OK);
}

static void test_initial_info(void)
{
  struct cmd_net_info cmd = {VDNET_CMD_INFO};
  struct res_net_info response;
  uint8_t empty[2];
  struct cmd_net_socket socket = {VDNET_CMD_SOCKET, VDNET_SOCK_STREAM, 0, 0};

  assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
  assert(response.status == VDNET_ENETDOWN && !response.link);
  assert(response.socket_limit == (PICO_RP2350 ? 16 : 8));
  assert(!atomic_load(&sdk_calls));
  assert(call(&socket, sizeof(socket), empty) == 2 && (int8_t)empty[0] == VDNET_ENETDOWN);
  assert(!atomic_load(&sdk_calls));
  atomic_store(&wifi_initialized, true);
  info();
}

static void test_capacity_and_deferred_reset(void)
{
  unsigned limit = PICO_RP2350 ? 16 : 8;
  int smb[8];

  for (unsigned i = 0; i < 8; i++) {
    smb[i] = socket(AF_INET, SOCK_STREAM, 0);
    assert(smb[i] >= 0);
  }
  for (unsigned i = 0; i < limit; i++) {
    assert(create_socket() == (int)i);
  }
  assert(create_socket() == VDNET_ENOMEM);
  atomic_store(&block_close, true);
  uint8_t reset = VDNET_CMD_RESET;
  uint8_t response[sizeof(struct res_net_simple)];
  assert(ml_net_service(&reset, sizeof(reset), response) == sizeof(response));
  assert((int8_t)response[0] == VDNET_OK);
  info();
  wait_true(&close_entered);
  for (unsigned i = 0; i < 4; i++) {
    info();
  }
  assert(!atomic_load(&closed_count));
  atomic_store(&block_close, false);
  wait_closed(limit);
  for (unsigned i = 0; i < 8; i++) {
    close(smb[i]);
  }


}

static int connect_socket(int *peer)
{
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in addr = {.sin_family = AF_INET};
  socklen_t length = sizeof(addr);

  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(listener >= 0 && !bind(listener, (void *)&addr, length) && !listen(listener, 1));
  assert(!getsockname(listener, (void *)&addr, &length));
  int sock = create_socket();
  struct cmd_net_connect cmd = {.command = VDNET_CMD_CONNECT, .sock = sock};
  struct res_net_simple response;

  assert(sock >= 0);
  memcpy(cmd.addr.ip, &addr.sin_addr.s_addr, 4);
  cmd.addr.port = addr.sin_port;
  assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
  assert(response.status == VDNET_OK || response.status == VDNET_EAGAIN);
  /* Nonblocking clients query state without issuing CONNECT again. */
  struct cmd_net_sockstate state_cmd = {VDNET_CMD_SOCKSTATE, sock};
  struct res_net_sockstate state;

  for (unsigned i = 0; i < 2000; i++) {
    assert(call(&state_cmd, sizeof(state_cmd), &state) == sizeof(state));
    assert(state.status == VDNET_OK);
    if (state.state != VDNET_STATE_CONNECTING) {
      break;
    }
    usleep(1000);
  }
  assert(state.state == VDNET_STATE_CONNECTED);
  assert(state.events & VDNET_POLLOUT);
  *peer = accept(listener, NULL, NULL);
  assert(*peer >= 0);
  close(listener);
  return sock;
}

static void test_transfer_and_shutdown(void)
{
  unsigned before = atomic_load(&closed_count);
  int peer;
  int sock = connect_socket(&peer);
  uint8_t payload[VDNET_DATA_MAX];
  uint8_t request[sizeof(struct cmd_net_send) + VDNET_DATA_MAX];
  uint8_t received[sizeof(struct res_net_recv) + VDNET_DATA_MAX];
  struct cmd_net_send *send_cmd = (void *)request;
  struct res_net_send send_response;

  for (unsigned i = 0; i < sizeof(payload); i++) {
    payload[i] = i;
  }
  send_cmd->command = VDNET_CMD_SEND;
  send_cmd->sock = sock;
  send_cmd->len = htons(sizeof(payload));
  memcpy(send_cmd->data, payload, sizeof(payload));
  assert(call(request, sizeof(request), &send_response) == sizeof(send_response));
  assert(send_response.status == VDNET_OK && ntohs(send_response.len) == sizeof(payload));
  assert(recv(peer, received, sizeof(payload), MSG_WAITALL) == sizeof(payload));
  assert(!memcmp(received, payload, sizeof(payload)));
  assert(send(peer, payload, sizeof(payload), 0) == sizeof(payload));
  struct cmd_net_recv recv_cmd = {VDNET_CMD_RECV, sock, htons(sizeof(payload)), 5, 0};

  unsigned total = 0;
  while (total < sizeof(payload)) {
    struct res_net_recv *response = (void *)received;

    assert(call(&recv_cmd, sizeof(recv_cmd), received) >= 2);
    if (response->status == VDNET_EAGAIN) {
      continue;
    }
    assert(response->status == VDNET_OK);
    unsigned count = ntohs(response->len);

    assert(count && total + count <= sizeof(payload));
    assert(!memcmp(response->data, payload + total, count));
    total += count;
  }

  struct cmd_net_shutdown shutdown = {VDNET_CMD_SHUTDOWN, sock, VDNET_SHUT_WR, 0};
  struct res_net_simple response;

  atomic_store(&block_shutdown, true);
  assert(call(&shutdown, sizeof(shutdown), &response) == 2 && response.status == VDNET_EAGAIN);
  wait_true(&shutdown_entered);
  info();
  assert(call(request, sizeof(request), &send_response) == 2 && send_response.status == VDNET_EAGAIN);
  atomic_store(&block_shutdown, false);
  for (unsigned i = 0; i < 2000; i++) {
    assert(call(&shutdown, sizeof(shutdown), &response) == 2);
    if (response.status != VDNET_EAGAIN) {
      break;
    }
    usleep(1000);
  }
  assert(response.status == VDNET_OK && atomic_load(&shutdown_count) == 1);
  assert(call(&shutdown, sizeof(shutdown), &response) == 2 && !response.status);
  assert(atomic_load(&shutdown_count) == 1);

  /* A temporary error must be retried, rather than cached forever. */
  atomic_store(&shutdown_error, EAGAIN);
  shutdown.how = VDNET_SHUT_RD;
  assert(call(&shutdown, sizeof(shutdown), &response) == 2 && response.status == VDNET_EAGAIN);
  for (unsigned i = 0; i < 2000; i++) {
    assert(call(&shutdown, sizeof(shutdown), &response) == 2);
    if (response.status != VDNET_EAGAIN) {
      break;
    }
    usleep(1000);
  }
  assert(!response.status && atomic_load(&shutdown_count) == 3);

  atomic_store(&shutdown_entered, false);
  atomic_store(&block_shutdown, true);
  shutdown.how = VDNET_SHUT_RDWR;
  assert(call(&shutdown, sizeof(shutdown), &response) == 2 && response.status == VDNET_EAGAIN);
  wait_true(&shutdown_entered);
  close_socket(sock);
  info();
  atomic_store(&block_shutdown, false);
  wait_closed(before + 1);
  close(peer);
}

static void test_connect_refused(void)
{
  unsigned before = atomic_load(&closed_count);
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in address = {.sin_family = AF_INET};
  socklen_t length = sizeof(address);

  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(listener >= 0 && !bind(listener, (void *)&address, length));
  assert(!getsockname(listener, (void *)&address, &length));
  /* Bound but not listening: TCP must report refusal, not generic I/O. */
  int sock = create_socket();
  struct cmd_net_connect cmd = {.command = VDNET_CMD_CONNECT, .sock = sock};
  struct res_net_simple response;

  assert(sock >= 0);
  memcpy(cmd.addr.ip, &address.sin_addr.s_addr, 4);
  cmd.addr.port = address.sin_port;
  for (unsigned i = 0; i < 2000; i++) {
    assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
    if (response.status != VDNET_EAGAIN) {
      break;
    }
    usleep(1000);
  }
  assert(response.status == VDNET_ECONNREFUSED);
  close_socket(sock);
  wait_closed(before + 1);
  close(listener);
}

static void test_udp(void)
{
  const unsigned datagram = 1472;
  unsigned before = atomic_load(&closed_count);
  struct cmd_net_socket cmd = {VDNET_CMD_SOCKET, VDNET_SOCK_DGRAM, 0, 0};
  struct res_net_socket response;
  int peer = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in address = {.sin_family = AF_INET};
  socklen_t address_length = sizeof(address);

  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(peer >= 0 && !bind(peer, (void *)&address, address_length));
  assert(!getsockname(peer, (void *)&address, &address_length));
  assert(call(&cmd, sizeof(cmd), &response) == 2 && !response.status);
  uint8_t request[sizeof(struct cmd_net_sendto) + VDNET_DATA_MAX + 1];
  uint8_t received[sizeof(struct res_net_recvfrom) + VDNET_DATA_MAX];
  struct cmd_net_sendto *send_cmd = (void *)request;
  struct res_net_send sent;

  send_cmd->command = VDNET_CMD_SENDTO;
  send_cmd->sock = response.sock;
  memcpy(send_cmd->addr.ip, &address.sin_addr.s_addr, 4);
  send_cmd->addr.port = address.sin_port;
  send_cmd->len = htons(datagram);
  memset(send_cmd->data, 0x3a, VDNET_DATA_MAX);
  assert(call(request, sizeof(*send_cmd) + datagram, &sent) == sizeof(sent) && !sent.status);
  assert(ntohs(sent.len) == datagram);
  assert(recvfrom(peer, received, datagram, 0, (void *)&address, &address_length) == datagram);
  assert(!memcmp(received, send_cmd->data, datagram));
  assert(sendto(peer, send_cmd->data, datagram, 0, (void *)&address, address_length) == datagram);
  struct cmd_net_recv recv_cmd = {VDNET_CMD_RECVFROM, response.sock, htons(VDNET_DATA_MAX), 5, 0};
  struct res_net_recvfrom *data = (void *)received;

  assert((size_t)call(&recv_cmd, sizeof(recv_cmd), received) == sizeof(*data) + datagram);
  assert(!data->status && ntohs(data->len) == datagram);
  assert(!memcmp(data->data, send_cmd->data, datagram));
  /* The service accepts a full 4 KiB datagram even when the host network
   * cannot deliver fragmented UDP packets on its loopback interface.
   */
  send_cmd->len = htons(VDNET_DATA_MAX);
  assert(call(request, sizeof(request) - 1, &sent) == sizeof(sent) && !sent.status);
  assert(ntohs(sent.len) == VDNET_DATA_MAX);
  send_cmd->len = htons(VDNET_DATA_MAX + 1);
  assert(call(request, sizeof(request), &sent) == 2 && sent.status == VDNET_EINVAL);
  close_socket(response.sock);
  wait_closed(before + 1);
  close(peer);
}

struct poll_request {
  struct cmd_net_poll command;
  struct vdnet_pollfd fd;
};

static void *poll_client(void *arg)
{
  struct poll_request *cmd = arg;
  uint8_t response[4];

  assert(call(cmd, sizeof(*cmd), response) == sizeof(response));
  assert(!response[0]);
  return NULL;
}

static void test_busy_admission(void)
{
  unsigned before = atomic_load(&closed_count);
  int sock = create_socket();
  struct poll_request cmd = {{VDNET_CMD_POLL, 1, 0, 0}, {sock, VDNET_POLLIN}};
  struct cmd_net_info info_cmd = {VDNET_CMD_INFO};
  struct res_net_info response;
  pthread_t thread;

  assert(sock >= 0);
  atomic_store(&block_poll, true);
  assert(!pthread_create(&thread, NULL, poll_client, &cmd));
  wait_true(&poll_entered);
  assert(call(&info_cmd, sizeof(info_cmd), &response) == sizeof(response));
  assert(response.status == VDNET_EAGAIN && !response.link);
  atomic_store(&block_poll, false);
  pthread_join(thread, NULL);
  close_socket(sock);
  wait_closed(before + 1);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool ml_network_wifi_initialized(void)
{
  return atomic_load(&wifi_initialized);
}

int cyw43_tcpip_link_status(struct cyw43_t *state, unsigned interface)
{
  (void)state;
  (void)interface;
  assert(atomic_load(&wifi_initialized));
  return CYW43_LINK_UP;
}

void cyw43_arch_lwip_begin(void)
{
  assert(atomic_load(&wifi_initialized));
  atomic_fetch_add(&sdk_calls, 1);
}

void cyw43_arch_lwip_end(void)
{
}

int cyw43_wifi_get_rssi(struct cyw43_t *state, int32_t *rssi)
{
  (void)state;
  *rssi = -42;
  return 0;
}

int ipaddr_aton(const char *name, ip_addr_t *ip)
{
  return inet_pton(AF_INET, name, &ip->addr);
}

const ip_addr_t *dns_getserver(unsigned index)
{
  (void)index;
  return &iface.ip;
}

err_t dns_gethostbyname(const char *name, ip_addr_t *ip,
                       void (*found)(const char *, const ip_addr_t *, void *), void *arg)
{
  (void)name;
  (void)ip;
  (void)found;
  (void)arg;
  return -1;
}

int test_lwip_close(int fd)
{
  if (atomic_load(&block_close)) {
    atomic_store(&close_entered, true);
    while (atomic_load(&block_close)) {
      usleep(1000);
    }
  }
  int result = close(fd);

  atomic_fetch_add(&closed_count, 1);
  return result;
}

int test_lwip_shutdown(int fd, int how)
{
  atomic_store(&shutdown_entered, true);
  while (atomic_load(&block_shutdown)) {
    usleep(1000);
  }
  atomic_fetch_add(&shutdown_count, 1);
  int error = atomic_exchange(&shutdown_error, 0);

  if (error) {
    errno = error;
    return -1;
  }
  return shutdown(fd, how);
}

int test_lwip_poll(struct pollfd *fds, nfds_t count, int timeout)
{
  if (atomic_load(&block_poll)) {
    atomic_store(&poll_entered, true);
    while (atomic_load(&block_poll)) {
      usleep(1000);
    }
  }
  return poll(fds, count, timeout);
}

#ifndef MEMOLINK_NO_TLS
static int tls_connect(int sock, const struct sockaddr_in *address, bool *done)
{
  struct cmd_net_connect cmd = {.command = VDNET_CMD_CONNECT, .sock = sock};
  struct res_net_simple response;

  memcpy(cmd.addr.ip, &address->sin_addr.s_addr, 4);
  cmd.addr.port = address->sin_port;
  for (unsigned i = 0; i < 2000; i++) {
    assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
    if (response.status != VDNET_EAGAIN) {
      break;
    }
    usleep(1000);
  }
  *done = response.status == VDNET_OK;
  return response.status;
}

static int create_tls(const char *host)
{
  struct cmd_net_socket cmd = {VDNET_CMD_SOCKET, VDNET_SOCK_TLS, 0, 0};
  struct res_net_socket response;
  struct cmd_net_tlshost hostcmd = {.command = VDNET_CMD_TLSHOST};
  struct res_net_simple simple;

  assert(call(&cmd, sizeof(cmd), &response) == sizeof(response) && response.status == VDNET_OK);
  if (host) {
    hostcmd.sock = response.sock;
    strcpy(hostcmd.name, host);
    assert(call(&hostcmd, sizeof(hostcmd), &simple) == sizeof(simple));
    assert(simple.status == VDNET_OK);
  }
  return response.sock;
}

static void test_tls(void)
{
  unsigned before = atomic_load(&closed_count);
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in address = {.sin_family = AF_INET};
  socklen_t length = sizeof(address);
  int tls[NET_TLS_LIMIT];
  struct res_net_simple simple;
  bool done;

  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(listener >= 0 && !bind(listener, (void *)&address, length) && !listen(listener, 8));
  assert(!getsockname(listener, (void *)&address, &length));

  /* A TLS socket is connected after the handshake, and is client only */
  tls[0] = create_tls("example.test");
  assert(tls_connect(tls[0], &address, &done) == VDNET_OK);

  struct cmd_net_close state = {VDNET_CMD_SOCKSTATE, tls[0]};
  struct res_net_sockstate st;

  assert(call(&state, sizeof(state), &st) == sizeof(st));
  assert(st.status == VDNET_OK && st.state == VDNET_STATE_CONNECTED);

  int peer = accept(listener, NULL, NULL);
  uint8_t buffer[sizeof(struct cmd_net_send) + 2];
  struct cmd_net_send *send_cmd = (struct cmd_net_send *)buffer;
  struct res_net_send send_res;
  unsigned char wire[2];

  assert(peer >= 0);
  send_cmd->command = VDNET_CMD_SEND;
  send_cmd->sock = tls[0];
  send_cmd->len = __builtin_bswap16(2);
  memcpy(send_cmd->data, "hi", 2);
  assert(call(buffer, sizeof(buffer), &send_res) == sizeof(send_res));
  assert(send_res.status == VDNET_OK && __builtin_bswap16(send_res.len) == 2);
  assert(recv(peer, wire, 2, 0) == 2 && wire[0] == ('h' ^ 0x55) && wire[1] == ('i' ^ 0x55));

  wire[0] = 'o' ^ 0x55;
  wire[1] = 'k' ^ 0x55;
  assert(send(peer, wire, 2, 0) == 2);
  uint8_t rbuf[sizeof(struct res_net_recv) + 8];
  struct cmd_net_recv recv_cmd = {VDNET_CMD_RECV, tls[0], __builtin_bswap16(8), 20, 0};
  struct res_net_recv *recv_res = (struct res_net_recv *)rbuf;

  for (unsigned i = 0; i < 100; i++) {
    int size = call(&recv_cmd, sizeof(recv_cmd), rbuf);

    if (recv_res->status == VDNET_OK) {
      assert(size == sizeof(*recv_res) + 2 && !memcmp(recv_res->data, "ok", 2));
      break;
    }
    assert(recv_res->status == VDNET_EAGAIN);
  }
  assert(recv_res->status == VDNET_OK);

  /* Connecting, listening and datagrams are limited for TLS */
  struct cmd_net_listen listen_cmd = {VDNET_CMD_LISTEN, tls[0], 1, 0};

  assert(call(&listen_cmd, sizeof(listen_cmd), &simple) == sizeof(simple));
  assert(simple.status == VDNET_EINVAL);
  struct cmd_net_tlshost late = {.command = VDNET_CMD_TLSHOST, .sock = tls[0]};

  assert(call(&late, sizeof(late), &simple) == sizeof(simple) && simple.status == VDNET_EINVAL);

  /* The sessions are limited; a handshake failure frees its session */
  int extra[2];
  unsigned count = 1;

  for (; count < NET_TLS_LIMIT; count++) {
    tls[count] = create_tls(NULL);
    assert(tls_connect(tls[count], &address, &done) == VDNET_OK);
  }
  int over = create_tls(NULL);

  assert(tls_connect(over, &address, &done) == VDNET_ENOMEM);
  close_socket(over);
  for (unsigned i = 0; i < count; i++) {
    close_socket(tls[i]);
  }
  wait_closed(before + count + 1);

  extra[0] = create_tls("fail");
  assert(tls_connect(extra[0], &address, &done) == VDNET_ETLS);
  extra[1] = create_tls(NULL);
  assert(tls_connect(extra[1], &address, &done) == VDNET_OK);
  close_socket(extra[0]);
  close_socket(extra[1]);

  close(peer);
  close(listener);
}

#else
static void test_tls(void)
{
  struct cmd_net_socket cmd = {VDNET_CMD_SOCKET, VDNET_SOCK_TLS, 0, 0};
  struct res_net_simple response;
  unsigned calls = atomic_load(&sdk_calls);

  assert(call(&cmd, sizeof(cmd), &response) == sizeof(response));
  assert(response.status == VDNET_EINVAL);
  assert(atomic_load(&sdk_calls) == calls);
}
#endif

int main(void)
{
  assert(ml_net_start());
  test_initial_info();
  test_capacity_and_deferred_reset();
  test_transfer_and_shutdown();
  test_busy_admission();
  test_udp();
  test_connect_refused();
  test_tls();
  puts("network worker / offline INFO / socket capacity / 4 KiB TCP / deferred control: PASS");
  return 0;
}
