// SPDX-License-Identifier: Apache-2.0
#include "freertos/task.h"
#include "freertos/list.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <rtthread.h>
#include <rthw.h>
#include <string.h>
#include <stdlib.h>

void sf_lock(portMUX_TYPE *m)
{
    long level = rt_hw_interrupt_disable();
    if (!m->depth++) {
        m->saved = level;
    }
}

void sf_unlock(portMUX_TYPE *m)
{
    if (!--m->depth) {
        rt_hw_interrupt_enable(m->saved);
    }
}

void sf_schedule(void) { rt_schedule(); }
BaseType_t xPortInIsrContext(void) { return rt_interrupt_get_nest() != 0; }

_Static_assert(sizeof(List_t) == sizeof(rt_list_t), "RT-Thread wait list size");
void vListInitialise(List_t *l) { rt_list_init((rt_list_t *)l); }
void vTaskInternalSetTimeOutState(TimeOut_t *t) { *t = rt_tick_get(); }

BaseType_t xTaskCheckForTimeOut(TimeOut_t *last, TickType_t *wait)
{
    TickType_t now = rt_tick_get(), elapsed = now - *last;
    *last = now;
    if (*wait != portMAX_DELAY) {
        *wait = elapsed >= *wait ? 0 : *wait - elapsed;
    }
    return !*wait;
}

// Caller holds the interrupt mask until PendSV is requested. RT-Thread's
// thread timeout removes tlist from this wait list before resuming the task.
void vTaskPlaceOnEventList(List_t *l, TickType_t wait)
{
    rt_thread_t t = rt_thread_self();
    rt_list_t *head = (rt_list_t *)l;
    rt_thread_suspend(t);
    rt_list_t *it = head->next;
    while (it != head && rt_list_entry(it, struct rt_thread, tlist)->current_priority <= t->current_priority) {
        it = it->next;
    }
    rt_list_insert_before(it, &t->tlist);
    if (wait != portMAX_DELAY) {
        rt_tick_t dt = wait > INT32_MAX ? INT32_MAX : wait;
        rt_timer_control(&t->thread_timer, RT_TIMER_CTRL_SET_TIME, &dt);
        rt_timer_start(&t->thread_timer);
    }
}

BaseType_t xTaskRemoveFromEventList(List_t *l)
{
    if (listLIST_IS_EMPTY(l)) {
        return pdFALSE;
    }
    rt_thread_t t = rt_list_entry(((rt_list_t *)l)->next, struct rt_thread, tlist);
    bool higher = t->current_priority < rt_thread_self()->current_priority;
    rt_thread_resume(t);
    return higher;
}

struct sf_queue {
    portMUX_TYPE lock;
    List_t readers, writers;
    uint8_t *data;
    unsigned length, size, head, used;
    bool dynamic;
    QueueHandle_t set;
    bool is_set;
};

_Static_assert(sizeof(struct sf_queue) <= sizeof(StaticQueue_t), "StaticQueue_t too small");
QueueHandle_t xQueueCreateStatic(unsigned length, unsigned size, uint8_t *data, StaticQueue_t *control)
{
    if (!length || !control || (size && (!data || length > SIZE_MAX / size))) {
        return NULL;
    }
    QueueHandle_t q = (void *)control;
    *q = (struct sf_queue){.length = length, .size = size, .data = data};
    vListInitialise(&q->readers);
    vListInitialise(&q->writers);
    return q;
}

QueueHandle_t xQueueCreate(unsigned length, unsigned size)
{
    if (!length || size > (SIZE_MAX - sizeof(StaticQueue_t)) / length || size > UINT32_MAX / length) {
        return NULL;
    }
    StaticQueue_t *buf = malloc(sizeof(*buf) + (size_t)length * size);
    if (!buf) {
        return NULL;
    }
    QueueHandle_t q = xQueueCreateStatic(length, size, (uint8_t *)(buf + 1), buf);
    q->dynamic = true;
    return q;
}

BaseType_t xQueueGetStaticBuffers(QueueHandle_t q, uint8_t **data, StaticQueue_t **control)
{
    if (!q || q->dynamic || !control)
        return pdFAIL;
    *control = (StaticQueue_t *)q;
    if (data)
        *data = q->data;
    return pdPASS;
}

void vQueueDelete(QueueHandle_t q)
{
    if (q && q->dynamic) {
        free(q);
    }
}

static BaseType_t transfer(QueueHandle_t q, void *item, TickType_t wait, int send, bool peek, BaseType_t *woken)
{
    if (!q || (q->size && !item))
        return pdFAIL;
    TimeOut_t start = rt_tick_get();
    for (;;) {
        sf_lock(&q->lock);
        bool replace = send == 3 && q->used == 1;
        if (replace || (send ? q->used < q->length : q->used > 0)) {
            // Both queues are protected by the same interrupt mask. Never
            // publish an item that the set cannot represent.
            if (send && !replace && q->set && q->set->used == q->set->length) {
                sf_unlock(&q->lock);
                return pdFAIL;
            }
            if (send == 2)
                q->head = q->head ? q->head - 1 : q->length - 1;
            unsigned index = send == 1 ? (q->head + q->used) % q->length : q->head;
            if (q->size) {
                uint8_t *slot = q->data + index * q->size;
                memcpy(send ? slot : item, send ? item : slot, q->size);
            }
            if (send) {
                if (!replace)
                    q->used++;
            } else if (!peek) {
                q->used--;
                q->head = (q->head + 1) % q->length;
            }
            bool higher = xTaskRemoveFromEventList(send || peek ? &q->readers : &q->writers);
            if (send && !replace && q->set) {
                BaseType_t awakened = pdFALSE;
                BaseType_t notified = xQueueSendFromISR(q->set, &q, &awakened);
                configASSERT(notified);
                higher |= awakened;
            }
            sf_unlock(&q->lock);
            if (higher && woken) {
                *woken = pdTRUE;
            }
            if (higher && !woken && !xPortInIsrContext()) {
                rt_schedule();
            }
            return pdPASS;
        }
        if (xTaskCheckForTimeOut(&start, &wait)) {
            sf_unlock(&q->lock);
            return pdFAIL;
        }
        vTaskPlaceOnEventList(send ? &q->writers : &q->readers, wait);
        rt_schedule();
        sf_unlock(&q->lock);
    }
}

BaseType_t xQueueSend(QueueHandle_t q, const void *p, TickType_t n)
{
    return transfer(q, (void *)p, n, true, false, NULL);
}
BaseType_t xQueueReceive(QueueHandle_t q, void *p, TickType_t n) { return transfer(q, p, n, false, false, NULL); }
BaseType_t xQueuePeek(QueueHandle_t q, void *p, TickType_t n) { return transfer(q, p, n, false, true, NULL); }
BaseType_t xQueuePeekFromISR(QueueHandle_t q, void *p)
{
    if (!q || !p || !q->size)
        return pdFAIL;
    sf_lock(&q->lock);
    bool ready = q->used != 0;
    if (ready)
        memcpy(p, q->data + q->head * q->size, q->size);
    sf_unlock(&q->lock);
    return ready;
}
BaseType_t xQueueSendFromISR(QueueHandle_t q, const void *p, BaseType_t *w)
{
    return transfer(q, (void *)p, 0, true, false, w);
}
BaseType_t xQueueReceiveFromISR(QueueHandle_t q, void *p, BaseType_t *w) { return transfer(q, p, 0, false, false, w); }
unsigned uxQueueMessagesWaiting(QueueHandle_t q) { return q->used; }

struct sf_sem {
    // Queue handles and counting semaphore handles have the same address.
    struct sf_queue storage;
    struct rt_mutex local;
    bool dynamic;
    rt_mutex_t mutex;
    QueueHandle_t queue;
    bool recursive;
};

_Static_assert(sizeof(struct sf_sem) <= sizeof(StaticSemaphore_t), "static semaphore storage");
SemaphoreHandle_t xSemaphoreCreateCountingStatic(unsigned max, unsigned initial, StaticSemaphore_t *buf)
{
    if (!buf || !max || initial > max)
        return NULL;
    SemaphoreHandle_t s = (void *)buf;
    *s = (struct sf_sem){0};
    s->queue = xQueueCreateStatic(max, 0, NULL, (StaticQueue_t *)buf);
    s->queue->used = initial;
    return s;
}
SemaphoreHandle_t xSemaphoreCreateCounting(unsigned max, unsigned initial)
{
    StaticSemaphore_t *buf = malloc(sizeof *buf);
    SemaphoreHandle_t s = xSemaphoreCreateCountingStatic(max, initial, buf);
    if (s)
        s->dynamic = true;
    else
        free(buf);
    return s;
}
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return xSemaphoreCreateCounting(1, 0); }
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buf)
{
    if (!buf)
        return NULL;
    SemaphoreHandle_t s = (void *)buf;
    *s = (struct sf_sem){0};
    s->mutex = &s->local;
    return rt_mutex_init(s->mutex, "idf", RT_IPC_FLAG_PRIO) ? NULL : s;
}
SemaphoreHandle_t xSemaphoreCreateRecursiveMutexStatic(StaticSemaphore_t *buf)
{
    SemaphoreHandle_t s = xSemaphoreCreateMutexStatic(buf);
    if (s)
        s->recursive = true;
    return s;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    StaticSemaphore_t *buf = malloc(sizeof *buf);
    SemaphoreHandle_t s = xSemaphoreCreateMutexStatic(buf);
    if (s)
        s->dynamic = true;
    else
        free(buf);
    return s;
}
UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t s) { return s->mutex ? !s->mutex->owner : s->queue->used; }
TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t s)
{
    return s && s->mutex ? s->mutex->owner : NULL;
}
BaseType_t xSemaphoreGetStaticBuffer(SemaphoreHandle_t s, StaticSemaphore_t **out)
{
    if (!s || s->dynamic || !out)
        return pdFAIL;
    *out = (StaticSemaphore_t *)s;
    return pdPASS;
}
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void)
{
    SemaphoreHandle_t s = xSemaphoreCreateMutex();
    if (s) {
        s->recursive = true;
    }
    return s;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    if (!s->mutex) {
        return xQueueReceive(s->queue, NULL, wait);
    }
    if (!s->recursive && s->mutex->owner == rt_thread_self()) {
        return pdFALSE;
    }
    while (wait != portMAX_DELAY && wait > INT32_MAX) {
        if (rt_mutex_take(s->mutex, INT32_MAX) == RT_EOK) {
            return pdTRUE;
        }
        wait -= INT32_MAX;
    }
    return rt_mutex_take(s->mutex, (int32_t)wait) == RT_EOK;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    return s->mutex ? rt_mutex_release(s->mutex) == RT_EOK : xQueueSend(s->queue, NULL, 0);
}

BaseType_t xSemaphoreTakeFromISR(SemaphoreHandle_t s, BaseType_t *woken)
{
    return !s->mutex && xQueueReceiveFromISR(s->queue, NULL, woken);
}

BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t *woken)
{
    return !s->mutex && xQueueSendFromISR(s->queue, NULL, woken);
}

void vSemaphoreDelete(SemaphoreHandle_t s)
{
    if (!s)
        return;
    if (s->mutex)
        rt_mutex_detach(s->mutex);
    if (s->dynamic)
        free(s);
}
BaseType_t xQueueSendToFront(QueueHandle_t q, const void *p, TickType_t wait)
{
    return transfer(q, (void *)p, wait, 2, false, NULL);
}
BaseType_t xQueueSendToFrontFromISR(QueueHandle_t q, const void *p, BaseType_t *w)
{
    return transfer(q, (void *)p, 0, 2, false, w);
}
BaseType_t xQueueOverwriteFromISR(QueueHandle_t q, const void *p, BaseType_t *w)
{
    return q->length == 1 && transfer(q, (void *)p, 0, 3, false, w);
}
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t q) { return q->length - q->used; }
BaseType_t xQueueReset(QueueHandle_t q)
{
    sf_lock(&q->lock);
    if (q->set || q->is_set) {
        sf_unlock(&q->lock);
        return pdFAIL;
    }
    q->used = q->head = 0;
    bool wake = xTaskRemoveFromEventList(&q->writers);
    sf_unlock(&q->lock);
    if (wake)
        rt_schedule();
    return pdPASS;
}
QueueSetHandle_t xQueueCreateSet(UBaseType_t length)
{
    QueueSetHandle_t s = xQueueCreate(length, sizeof(void *));
    if (s)
        s->is_set = true;
    return s;
}
BaseType_t xQueueAddToSet(void *member, QueueSetHandle_t set)
{
    QueueHandle_t q = member;
    if (!q || !set || !set->is_set || !q->length || q->is_set)
        return pdFAIL;
    sf_lock(&q->lock);
    bool ok = !q->used && !q->set;
    if (ok)
        q->set = set;
    sf_unlock(&q->lock);
    return ok;
}
BaseType_t xQueueRemoveFromSet(void *member, QueueSetHandle_t set)
{
    QueueHandle_t q = member;
    if (!q || !set)
        return pdFAIL;
    sf_lock(&q->lock);
    bool ok = !q->used && q->set == set;
    if (ok)
        q->set = NULL;
    sf_unlock(&q->lock);
    return ok;
}
void *xQueueSelectFromSet(QueueSetHandle_t set, TickType_t wait)
{
    void *member = NULL;
    xQueueReceive(set, &member, wait);
    return member;
}
