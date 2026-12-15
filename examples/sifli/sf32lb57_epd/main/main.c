// SPDX-License-Identifier: Apache-2.0
#include "sifli_board.h"
#include "epd_board.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "driver/ledc.h"
#include "freertos/task.h"

static void battery(void)
{
    adc_oneshot_unit_handle_t unit;
    const adc_oneshot_unit_init_cfg_t config = {.unit_id = ADC_UNIT_1};
    const adc_oneshot_chan_cfg_t channel = {.atten = ADC_ATTEN_DB_0, .bitwidth = ADC_BITWIDTH_12};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&config, &unit));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(unit, ADC_CHANNEL_11, &channel));
    int raw;
    ESP_ERROR_CHECK(adc_oneshot_read(unit, ADC_CHANNEL_11, &raw));
    ESP_ERROR_CHECK(adc_oneshot_del_unit(unit));
    ESP_LOGI("board", "VBAT raw %d", raw);
}

#if CONFIG_EPD_PWM_FIXTURE
static void pwm(void)
{
    ledc_timer_config_t timer = {.duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 1000};
    ledc_channel_config_t channel = {.gpio_num = 47, .duty = 256};
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
    ESP_LOGI("board", "Measure PA47 at 1 kHz, 25%% then 75%%, five seconds each");
    vTaskDelay(pdMS_TO_TICKS(5000));
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 768));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
    vTaskDelay(pdMS_TO_TICKS(5000));
    ESP_ERROR_CHECK(ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0));
    timer.deconfigure = true;
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
}
#endif

void app_main(void)
{
    ESP_LOGI("board", "%s", sifli_board()->name);
    epd_touch_power(true);
    const i2c_master_bus_config_t config = {.i2c_port = 1, .sda_io_num = 3, .scl_io_num = 4};
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&config, &bus));
    esp_err_t rc = i2c_master_probe(bus, 0x38, 100);
    ESP_ERROR_CHECK(i2c_del_master_bus(bus));
    epd_touch_power(false);
    ESP_ERROR_CHECK(rc);
    ESP_LOGI("board", "FT5446 probe PASS");
    battery();
#if CONFIG_EPD_PWM_FIXTURE
    pwm();
#endif
}
