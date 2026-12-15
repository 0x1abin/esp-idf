// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef enum { LEDC_LOW_SPEED_MODE } ledc_mode_t;
typedef enum { LEDC_TIMER_0 } ledc_timer_t;
typedef enum { LEDC_CHANNEL_0, LEDC_CHANNEL_1, LEDC_CHANNEL_2, LEDC_CHANNEL_3 } ledc_channel_t;
typedef enum {
    LEDC_TIMER_1_BIT = 1,
    LEDC_TIMER_2_BIT = 2,
    LEDC_TIMER_3_BIT = 3,
    LEDC_TIMER_4_BIT = 4,
    LEDC_TIMER_5_BIT = 5,
    LEDC_TIMER_6_BIT = 6,
    LEDC_TIMER_7_BIT = 7,
    LEDC_TIMER_8_BIT = 8,
    LEDC_TIMER_9_BIT = 9,
    LEDC_TIMER_10_BIT = 10,
    LEDC_TIMER_11_BIT = 11,
    LEDC_TIMER_12_BIT = 12,
    LEDC_TIMER_13_BIT = 13,
    LEDC_TIMER_14_BIT = 14,
    LEDC_TIMER_15_BIT = 15
} ledc_timer_bit_t;
#define LEDC_AUTO_CLK 0
#define LEDC_INTR_DISABLE 0
typedef struct {
    ledc_mode_t speed_mode;
    ledc_timer_bit_t duty_resolution;
    ledc_timer_t timer_num;
    uint32_t freq_hz;
    int clk_cfg;
    bool deconfigure;
} ledc_timer_config_t;
typedef struct {
    int gpio_num;
    ledc_mode_t speed_mode;
    ledc_channel_t channel;
    int intr_type;
    ledc_timer_t timer_sel;
    uint32_t duty;
    int hpoint;
    struct {
        unsigned output_invert : 1;
    } flags;
} ledc_channel_config_t;
esp_err_t ledc_timer_config(const ledc_timer_config_t *);
esp_err_t ledc_channel_config(const ledc_channel_config_t *);
esp_err_t ledc_set_duty(ledc_mode_t, ledc_channel_t, uint32_t);
esp_err_t ledc_update_duty(ledc_mode_t, ledc_channel_t);
uint32_t ledc_get_duty(ledc_mode_t, ledc_channel_t);
uint32_t ledc_get_freq(ledc_mode_t, ledc_timer_t);
esp_err_t ledc_set_freq(ledc_mode_t, ledc_timer_t, uint32_t);
esp_err_t ledc_stop(ledc_mode_t, ledc_channel_t, uint32_t);
#ifdef __cplusplus
}
#endif
