// SPDX-License-Identifier: Apache-2.0
#include "driver/gptimer.h"
#include <rtthread.h>
#include <rthw.h>
#include <bf0_hal.h>
static struct sf_timer_hw {
    uint64_t base;
    uint32_t hz;
    bool enabled, running, armed;
    gptimer_alarm_config_t alarm;
    gptimer_alarm_cb_t cb;
    void *arg;
} timer;
static uint64_t now(void)
{
    unsigned count = GPTIM2->CNT;
    if (GPTIM2->SR & GPT_SR_UIF)
        return timer.base + 65536 + GPTIM2->CNT;
    return timer.base + count;
}
static void arm(void)
{
    GPTIM2->DIER = GPT_DIER_UIE;
    if (timer.armed) {
        GPTIM2->CCR1 = timer.alarm.alarm_count & 0xffff;
        GPTIM2->SR = ~GPT_SR_CC1IF;
        GPTIM2->DIER |= GPT_DIER_CC1IE;
        if (timer.running && now() >= timer.alarm.alarm_count)
            NVIC_SetPendingIRQ(GPTIM2_IRQn);
    }
}
static void set_count(uint64_t count)
{
    timer.base = count & ~UINT64_C(65535);
    GPTIM2->CNT = count & 65535;
    GPTIM2->SR = 0;
}
void GPTIM2_IRQHandler(void)
{
    rt_interrupt_enter();
    uint32_t sr = GPTIM2->SR;
    GPTIM2->SR = ~sr;
    if (sr & GPT_SR_UIF)
        timer.base += 65536;
    uint64_t n = now();
    if (timer.running && timer.armed && n >= timer.alarm.alarm_count) {
        gptimer_alarm_event_data_t event = {n, timer.alarm.alarm_count};
        timer.armed = timer.alarm.flags.auto_reload_on_alarm;
        if (timer.armed)
            set_count(timer.alarm.reload_count + n - event.alarm_value);
        arm();
        if (timer.cb && timer.cb(&timer, &event, timer.arg))
            rt_schedule();
    }
    rt_interrupt_leave();
}
esp_err_t gptimer_new_timer(const gptimer_config_t *c, gptimer_handle_t *out)
{
    if (!c || !out || !c->resolution_hz)
        return ESP_ERR_INVALID_ARG;
    // On SF32LB57 GPTIM2 and BTIM2 use the fixed clock, independent of GPTIM1's PCLK.
    const uint32_t source_hz = FIXED_GPTBTIM_SRC_CLK;
    if (c->clk_src || c->direction != GPTIMER_COUNT_UP || c->flags.allow_pd || c->flags.intr_shared ||
        c->intr_priority || source_hz % c->resolution_hz || source_hz / c->resolution_hz > 65536)
        return ESP_ERR_NOT_SUPPORTED;
    long irq = rt_hw_interrupt_disable();
    if (timer.hz) {
        rt_hw_interrupt_enable(irq);
        return ESP_ERR_NOT_FOUND;
    }
    timer = (struct sf_timer_hw){.hz = c->resolution_hz};
    rt_hw_interrupt_enable(irq);
    HAL_RCC_EnableModule(RCC_MOD_GPTIM2);
    GPTIM2->CR1 = 0;
    GPTIM2->PSC = source_hz / timer.hz - 1;
    GPTIM2->ARR = 65535;
    GPTIM2->EGR = GPT_EGR_UG;
    set_count(0);
    arm();
    HAL_NVIC_SetPriority(GPTIM2_IRQn, 5, 0);
    *out = &timer;
    return ESP_OK;
}
esp_err_t gptimer_register_event_callbacks(gptimer_handle_t t, const gptimer_event_callbacks_t *cb, void *arg)
{
    if (t != &timer || !cb)
        return ESP_ERR_INVALID_ARG;
    if (t->enabled)
        return ESP_ERR_INVALID_STATE;
    t->cb = cb->on_alarm;
    t->arg = arg;
    return ESP_OK;
}
esp_err_t gptimer_enable(gptimer_handle_t t)
{
    if (t != &timer || !t->hz || t->enabled)
        return ESP_ERR_INVALID_STATE;
    t->enabled = true;
    HAL_NVIC_EnableIRQ(GPTIM2_IRQn);
    return ESP_OK;
}
esp_err_t gptimer_disable(gptimer_handle_t t)
{
    if (t != &timer || !t->enabled || t->running)
        return ESP_ERR_INVALID_STATE;
    HAL_NVIC_DisableIRQ(GPTIM2_IRQn);
    t->enabled = false;
    return ESP_OK;
}
esp_err_t gptimer_del_timer(gptimer_handle_t t)
{
    if (t != &timer || !t->hz || t->enabled)
        return ESP_ERR_INVALID_STATE;
    GPTIM2->DIER = 0;
    HAL_RCC_DisableModule(RCC_MOD_GPTIM2);
    t->hz = 0;
    return ESP_OK;
}
esp_err_t gptimer_start(gptimer_handle_t t)
{
    if (t != &timer || !t->enabled || t->running)
        return ESP_ERR_INVALID_STATE;
    long irq = rt_hw_interrupt_disable();
    t->running = true;
    GPTIM2->CR1 = GPT_CR1_CEN;
    arm();
    rt_hw_interrupt_enable(irq);
    return ESP_OK;
}
esp_err_t gptimer_stop(gptimer_handle_t t)
{
    if (t != &timer || !t->running)
        return ESP_ERR_INVALID_STATE;
    GPTIM2->CR1 = 0;
    t->running = false;
    return ESP_OK;
}
esp_err_t gptimer_get_resolution(gptimer_handle_t t, uint32_t *out)
{
    if (t != &timer || !out)
        return ESP_ERR_INVALID_ARG;
    *out = t->hz;
    return ESP_OK;
}
esp_err_t gptimer_get_raw_count(gptimer_handle_t t, uint64_t *out)
{
    if (t != &timer || !out)
        return ESP_ERR_INVALID_ARG;
    long irq = rt_hw_interrupt_disable();
    *out = now();
    rt_hw_interrupt_enable(irq);
    return ESP_OK;
}
esp_err_t gptimer_set_raw_count(gptimer_handle_t t, uint64_t n)
{
    if (t != &timer)
        return ESP_ERR_INVALID_ARG;
    long irq = rt_hw_interrupt_disable();
    set_count(n);
    arm();
    rt_hw_interrupt_enable(irq);
    return ESP_OK;
}
esp_err_t gptimer_set_alarm_action(gptimer_handle_t t, const gptimer_alarm_config_t *c)
{
    if (t != &timer || (c && c->flags.auto_reload_on_alarm && c->reload_count >= c->alarm_count))
        return ESP_ERR_INVALID_ARG;
    long irq = rt_hw_interrupt_disable();
    t->armed = c != NULL;
    if (c)
        t->alarm = *c;
    arm();
    rt_hw_interrupt_enable(irq);
    return ESP_OK;
}
