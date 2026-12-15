// SPDX-License-Identifier: Apache-2.0
#include "freertos/timers.h"
#include <rtthread.h>
#include <stdlib.h>

struct sf_timer {
    struct rt_timer timer;
    TimerCallbackFunction_t callback;
    void *id;
    bool dynamic;
};
static void fire(void *arg)
{
    TimerHandle_t t = arg;
    t->callback(t);
}
TimerHandle_t xTimerCreateStatic(const char *name, TickType_t period, BaseType_t repeat, void *id,
                                 TimerCallbackFunction_t cb, StaticTimer_t *storage)
{
    if (!period || period > INT32_MAX || !cb)
        return NULL;
    TimerHandle_t t = (void *)storage;
    if (t) {
        t->dynamic = false;
        t->id = id;
        t->callback = cb;
        rt_timer_init(&t->timer, name ? name : "timer", fire, t, period,
                      RT_TIMER_FLAG_SOFT_TIMER | (repeat ? RT_TIMER_FLAG_PERIODIC : RT_TIMER_FLAG_ONE_SHOT));
    }
    return t;
}
// RT-Thread operates synchronously, without a timer command queue.
BaseType_t xTimerStart(TimerHandle_t t, TickType_t wait) { return rt_timer_start(&t->timer) == RT_EOK; }
BaseType_t xTimerStop(TimerHandle_t t, TickType_t wait)
{
    return rt_timer_stop(&t->timer) == RT_EOK || !xTimerIsTimerActive(t);
}
BaseType_t xTimerDelete(TimerHandle_t t, TickType_t wait)
{
    if (rt_timer_detach(&t->timer) != RT_EOK)
        return pdFAIL;
    if (t->dynamic)
        free(t);
    return pdPASS;
}
BaseType_t xTimerChangePeriod(TimerHandle_t t, TickType_t period, TickType_t wait)
{
    if (!period || period > INT32_MAX || rt_timer_control(&t->timer, RT_TIMER_CTRL_SET_TIME, &period) != RT_EOK)
        return pdFAIL;
    return xTimerStart(t, wait);
}
BaseType_t xTimerIsTimerActive(TimerHandle_t t)
{
    rt_uint32_t state;
    rt_timer_control(&t->timer, RT_TIMER_CTRL_GET_STATE, &state);
    return state == RT_TIMER_FLAG_ACTIVATED;
}
void *pvTimerGetTimerID(TimerHandle_t t) { return t->id; }
void vTimerSetTimerID(TimerHandle_t t, void *id) { t->id = id; }
#include "freertos/task.h"
_Static_assert(sizeof(struct sf_timer) <= sizeof(StaticTimer_t), "timer storage");
TimerHandle_t xTimerCreate(const char *name, TickType_t period, BaseType_t repeat, void *id, TimerCallbackFunction_t cb)
{
    StaticTimer_t *buf = malloc(sizeof *buf);
    TimerHandle_t t = xTimerCreateStatic(name, period, repeat, id, cb, buf);
    if (t)
        t->dynamic = true;
    else
        free(buf);
    return t;
}
struct call {
    PendedFunction_t fn;
    void *arg;
    uint32_t value;
};
static QueueHandle_t calls;
static void worker(void *unused)
{
    struct call call;
    for (;;)
        if (xQueueReceive(calls, &call, portMAX_DELAY))
            call.fn(call.arg, call.value);
}
static int setup_calls(void)
{
    calls = xQueueCreate(16, sizeof(struct call));
    if (!calls)
        return -RT_ENOMEM;
    if (!xTaskCreate(worker, "defer", 2048, NULL, 18, NULL)) {
        vQueueDelete(calls);
        calls = NULL;
        return -RT_ENOMEM;
    }
    return RT_EOK;
}
INIT_APP_EXPORT(setup_calls);
BaseType_t xTimerPendFunctionCall(PendedFunction_t fn, void *arg, uint32_t v, TickType_t wait)
{
    struct call c = {fn, arg, v};
    return fn && calls && xQueueSend(calls, &c, wait);
}
BaseType_t xTimerPendFunctionCallFromISR(PendedFunction_t fn, void *arg, uint32_t v, BaseType_t *w)
{
    struct call c = {fn, arg, v};
    return fn && calls && xQueueSendFromISR(calls, &c, w);
}
static void start(void *p, uint32_t v) { xTimerStart(p, 0); }
static void stop(void *p, uint32_t v) { xTimerStop(p, 0); }
static void change(void *p, uint32_t v) { xTimerChangePeriod(p, v, 0); }
BaseType_t xTimerStartFromISR(TimerHandle_t t, BaseType_t *w) { return xTimerPendFunctionCallFromISR(start, t, 0, w); }
BaseType_t xTimerStopFromISR(TimerHandle_t t, BaseType_t *w) { return xTimerPendFunctionCallFromISR(stop, t, 0, w); }
BaseType_t xTimerChangePeriodFromISR(TimerHandle_t t, TickType_t v, BaseType_t *w)
{
    return xTimerPendFunctionCallFromISR(change, t, v, w);
}
