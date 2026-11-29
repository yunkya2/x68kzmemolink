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
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <x68k/iocs.h>
#include "zinetd.h"

/****************************************************************************
 * Private Data
 ****************************************************************************/

static bool have_dns;
static bool receive_error;
static unsigned iface_reads, sockets, sends, closes;
static uint8_t query[512];
static size_t query_length;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void test_first_query(void)
{
  char question[128], answer[128];
  int length = do_res_mkquery(0, "1.0.168.192.in-addr.arpa", 1, 12,
                            NULL, 0, NULL, question, sizeof(question));

  assert(length > 0);
  assert(do_res_send(question, length, answer, sizeof(answer)) == -1);
  assert(iface_reads == 1 && !sockets);
  have_dns = true;
  assert(do_res_send(question, length, answer, sizeof(answer)) == length);
  assert(iface_reads == 2 && sockets == 1 && sends == 1 && closes == 1);
  assert(do_res_query("1.0.168.192.in-addr.arpa", 1, 12, (void *)answer, sizeof(answer)) == length);
  assert(do_res_query("1.0.168.192.in-addr.arpa", 1, 12, (void *)answer, sizeof(answer)) == length);
  assert(iface_reads == 2 && sockets == 2 && sends == 2 && closes == 2);
  receive_error = true;
  assert(do_res_send(question, length, answer, sizeof(answer)) == -1);
  assert(sockets == 3 && closes == 3);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

struct iocs_time _iocs_ontime(void)
{
  return (struct iocs_time){0};
}

struct iface *do_get_iface_list(void)
{
  iface_reads++;
  if (have_dns) {
    do_dns_add(0xc0000235L);
  }
  return NULL;
}

int do_socket(int domain, int type, int protocol)
{
  assert(domain == AF_INET && type == SOCK_DGRAM && !protocol);
  sockets++;
  return 128;
}

ssize_t do_sendto(int sock, const void *buf, size_t length, int flags,
                  struct sockaddr *address, socklen_t address_length)
{
  struct sockaddr_in *dns = (void *)address;

  (void)flags;
  assert(sock == 128 && address_length == sizeof(*dns));
  assert(dns->sin_addr.s_addr == inet_addr("192.0.2.53"));
  assert(dns->sin_port == htons(53));
  assert(length <= sizeof(query));
  memcpy(query, buf, length);
  query[2] = 0x81;
  query[3] = 0x83;       /* NXDOMAIN is a prompt response, not a timeout. */
  query_length = length;
  sends++;
  return length;
}

int do_socklen(int sock, int mode)
{
  assert(sock == 128 && !mode);
  return receive_error ? -1 : (int)query_length;
}

ssize_t do_recvfrom(int sock, void *buf, size_t length, int flags,
                    struct sockaddr *address, socklen_t *address_length)
{
  (void)flags;
  (void)address;
  (void)address_length;
  assert(sock == 128 && length >= query_length);
  memcpy(buf, query, query_length);
  return query_length;
}

int do_close(int sock)
{
  assert(sock == 128);
  closes++;
  return 0;
}

int main(void)
{
  char small[16];
  char packet[512];
  char label[65];
  char long_name[300];

  memset(small, 0x5a, sizeof(small));
  assert(do_res_mkquery(0, "example.com", 1, 1, NULL, 0, NULL, small, sizeof(small)) == -1);
  for (unsigned i = 0; i < sizeof(small); i++) {
    assert(small[i] == 0x5a);
  }
  assert(do_res_mkquery(0, "example.com", 1, 1, NULL, 0, NULL, packet, 29) == 29);
  assert(!memcmp(packet + 12, "\7example\3com", 13));
  assert(do_res_mkquery(0, "example.com.", 1, 1, NULL, 0, NULL, packet, sizeof(packet)) == 29);
  assert(do_res_mkquery(0, "a..b", 1, 1, NULL, 0, NULL, packet, sizeof(packet)) == -1);
  assert(do_res_mkquery(0, "", 1, 1, NULL, 0, NULL, packet, sizeof(packet)) == 17);
  assert(do_res_mkquery(0, "example.com", 1, 1, NULL, 0, NULL, packet, -1) == -1);
  assert(do_res_mkquery(0, ".", 1, 1, NULL, 0, NULL, packet + 1, sizeof(packet) - 1) == 17);
  memset(label, 'a', 64);
  label[64] = 0;
  assert(do_res_mkquery(0, label, 1, 1, NULL, 0, NULL, packet, sizeof(packet)) == -1);
  label[63] = 0;
  assert(do_res_mkquery(0, label, 1, 1, NULL, 0, NULL, packet, sizeof(packet)) > 0);
  snprintf(long_name, sizeof(long_name), "%s.%s.%s.%s", label, label, label, label);
  assert(do_res_mkquery(0, long_name, 1, 1, NULL, 0, NULL, packet, sizeof(packet)) == -1);
  test_first_query();
  puts("zinetd DNS question bounds / labels / exact fit: PASS");
  return 0;
}
