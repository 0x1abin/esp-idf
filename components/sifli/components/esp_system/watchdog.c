// SPDX-License-Identifier: Apache-2.0
#include "esp_task_wdt.h"
#include <rtthread.h>
#include <rthw.h>
#include <stdlib.h>
static rt_timer_t monitor;
static esp_task_wdt_config_t config;
static struct {
    TaskHandle_t task;
    TickType_t tick;
} entries[16];
static void check(void *arg)
{
    for (unsigned i = 0; i < 16; i++) {
        long irq = rt_hw_interrupt_disable();
        TickType_t now = rt_tick_get();
        bool late = entries[i].task && now - entries[i].tick >= config.timeout_ms;
        if (late)
            entries[i].tick = now;
        rt_hw_interrupt_enable(irq);
        if (late) {
            rt_kprintf("Task watchdog timeout, slot %u\n", i);
            if (config.trigger_panic)
                abort();
        }
    }
}
esp_err_t esp_task_wdt_init(const esp_task_wdt_config_t *c)
{
    if (!c || !c->timeout_ms || c->timeout_ms > INT32_MAX)
        return ESP_ERR_INVALID_ARG;
    if (c->idle_core_mask)
        return ESP_ERR_NOT_SUPPORTED;
    if (monitor)
        return ESP_ERR_INVALID_STATE;
    config = *c;
    monitor = rt_timer_create("watch", check, NULL, c->timeout_ms > 4 ? c->timeout_ms / 4 : 1,
                              RT_TIMER_FLAG_SOFT_TIMER | RT_TIMER_FLAG_PERIODIC);
    if (!monitor)
        return ESP_ERR_NO_MEM;
    if (rt_timer_start(monitor)) {
        rt_timer_delete(monitor);
        monitor = NULL;
        return ESP_FAIL;
    }
    return ESP_OK;
}
esp_err_t esp_task_wdt_deinit(void)
{
    if (!monitor)
        return ESP_ERR_INVALID_STATE;
    for (unsigned i = 0; i < 16; i++)
        if (entries[i].task)
            return ESP_ERR_INVALID_STATE;
    if (rt_timer_delete(monitor))
        return ESP_FAIL;
    monitor = NULL;
    return ESP_OK;
}
static esp_err_t update(TaskHandle_t t, int op)
{
    if (!monitor)
        return ESP_ERR_INVALID_STATE;
    if (!t)
        t = rt_thread_self();
    long irq = rt_hw_interrupt_disable();
    int unused = -1, i = 0;
    for (; i < 16 && entries[i].task != t; i++)
        if (!entries[i].task)
            unused = i;
    esp_err_t result = ESP_OK;
    if (op == 1) {
        if (i < 16)
            result = ESP_ERR_INVALID_ARG;
        else if (unused < 0)
            result = ESP_ERR_NO_MEM;
        else {
            entries[unused].task = t;
            entries[unused].tick = rt_tick_get();
        }
    } else if (i == 16)
        result = ESP_ERR_NOT_FOUND;
    else if (op == 2)
        entries[i].task = NULL;
    else if (op == 3)
        entries[i].tick = rt_tick_get();
    rt_hw_interrupt_enable(irq);
    return result;
}
esp_err_t esp_task_wdt_add(TaskHandle_t t) { return update(t, 1); }
esp_err_t esp_task_wdt_delete(TaskHandle_t t) { return update(t, 2); }
esp_err_t esp_task_wdt_status(TaskHandle_t t) { return update(t, 0); }
esp_err_t esp_task_wdt_reset(void) { return update(NULL, 3); }
