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
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "lwip/sockets.h"
#include "net_service.h"

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

struct net_job {
  uint8_t *in;
  size_t length;
  uint8_t *out;
  int result;
};

struct control_job {
  int fd;
  int how;                 /* -1: close, otherwise shutdown */
  atomic_int *result;       /* NULL for close; owned until completion */
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

static TaskHandle_t service_task;
static SemaphoreHandle_t service_gate;
static SemaphoreHandle_t service_done;
static QueueHandle_t control_queue;
static struct net_job job;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void control_worker(void *arg)
{
  struct control_job control;

  (void)arg;
  while (1) {
    if (xQueueReceive(control_queue, &control, portMAX_DELAY) == pdTRUE) {
      int ret = control.how < 0 ? lwip_close(control.fd)
                               : lwip_shutdown(control.fd, control.how);
      int result = ret < 0 ? errno : 0;

      if (control.result) {
        atomic_store_explicit(control.result, result, memory_order_release);
      }
    }
  }
}

static void service_worker(void *arg)
{
  (void)arg;
  while (1) {
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20))) {
      job.result = ml_net_execute(job.in, job.length, job.out);
      xSemaphoreGive(service_done);
    } else {
      ml_net_maintenance();
    }
  }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

bool ml_net_start(void)
{
  service_gate = xSemaphoreCreateBinary();
  service_done = xSemaphoreCreateBinary();
  control_queue = xQueueCreate(MEMP_NUM_NETCONN, sizeof(struct control_job));
  if (!service_gate || !service_done || !control_queue) {
    return false;
  }
  if (xTaskCreate(control_worker, "net-close", 512, NULL, 1, NULL) != pdPASS ||
      xTaskCreate(service_worker, "net-service", 3072, NULL, 1, &service_task) != pdPASS) {
    return false;
  }
  xSemaphoreGive(service_gate);
  return true;
}

int ml_network_net_request(uint8_t *in, size_t length, uint8_t *out)
{
  /* Claim an idle worker before lending USB buffers. SMB connection jobs
   * run on another task and cannot get ahead of this request.
   */
  if (!service_task || xSemaphoreTake(service_gate, 0) != pdTRUE) {
    return 0;
  }
  job.in = in;
  job.length = length;
  job.out = out;
  xTaskNotifyGive(service_task);
  xSemaphoreTake(service_done, portMAX_DELAY);
  int result = job.result;

  xSemaphoreGive(service_gate);
  return result;
}

bool ml_net_defer_close(int fd)
{
  struct control_job control = {fd, -1, NULL};

  return xQueueSend(control_queue, &control, 0) == pdTRUE;
}

bool ml_net_defer_shutdown(int fd, int how, atomic_int *result)
{
  struct control_job control = {fd, how, result};

  return xQueueSend(control_queue, &control, 0) == pdTRUE;
}
