// SPDX-License-Identifier: Apache-2.0
#include "freertos/stream_buffer.h"
#include "freertos/list.h"
#include <rtthread.h>
#include <stdlib.h>
#include <string.h>
struct sf_stream {
    portMUX_TYPE lock;
    List_t read, write;
    size_t start, size, used, trigger;
    uint8_t *data;
    bool dynamic, message;
};
_Static_assert(sizeof(struct sf_stream) <= sizeof(StaticStreamBuffer_t), "stream storage");
StreamBufferHandle_t sf_stream_new(size_t n, size_t trigger, bool msg, uint8_t *data, StaticStreamBuffer_t *buf)
{
    if (!n || trigger > n || (!data) != (!buf) || n > SIZE_MAX - sizeof(struct sf_stream))
        return NULL;
    StreamBufferHandle_t s = buf ? (void *)buf : malloc(sizeof *s + n);
    if (!s)
        return NULL;
    *s = (struct sf_stream){.dynamic = !buf,
                            .data = buf ? data : (uint8_t *)(s + 1),
                            .trigger = trigger ? trigger : 1,
                            .size = n,
                            .message = msg};
    vListInitialise(&s->read);
    vListInitialise(&s->write);
    return s;
}
static void copy(StreamBufferHandle_t s, size_t pos, void *buf, size_t n, bool write)
{
    pos %= s->size;
    size_t a = s->size - pos;
    if (a > n)
        a = n;
    if (write) {
        memcpy(s->data + pos, buf, a);
        memcpy(s->data, (char *)buf + a, n - a);
    } else {
        memcpy(buf, s->data + pos, a);
        memcpy((char *)buf + a, s->data, n - a);
    }
}
static size_t move_bytes(StreamBufferHandle_t s, void *buf, size_t n, TickType_t wait, bool write, BaseType_t *woken)
{
    if (!s || !buf || !n)
        return 0;
    const size_t prefix = s->message ? sizeof(size_t) : 0;
    if (write && prefix && (n > s->size || prefix > s->size - n))
        return 0;
    size_t need = write ? (n > s->size ? s->size : n + prefix) : 1;
    TimeOut_t last = rt_tick_get();
    sf_lock(&s->lock);
    size_t available;
    while ((available = write ? s->size - s->used : s->used) < need && !xTaskCheckForTimeOut(&last, &wait)) {
        vTaskPlaceOnEventList(write ? &s->write : &s->read, wait);
        rt_schedule();
        sf_unlock(&s->lock);
        sf_lock(&s->lock);
    }
    if (!available || (prefix && available < need)) {
        sf_unlock(&s->lock);
        return 0;
    }
    size_t pos = s->start + (write ? s->used : 0);
    if (prefix) {
        size_t len = n;
        copy(s, pos, &len, prefix, write);
        if (len > n) {
            sf_unlock(&s->lock);
            return 0;
        }
        n = len;
    } else if (n > available)
        n = available;
    copy(s, pos + prefix, buf, n, write);
    if (write)
        s->used += n + prefix;
    else {
        s->used -= n + prefix;
        s->start = (s->start + n + prefix) % s->size;
    }
    bool wake = (!write || s->used >= s->trigger) && xTaskRemoveFromEventList(write ? &s->read : &s->write);
    sf_unlock(&s->lock);
    if (wake && woken)
        *woken = pdTRUE;
    if (wake && !xPortInIsrContext())
        rt_schedule();
    return n;
}
size_t xStreamBufferSend(StreamBufferHandle_t s, const void *p, size_t n, TickType_t wait)
{
    return move_bytes(s, (void *)p, n, wait, true, NULL);
}
size_t xStreamBufferReceive(StreamBufferHandle_t s, void *p, size_t n, TickType_t wait)
{
    return move_bytes(s, p, n, wait, false, NULL);
}
size_t xStreamBufferSendFromISR(StreamBufferHandle_t s, const void *p, size_t n, BaseType_t *w)
{
    return move_bytes(s, (void *)p, n, 0, true, w);
}
size_t xStreamBufferReceiveFromISR(StreamBufferHandle_t s, void *p, size_t n, BaseType_t *w)
{
    return move_bytes(s, p, n, 0, false, w);
}
size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t s) { return s->size - s->used; }
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t s) { return s->used; }
size_t xStreamBufferNextMessageLengthBytes(StreamBufferHandle_t s)
{
    size_t n = 0;
    sf_lock(&s->lock);
    if (s->message && s->used)
        copy(s, s->start, &n, sizeof n, false);
    sf_unlock(&s->lock);
    return n;
}
BaseType_t xStreamBufferSetTriggerLevel(StreamBufferHandle_t s, size_t level)
{
    if (level > s->size)
        return pdFAIL;
    s->trigger = level ? level : 1;
    return pdPASS;
}
BaseType_t xStreamBufferReset(StreamBufferHandle_t s)
{
    sf_lock(&s->lock);
    bool ok = listLIST_IS_EMPTY(&s->read) && listLIST_IS_EMPTY(&s->write);
    if (ok)
        s->start = s->used = 0;
    sf_unlock(&s->lock);
    return ok;
}
void vStreamBufferDelete(StreamBufferHandle_t s)
{
    if (s->dynamic)
        free(s);
}
