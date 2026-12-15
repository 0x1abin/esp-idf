// SPDX-License-Identifier: Apache-2.0
#include "driver/gpio.h"
#include "sifli_board.h"
#include <rtthread.h>
#include <rtdevice.h>
#include <bf0_hal.h>
#undef GPIO_MODE_INPUT
#undef GPIO_MODE_OUTPUT
#undef GPIO_MODE_OUTPUT_OD

static struct {
    gpio_mode_t mode;
    gpio_pull_mode_t pull;
    gpio_int_type_t irq;
    gpio_isr_t handler;
    void *arg;
} pins[GPIO_NUM_MAX];
static bool service;
static esp_err_t setup(int p, gpio_mode_t mode, gpio_pull_mode_t pull)
{
    bool bidirectional = mode == GPIO_MODE_INPUT_OUTPUT || mode == GPIO_MODE_INPUT_OUTPUT_OD;
    if (mode == GPIO_MODE_INPUT_OUTPUT)
        mode = GPIO_MODE_OUTPUT;
    if (mode == GPIO_MODE_INPUT_OUTPUT_OD)
        mode = GPIO_MODE_OUTPUT_OD;
    if (mode != GPIO_MODE_INPUT && mode != GPIO_MODE_OUTPUT && mode != GPIO_MODE_OUTPUT_OD && mode != GPIO_MODE_DISABLE)
        return ESP_ERR_NOT_SUPPORTED;
    if (pull == GPIO_PULLUP_PULLDOWN)
        return ESP_ERR_NOT_SUPPORTED;
    if (!pins[p].mode && sifli_pins_claim(1ULL << p))
        return ESP_ERR_INVALID_STATE;
    int flags = pull == GPIO_PULLUP_ONLY ? PIN_PULLUP : pull == GPIO_PULLDOWN_ONLY ? PIN_PULLDOWN : PIN_NOPULL;
    if (HAL_PIN_Set(PAD_PA00 + p, GPIO_A0 + p, flags, 1)) {
        if (!pins[p].mode)
            sifli_pins_release(1ULL << p);
        return ESP_FAIL;
    }
    rt_pin_mode(p, mode == GPIO_MODE_OUTPUT      ? PIN_MODE_OUTPUT
                   : mode == GPIO_MODE_OUTPUT_OD ? PIN_MODE_OUTPUT_OD
                   : pull == GPIO_PULLUP_ONLY    ? PIN_MODE_INPUT_PULLUP
                   : pull == GPIO_PULLDOWN_ONLY  ? PIN_MODE_INPUT_PULLDOWN
                                                 : PIN_MODE_INPUT);
    if (bidirectional) {
        PIN_ModeTypeDef io = pull == GPIO_PULLUP_ONLY     ? PIN_DIGITAL_IO_PULLUP
                             : pull == GPIO_PULLDOWN_ONLY ? PIN_DIGITAL_IO_PULLDOWN
                                                          : PIN_DIGITAL_IO_NORMAL;
        if (HAL_PIN_SetMode(PAD_PA00 + p, 1, io)) {
            if (!pins[p].mode)
                sifli_pins_release(1ULL << p);
            return ESP_FAIL;
        }
        mode = mode == GPIO_MODE_OUTPUT ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT_OUTPUT_OD;
    }
    pins[p].mode = mode;
    pins[p].pull = pull;
    if (!mode)
        sifli_pins_release(1ULL << p);
    return ESP_OK;
}
esp_err_t gpio_set_direction(int p, gpio_mode_t mode)
{
    if (!GPIO_IS_VALID_GPIO(p))
        return ESP_ERR_INVALID_ARG;
    return setup(p, mode, pins[p].mode ? pins[p].pull : GPIO_FLOATING);
}
esp_err_t gpio_reset_pin(int p)
{
    if (!GPIO_IS_VALID_GPIO(p))
        return ESP_ERR_INVALID_ARG;
    if (pins[p].handler)
        gpio_isr_handler_remove(p);
    pins[p].irq = GPIO_INTR_DISABLE;
    return setup(p, GPIO_MODE_DISABLE, GPIO_FLOATING);
}
esp_err_t gpio_set_pull_mode(int p, gpio_pull_mode_t pull)
{
    if (!GPIO_IS_VALID_GPIO(p) || (unsigned)pull > GPIO_FLOATING)
        return ESP_ERR_INVALID_ARG;
    return setup(p, pins[p].mode, pull);
}
esp_err_t gpio_set_level(int p, uint32_t value)
{
    if (!GPIO_IS_VALID_GPIO(p))
        return ESP_ERR_INVALID_ARG;
    if (!pins[p].mode || pins[p].mode == GPIO_MODE_INPUT)
        return ESP_ERR_INVALID_STATE;
    rt_pin_write(p, !!value);
    return ESP_OK;
}
int gpio_get_level(int p) { return GPIO_IS_VALID_GPIO(p) ? rt_pin_read(p) : 0; }
esp_err_t gpio_config(const gpio_config_t *c)
{
    if (!c || !c->pin_bit_mask || c->pin_bit_mask >> GPIO_NUM_MAX)
        return ESP_ERR_INVALID_ARG;
    if (c->pull_up_en && c->pull_down_en)
        return ESP_ERR_NOT_SUPPORTED;
    for (int p = 0; p < GPIO_NUM_MAX; p++) {
        if (!(c->pin_bit_mask & (1ULL << p)))
            continue;
        esp_err_t e = setup(p, c->mode,
                            c->pull_up_en     ? GPIO_PULLUP_ONLY
                            : c->pull_down_en ? GPIO_PULLDOWN_ONLY
                                              : GPIO_FLOATING);
        if (e)
            return e;
        if ((e = gpio_set_intr_type(p, c->intr_type)))
            return e;
    }
    return ESP_OK;
}
esp_err_t gpio_install_isr_service(int flags)
{
    if (flags)
        return ESP_ERR_NOT_SUPPORTED;
    if (service)
        return ESP_ERR_INVALID_STATE;
    service = true;
    return ESP_OK;
}
void gpio_uninstall_isr_service(void)
{
    for (int p = 0; p < GPIO_NUM_MAX; p++)
        if (pins[p].handler)
            gpio_isr_handler_remove(p);
    service = false;
}
static esp_err_t enable(int p, int value)
{
    if (!GPIO_IS_VALID_GPIO(p))
        return ESP_ERR_INVALID_ARG;
    if (!pins[p].handler)
        return ESP_ERR_INVALID_STATE;
    return rt_pin_irq_enable(p, value) == RT_EOK ? ESP_OK : ESP_FAIL;
}
esp_err_t gpio_intr_enable(int p) { return enable(p, PIN_IRQ_ENABLE); }
esp_err_t gpio_intr_disable(int p) { return enable(p, PIN_IRQ_DISABLE); }
esp_err_t gpio_isr_handler_remove(int p)
{
    if (!GPIO_IS_VALID_GPIO(p))
        return ESP_ERR_INVALID_ARG;
    if (!pins[p].handler)
        return ESP_ERR_INVALID_STATE;
    if (gpio_intr_disable(p) != ESP_OK || rt_pin_detach_irq(p) != RT_EOK)
        return ESP_FAIL;
    pins[p].handler = NULL;
    return ESP_OK;
}
esp_err_t gpio_isr_handler_add(int p, gpio_isr_t fn, void *arg)
{
    static const int modes[] = {0,
                                PIN_IRQ_MODE_RISING,
                                PIN_IRQ_MODE_FALLING,
                                PIN_IRQ_MODE_RISING_FALLING,
                                PIN_IRQ_MODE_LOW_LEVEL,
                                PIN_IRQ_MODE_HIGH_LEVEL};
    if (!GPIO_IS_VALID_GPIO(p) || !fn)
        return ESP_ERR_INVALID_ARG;
    if (!service || !pins[p].mode || !pins[p].irq)
        return ESP_ERR_INVALID_STATE;
    if (pins[p].handler && gpio_isr_handler_remove(p) != ESP_OK)
        return ESP_FAIL;
    if (rt_pin_attach_irq(p, modes[pins[p].irq], fn, arg) != RT_EOK)
        return ESP_FAIL;
    pins[p].handler = fn;
    pins[p].arg = arg;
    return gpio_intr_enable(p);
}
esp_err_t gpio_set_intr_type(int p, gpio_int_type_t type)
{
    if (!GPIO_IS_VALID_GPIO(p) || (unsigned)type > GPIO_INTR_HIGH_LEVEL)
        return ESP_ERR_INVALID_ARG;
    pins[p].irq = type;
    if (!pins[p].handler)
        return ESP_OK;
    if (!type)
        return gpio_intr_disable(p);
    return gpio_isr_handler_add(p, pins[p].handler, pins[p].arg);
}
