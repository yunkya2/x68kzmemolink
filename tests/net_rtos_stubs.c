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
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "net_sdk_stubs.h"

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

struct test_sem {
  pthread_mutex_t mutex;
  pthread_cond_t changed;
  unsigned value;
};

struct test_task {
  struct test_sem notification;
  void (*fn)(void *);
  void *arg;
};

struct test_queue {
  pthread_mutex_t mutex;
  pthread_cond_t changed;
  unsigned capacity, size, head, count;
  uint8_t *data;
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

static _Thread_local struct test_task *current;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void deadline(struct timespec *end, TickType_t ticks)
{
  clock_gettime(CLOCK_REALTIME, end);
  end->tv_sec += ticks / 1000;
  end->tv_nsec += (ticks % 1000) * 1000000L;
  if (end->tv_nsec >= 1000000000L) {
    end->tv_sec++;
    end->tv_nsec -= 1000000000L;
  }
}

static void init_sem(struct test_sem *sem)
{
  pthread_mutex_init(&sem->mutex, NULL);
  pthread_cond_init(&sem->changed, NULL);
  sem->value = 0;
}

static void *start_task(void *arg)
{
  current = arg;
  current->fn(current->arg);
  return NULL;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
  struct test_sem *sem = malloc(sizeof(*sem));

  assert(sem);
  init_sem(sem);
  return sem;
}

int xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks)
{
  struct timespec end;
  int result = pdFALSE;

  deadline(&end, ticks);
  pthread_mutex_lock(&sem->mutex);
  while (!sem->value && ticks) {
    int error = ticks == portMAX_DELAY ? pthread_cond_wait(&sem->changed, &sem->mutex) :
                pthread_cond_timedwait(&sem->changed, &sem->mutex, &end);

    if (error == ETIMEDOUT) {
      break;
    }
    assert(!error);
  }
  if (sem->value) {
    sem->value--;
    result = pdTRUE;
  }
  pthread_mutex_unlock(&sem->mutex);
  return result;
}

int xSemaphoreGive(SemaphoreHandle_t sem)
{
  pthread_mutex_lock(&sem->mutex);
  sem->value = 1;
  pthread_cond_signal(&sem->changed);
  pthread_mutex_unlock(&sem->mutex);
  return pdTRUE;
}

QueueHandle_t xQueueCreate(unsigned length, unsigned size)
{
  struct test_queue *queue = calloc(1, sizeof(*queue));

  assert(queue);
  pthread_mutex_init(&queue->mutex, NULL);
  pthread_cond_init(&queue->changed, NULL);
  queue->capacity = length;
  queue->size = size;
  queue->data = malloc(length * size);
  assert(queue->data);
  return queue;
}

int xQueueSend(QueueHandle_t queue, const void *data, TickType_t ticks)
{
  int result = pdFALSE;

  assert(!ticks);
  pthread_mutex_lock(&queue->mutex);
  if (queue->count < queue->capacity) {
    unsigned slot = (queue->head + queue->count++) % queue->capacity;

    memcpy(queue->data + slot * queue->size, data, queue->size);
    pthread_cond_signal(&queue->changed);
    result = pdTRUE;
  }
  pthread_mutex_unlock(&queue->mutex);
  return result;
}

int xQueueReceive(QueueHandle_t queue, void *data, TickType_t ticks)
{
  assert(ticks == portMAX_DELAY);
  pthread_mutex_lock(&queue->mutex);
  while (!queue->count) {
    pthread_cond_wait(&queue->changed, &queue->mutex);
  }
  memcpy(data, queue->data + queue->head * queue->size, queue->size);
  queue->head = (queue->head + 1) % queue->capacity;
  queue->count--;
  pthread_mutex_unlock(&queue->mutex);
  return pdTRUE;
}

int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack,
                void *arg, unsigned priority, TaskHandle_t *out)
{
  struct test_task *task = calloc(1, sizeof(*task));
  pthread_t thread;

  (void)name;
  (void)stack;
  (void)priority;
  assert(task);
  init_sem(&task->notification);
  task->fn = fn;
  task->arg = arg;
  if (out) {
    *out = task;
  }
  assert(!pthread_create(&thread, NULL, start_task, task));
  pthread_detach(thread);
  return pdPASS;
}

unsigned ulTaskNotifyTake(int clear, TickType_t ticks)
{
  (void)clear;
  return xSemaphoreTake(&current->notification, ticks);
}

void xTaskNotifyGive(TaskHandle_t task)
{
  xSemaphoreGive(&task->notification);
}
