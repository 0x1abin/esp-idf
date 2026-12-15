// SPDX-License-Identifier: Apache-2.0
#include "sifli_board.h"
#include <stddef.h>
#include <rtthread.h>
#include <rthw.h>
static uint64_t occupied;
esp_err_t sifli_pins_claim(uint64_t mask)
{
    if (!mask || mask >> 58)
        return ESP_ERR_INVALID_ARG;
    long irq = rt_hw_interrupt_disable();
    bool conflict = (mask & (occupied | sifli_board()->reserved)) != 0;
    if (!conflict)
        occupied |= mask;
    rt_hw_interrupt_enable(irq);
    return conflict ? ESP_ERR_INVALID_STATE : ESP_OK;
}
void sifli_pins_release(uint64_t mask)
{
    long irq = rt_hw_interrupt_disable();
    occupied &= ~mask;
    rt_hw_interrupt_enable(irq);
}

const sifli_slot_t *sifli_wifi_slot(void)
{
#if defined(BSP_USING_SDMMC1) && defined(AIC8800_RTOS_WIRELESS_PWR_GPIO) && AIC8800_RTOS_WIRELESS_PWR_GPIO >= 0 &&     \
    AIC8800_RTOS_WIRELESS_PWR_GPIO < 58
    const sifli_board_t *board = sifli_board();
    const sifli_slot_t *slot = board->wifi;
    if (slot && slot->supply && slot->off && slot->bus_connect &&
        (slot->pins & (1ULL << AIC8800_RTOS_WIRELESS_PWR_GPIO)) && !(slot->pins & board->reserved))
        return slot;
#endif
    return NULL;
}
