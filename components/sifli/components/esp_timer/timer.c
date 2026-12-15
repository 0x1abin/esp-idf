// SPDX-License-Identifier: Apache-2.0
#include "esp_timer.h"
#include "esp_timer_impl.h"
#include <rtthread.h>
#include <rthw.h>
#include <bf0_hal.h>

static uint64_t epoch;
static uint64_t alarm_us = UINT64_MAX;
static intr_handler_t dispatch;

esp_err_t esp_timer_impl_early_init(void)
{
    HAL_RCC_EnableModule(RCC_MOD_GPTIM1);
    GPTIM1->CR1 = 0;
    GPTIM1->PSC = HAL_RCC_GetPCLKFreq(CORE_ID_HCPU, 1) / 1000000 - 1;
    GPTIM1->ARR = 0xffff;
    GPTIM1->EGR = GPT_EGR_UG;
    GPTIM1->SR = 0;
    GPTIM1->DIER = GPT_DIER_UIE;
    HAL_NVIC_SetPriority(GPTIM1_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(GPTIM1_IRQn);
    GPTIM1->CR1 = GPT_CR1_CEN;
    return ESP_OK;
}

static uint64_t now_locked(void)
{
    uint32_t count = GPTIM1->CNT;
    if (GPTIM1->SR & GPT_SR_UIF) {
        return epoch + 65536 + GPTIM1->CNT;
    }
    return epoch + count;
}

int64_t esp_timer_impl_get_time(void)
{
    long level = rt_hw_interrupt_disable();
    int64_t us = now_locked();
    rt_hw_interrupt_enable(level);
    return us;
}

int64_t esp_timer_get_time(void) { return esp_timer_impl_get_time(); }
uint64_t esp_timer_impl_get_min_period_us(void) { return 50; }
esp_err_t esp_timer_impl_init(intr_handler_t handler)
{
    dispatch = handler;
    return ESP_OK;
}

void esp_timer_impl_deinit(void)
{
    GPTIM1->DIER = GPT_DIER_UIE;
    dispatch = NULL;
}

void esp_timer_impl_set_alarm_id(uint64_t timestamp, unsigned id)
{
    long level = rt_hw_interrupt_disable();
    alarm_us = timestamp;
    GPTIM1->DIER = GPT_DIER_UIE;
    if (timestamp != UINT64_MAX) {
        GPTIM1->CCR1 = timestamp & 0xffff;
        GPTIM1->SR = ~GPT_SR_CC1IF;
        GPTIM1->DIER |= GPT_DIER_CC1IE;
        if (now_locked() >= timestamp) {
            NVIC_SetPendingIRQ(GPTIM1_IRQn);
        }
    }
    rt_hw_interrupt_enable(level);
}

void GPTIM1_IRQHandler(void)
{
    rt_interrupt_enter();
    long level = rt_hw_interrupt_disable();
    uint32_t status = GPTIM1->SR;
    GPTIM1->SR = ~status;
    if (status & GPT_SR_UIF) {
        epoch += 65536;
    }
    bool due = dispatch && now_locked() >= alarm_us;
    if (due) {
        GPTIM1->DIER = GPT_DIER_UIE;
        alarm_us = UINT64_MAX;
    }
    rt_hw_interrupt_enable(level);
    if (due) {
        dispatch(NULL);
    }
    rt_interrupt_leave();
}
