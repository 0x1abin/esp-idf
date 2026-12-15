// SPDX-License-Identifier: Apache-2.0
#include "driver/ledc.h"
#include "driver/gpio.h"
#include "sifli_board.h"
#include <bf0_hal.h>
static uint32_t range, period, hz;
static struct {
    int pin;
    bool used;
    uint32_t duty, live;
} channels[4];
esp_err_t ledc_set_freq(ledc_mode_t mode, ledc_timer_t timer, uint32_t requested)
{
    if (mode || timer || !requested || !range)
        return ESP_ERR_INVALID_ARG;
    uint32_t pclk = HAL_RCC_GetPCLKFreq(CORE_ID_HCPU, 1);
    uint32_t ticks = pclk / requested, div = (ticks + 65534) / 65535;
    if (!div || ticks / div < range)
        return ESP_ERR_NOT_SUPPORTED;
    HAL_RCC_EnableModule(RCC_MOD_ATIM1);
    period = ticks / div;
    hz = pclk / div / period;
    ATIM1->PSC = div - 1;
    ATIM1->ARR = period - 1;
    for (int i = 0; i < 4; i++)
        if (channels[i].used)
            ledc_update_duty(mode, i);
    ATIM1->EGR = ATIM_EGR_UG;
    ATIM1->BDTR |= ATIM_BDTR_MOE;
    ATIM1->CR1 = ATIM_CR1_CEN | ATIM_CR1_ARPE;
    return ESP_OK;
}
esp_err_t ledc_timer_config(const ledc_timer_config_t *c)
{
    if (!c || c->clk_cfg || c->timer_num || c->speed_mode)
        return ESP_ERR_INVALID_ARG;
    for (unsigned i = 0; i < 4; i++)
        if (channels[i].used)
            return ESP_ERR_INVALID_STATE;
    if (c->deconfigure) {
        if (hz)
            ATIM1->CR1 = 0;
        hz = range = 0;
        return ESP_OK;
    }
    if (!c->duty_resolution || c->duty_resolution > 15)
        return ESP_ERR_INVALID_ARG;
    range = 1u << c->duty_resolution;
    esp_err_t rc = ledc_set_freq(0, 0, c->freq_hz);
    if (rc)
        range = 0;
    return rc;
}
esp_err_t ledc_channel_config(const ledc_channel_config_t *c)
{
    if (!c || !range || !GPIO_IS_VALID_GPIO(c->gpio_num) || c->timer_sel || c->speed_mode || c->channel > 3 ||
        c->duty > range)
        return ESP_ERR_INVALID_ARG;
    if (c->hpoint || c->intr_type || c->flags.output_invert)
        return ESP_ERR_NOT_SUPPORTED;
    unsigned i = c->channel;
    uint64_t mask = 1ULL << c->gpio_num;
    if (channels[i].used || sifli_pins_claim(mask))
        return ESP_ERR_INVALID_STATE;
    if (HAL_PIN_Set(PAD_PA00 + c->gpio_num, ATIM1_CH1 + i, PIN_NOPULL, 1)) {
        sifli_pins_release(mask);
        return ESP_ERR_NOT_SUPPORTED;
    }
    channels[i].used = true;
    channels[i].pin = c->gpio_num;
    channels[i].duty = c->duty;
    volatile uint32_t *ccmr = i < 2 ? &ATIM1->CCMR1 : &ATIM1->CCMR2;
    unsigned shift = (i & 1) * 8;
    *ccmr = (*ccmr & ~(0xffu << (16 + shift))) | ((6u << ATIM_CCMR1_OC1M_Pos | ATIM_CCMR1_OC1PE) << shift);
    ledc_update_duty(0, i);
    ATIM1->EGR = ATIM_EGR_UG;
    ATIM1->CCER |= ATIM_CCER_CC1E << (4 * i);
    return ESP_OK;
}
esp_err_t ledc_set_duty(ledc_mode_t m, ledc_channel_t i, uint32_t d)
{
    if (m || i > 3 || !channels[i].used || d > range)
        return ESP_ERR_INVALID_ARG;
    channels[i].duty = d;
    return ESP_OK;
}
esp_err_t ledc_update_duty(ledc_mode_t m, ledc_channel_t i)
{
    if (m || i > 3 || !channels[i].used)
        return ESP_ERR_INVALID_ARG;
    channels[i].live = channels[i].duty;
    volatile uint32_t *ccr[] = {&ATIM1->CCR1, &ATIM1->CCR2, &ATIM1->CCR3, &ATIM1->CCR4};
    *ccr[i] = channels[i].live * period / range;
    return ESP_OK;
}
uint32_t ledc_get_duty(ledc_mode_t m, ledc_channel_t i) { return !m && i < 4 ? channels[i].live : 0; }
uint32_t ledc_get_freq(ledc_mode_t m, ledc_timer_t t) { return !m && !t ? hz : 0; }
esp_err_t ledc_stop(ledc_mode_t m, ledc_channel_t i, uint32_t idle)
{
    if (m || i > 3 || !channels[i].used)
        return ESP_ERR_INVALID_ARG;
    ATIM1->CCER &= ~(ATIM_CCER_CC1E << (4 * i));
    int pin = channels[i].pin;
    HAL_PIN_Set(PAD_PA00 + pin, GPIO_A0 + pin, PIN_NOPULL, 1);
    extern void BSP_GPIO_Set(int, int, int);
    BSP_GPIO_Set(pin, !!idle, 1);
    channels[i].used = false;
    sifli_pins_release(1ULL << pin);
    return ESP_OK;
}
