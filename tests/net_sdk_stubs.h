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

#ifndef MEMOLINK_NET_SDK_STUBS_H
#define MEMOLINK_NET_SDK_STUBS_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>

#define sin_len sin_zero[0]
#define CYW43_ITF_STA 0
#define CYW43_LINK_UP 3
#define ERR_OK 0
#define ERR_INPROGRESS (-5)
#define MEMP_NUM_NETCONN 32
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(n) (n)
typedef unsigned TickType_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef struct test_task *TaskHandle_t;
typedef struct test_sem *SemaphoreHandle_t;
typedef struct test_queue *QueueHandle_t;
SemaphoreHandle_t xSemaphoreCreateBinary(void);
int xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks);
int xSemaphoreGive(SemaphoreHandle_t sem);
QueueHandle_t xQueueCreate(unsigned length, unsigned size);
int xQueueSend(QueueHandle_t queue, const void *data, TickType_t ticks);
int xQueueReceive(QueueHandle_t queue, void *data, TickType_t ticks);
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, TaskHandle_t *task);
unsigned ulTaskNotifyTake(int clear, TickType_t ticks);
void xTaskNotifyGive(TaskHandle_t task);

struct cyw43_t { int dummy; };
extern struct cyw43_t cyw43_state;
int cyw43_tcpip_link_status(struct cyw43_t *state, unsigned iface);
void cyw43_arch_lwip_begin(void);
void cyw43_arch_lwip_end(void);
int cyw43_wifi_get_rssi(struct cyw43_t *state, int32_t *rssi);
typedef struct { uint32_t addr; } ip_addr_t;
typedef int err_t;
struct netif {
  ip_addr_t ip, mask, gateway;
  uint8_t hwaddr[6];
};
extern struct netif *netif_default;
#define netif_ip4_addr(n) (&(n)->ip)
#define netif_ip4_netmask(n) (&(n)->mask)
#define netif_ip4_gw(n) (&(n)->gateway)
#define netif_get_hostname(n) "memolink"
#define ip_2_ip4(n) (n)
#define IP_IS_V4(n) ((n) != NULL)
int ipaddr_aton(const char *name, ip_addr_t *ip);
const ip_addr_t *dns_getserver(unsigned index);
err_t dns_gethostbyname(const char *name, ip_addr_t *ip,
                       void (*found)(const char *, const ip_addr_t *, void *), void *arg);

#define lwip_socket socket
#define lwip_fcntl fcntl
#define lwip_getpeername getpeername
#define lwip_getsockname getsockname
#define lwip_bind bind
#define lwip_listen listen
#define lwip_accept accept
#define lwip_connect connect
#define lwip_getsockopt getsockopt
#define lwip_setsockopt setsockopt
#define lwip_send send
#define lwip_sendto sendto
#define lwip_recv recv
#define lwip_recvfrom recvfrom
#define lwip_ioctl ioctl
int test_lwip_close(int fd);
int test_lwip_shutdown(int fd, int how);
int test_lwip_poll(struct pollfd *fds, nfds_t count, int timeout);
#define lwip_close test_lwip_close
#define lwip_shutdown test_lwip_shutdown
#define lwip_poll test_lwip_poll

#endif
