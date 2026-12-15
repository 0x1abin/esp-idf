// SPDX-License-Identifier: Apache-2.0
#include "esp_adc/adc_cali_scheme.h"
#include <rtthread.h>
#include <bf0_hal.h>
#include <stdlib.h>
struct sf_adc {
    ADC_HandleTypeDef *hw;
    rt_mutex_t lock;
    unsigned channels;
};
struct sf_calibration {
    HAL_ADC_CalibContextTypeDef ctx;
};
static struct sf_adc unit;
static bool used;
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *c, adc_oneshot_unit_handle_t *out)
{
    if (!c || !out)
        return ESP_ERR_INVALID_ARG;
    if (c->unit_id != ADC_UNIT_1 || c->clk_src || c->ulp_mode)
        return ESP_ERR_NOT_SUPPORTED;
    rt_device_t dev = rt_device_find("bat1");
    if (!dev || !dev->user_data)
        return ESP_ERR_NOT_FOUND;
    if (__atomic_test_and_set(&used, __ATOMIC_ACQUIRE))
        return ESP_ERR_INVALID_STATE;
    unit = (struct sf_adc){.hw = dev->user_data, .lock = rt_mutex_create("adc", RT_IPC_FLAG_PRIO)};
    if (!unit.lock) {
        used = false;
        return ESP_ERR_NO_MEM;
    }
    *out = &unit;
    return ESP_OK;
}
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t u, adc_channel_t ch, const adc_oneshot_chan_cfg_t *c)
{
    if (!used || u != &unit || !c || ch > ADC_CHANNEL_11)
        return ESP_ERR_INVALID_ARG;
    if (c->atten != ADC_ATTEN_DB_0 || (c->bitwidth && c->bitwidth != ADC_BITWIDTH_12))
        return ESP_ERR_NOT_SUPPORTED;
    u->channels |= 1u << ch;
    return ESP_OK;
}
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t u, adc_channel_t ch, int *out)
{
    if (!used || u != &unit || !out || ch > ADC_CHANNEL_11 || !(u->channels & (1u << ch)))
        return ESP_ERR_INVALID_ARG;
    if (rt_mutex_take(u->lock, 100))
        return ESP_ERR_TIMEOUT;
    ADC_ChannelConfTypeDef cfg = {.Channel = ch, .pchnl_sel = ch, .slot_en = 1};
    HAL_StatusTypeDef rc = HAL_ADC_ConfigChannel(u->hw, &cfg);
    if (rc == HAL_OK)
        rc = HAL_ADC_Start(u->hw);
    if (rc == HAL_OK)
        rc = HAL_ADC_PollForConversion(u->hw, 100);
    if (rc == HAL_OK)
        *out = HAL_ADC_GetValue(u->hw, ch);
    HAL_ADC_Stop(u->hw);
    rt_mutex_release(u->lock);
    return rc == HAL_OK ? ESP_OK : rc == HAL_TIMEOUT ? ESP_ERR_TIMEOUT : ESP_FAIL;
}
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t u)
{
    if (!used || u != &unit)
        return ESP_ERR_INVALID_ARG;
    rt_mutex_delete(u->lock);
    __atomic_clear(&used, __ATOMIC_RELEASE);
    return ESP_OK;
}
esp_err_t adc_cali_create_scheme_line_fitting(const adc_cali_line_fitting_config_t *c, adc_cali_handle_t *out)
{
    if (!out || !c)
        return ESP_ERR_INVALID_ARG;
    if (c->unit_id || c->atten || (c->bitwidth && c->bitwidth != 12))
        return ESP_ERR_NOT_SUPPORTED;
    adc_cali_handle_t h = malloc(sizeof *h);
    if (!h)
        return ESP_ERR_NO_MEM;
    if (HAL_ADC_CalibLoad(NULL, &h->ctx, HAL_ADC_CALIB_SOURCE_BSP, HAL_ADC_CALIB_F_INIT) != HAL_OK) {
        free(h);
        return ESP_ERR_NOT_SUPPORTED;
    }
    *out = h;
    return ESP_OK;
}
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t h, int raw, int *mv)
{
    if (!h || !mv || raw < 0 || raw > 4095)
        return ESP_ERR_INVALID_ARG;
    *mv = (int)HAL_ADC_RegToVoltageFloat(raw, &h->ctx);
    return ESP_OK;
}
esp_err_t adc_cali_chan_raw_to_voltage(adc_cali_handle_t h, adc_channel_t ch, int raw, int *mv)
{
    return ch > ADC_CHANNEL_11 ? ESP_ERR_INVALID_ARG : adc_cali_raw_to_voltage(h, raw, mv);
}
esp_err_t adc_cali_delete_scheme_line_fitting(adc_cali_handle_t h)
{
    if (!h)
        return ESP_ERR_INVALID_ARG;
    free(h);
    return ESP_OK;
}
