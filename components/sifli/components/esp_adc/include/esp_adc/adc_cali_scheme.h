// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "adc_cali.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED 1
typedef struct {
    adc_unit_t unit_id;
    adc_atten_t atten;
    adc_bitwidth_t bitwidth;
    uint32_t default_vref;
} adc_cali_line_fitting_config_t;
esp_err_t adc_cali_create_scheme_line_fitting(const adc_cali_line_fitting_config_t *, adc_cali_handle_t *);
esp_err_t adc_cali_delete_scheme_line_fitting(adc_cali_handle_t);
#ifdef __cplusplus
}
#endif
