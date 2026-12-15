// SPDX-License-Identifier: Apache-2.0
#include "freertos/event_groups.h"
#include "freertos/list.h"
#include <rtthread.h>
#include <stdlib.h>

struct sf_event_group {
    portMUX_TYPE lock;
    List_t blocked;
    EventBits_t bits;
    bool dynamic;
};

EventGroupHandle_t xEventGroupCreate(void)
{
    EventGroupHandle_t g = calloc(1, sizeof(*g));
    if (g) {
        g->dynamic = true;
        vListInitialise(&g->blocked);
    }
    return g;
}

static bool matches(EventBits_t bits, EventBits_t mask, bool all)
{
    return all ? (bits & mask) == mask : (bits & mask) != 0;
}

EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t mask, BaseType_t clear, BaseType_t all,
                                TickType_t wait)
{
    rt_thread_t t = rt_thread_self();
    TimeOut_t start = rt_tick_get();
    sf_lock(&g->lock);
    while (!matches(g->bits, mask, all) && !xTaskCheckForTimeOut(&start, &wait)) {
        t->event_set = mask;
        t->event_info = (all ? RT_EVENT_FLAG_AND : RT_EVENT_FLAG_OR) | (clear ? RT_EVENT_FLAG_CLEAR : 0);
        vTaskPlaceOnEventList(&g->blocked, wait);
        rt_schedule();
        sf_unlock(&g->lock);
        if (!t->event_info)
            return t->event_set;
        sf_lock(&g->lock);
    }
    EventBits_t bits = g->bits;
    if (clear && matches(bits, mask, all))
        g->bits &= ~mask;
    sf_unlock(&g->lock);
    return bits;
}

// Use the same RT-Thread wait fields and timeout removal as native events.
// All satisfied waiters must see the same snapshot before clear-on-exit.
static EventBits_t wake(EventGroupHandle_t g, EventBits_t bits, BaseType_t *woken, bool deleting, bool schedule)
{
    sf_lock(&g->lock);
    g->bits |= bits;
    EventBits_t clear = 0;
    rt_list_t *head = (rt_list_t *)&g->blocked;
    for (rt_list_t *it = head->next; it != head;) {
        rt_thread_t t = rt_list_entry(it, struct rt_thread, tlist);
        it = it->next;
        if (deleting || matches(g->bits, t->event_set, t->event_info & RT_EVENT_FLAG_AND)) {
            if (t->event_info & RT_EVENT_FLAG_CLEAR)
                clear |= t->event_set;
            t->event_set = deleting ? 0 : g->bits;
            t->event_info = 0;
            if (woken && t->current_priority < rt_thread_self()->current_priority)
                *woken = pdTRUE;
            rt_thread_resume(t);
        }
    }
    EventBits_t result = (g->bits &= ~clear);
    sf_unlock(&g->lock);
    if (schedule && !xPortInIsrContext())
        rt_schedule();
    return result;
}
void vEventGroupDelete(EventGroupHandle_t g)
{
    wake(g, 0, NULL, true, true);
    if (g->dynamic)
        free(g);
}
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t bits) { return wake(g, bits, NULL, false, true); }
BaseType_t xEventGroupSetBitsFromISR(EventGroupHandle_t g, EventBits_t bits, BaseType_t *woken)
{
    wake(g, bits, woken, false, false);
    return pdPASS;
}
EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t bits)
{
    sf_lock(&g->lock);
    EventBits_t old = g->bits;
    g->bits &= ~bits;
    sf_unlock(&g->lock);
    return old;
}
EventGroupHandle_t xEventGroupCreateStatic(StaticEventGroup_t *buf)
{
    _Static_assert(sizeof(struct sf_event_group) <= sizeof *buf, "event group storage");
    EventGroupHandle_t g = (void *)buf;
    if (g) {
        *g = (struct sf_event_group){0};
        vListInitialise(&g->blocked);
    }
    return g;
}
EventBits_t xEventGroupSync(EventGroupHandle_t g, EventBits_t set, EventBits_t mask, TickType_t wait)
{
    // Atomically publish this participant and queue it before releasing the interrupt mask.
    sf_lock(&g->lock);
    EventBits_t snapshot = g->bits | set;
    wake(g, set, NULL, false, false);
    if ((snapshot & mask) == mask) {
        g->bits &= ~mask;
        sf_unlock(&g->lock);
        rt_schedule();
        return snapshot;
    }
    rt_thread_t t = rt_thread_self();
    if (!wait) {
        sf_unlock(&g->lock);
        rt_schedule();
        return snapshot;
    }
    t->event_set = mask;
    t->event_info = RT_EVENT_FLAG_AND | RT_EVENT_FLAG_CLEAR;
    vTaskPlaceOnEventList(&g->blocked, wait);
    rt_schedule();
    sf_unlock(&g->lock);
    return t->event_info ? xEventGroupGetBits(g) : t->event_set;
}
