// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "adc_oneshot.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct sf_calibration *adc_cali_handle_t;
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t, int, int *);
esp_err_t adc_cali_chan_raw_to_voltage(adc_cali_handle_t, adc_channel_t, int, int *);
#ifdef __cplusplus
}
#endif
