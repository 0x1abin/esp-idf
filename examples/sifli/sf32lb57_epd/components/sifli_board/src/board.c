// SPDX-License-Identifier: Apache-2.0
#include "sifli_board.h"
#include "epd_board.h"
#include "bsp_board.h"
#include "bsp_tf_card.h"
#include "bsp_wifi_power.h"

extern void BSP_TP_PowerUp(void);
extern void BSP_TP_PowerDown(void);
void sifli_board_init(void)
{
#ifdef CONFIG_EPD_ENABLE_TOUCH
    epd_touch_power(true);
#endif
}
void epd_touch_power(bool on)
{
    if (on)
        BSP_TP_PowerUp();
    else
        BSP_TP_PowerDown();
}
#ifdef BSP_USING_SDMMC1
static bool radio_off(void) { return !HAL_GPIO_ReadPin(hwp_gpio1, 8) && !HAL_GPIO_ReadPin(hwp_gpio1, 9); }
static const sifli_slot_t radio = {
    .pins = 0x3ff00ULL, .supply = bsp_wifi_set_supply, .bus_connect = bsp_wifi_connect_bus, .off = radio_off};
#endif
#ifdef BSP_USING_SDMMC2
static bool inserted(void) { return HAL_GPIO_ReadPin(hwp_gpio1, BSP_TF_DETECT_PIN) == GPIO_PIN_RESET; }
static const sifli_slot_t tf = {.pins = 0xffULL << 45,
                                .supply = bsp_tf_card_set_power,
                                .bus_connect = bsp_tf_card_connect_bus,
                                .present = inserted};
#endif
const sifli_board_t *sifli_board(void)
{
    static const sifli_board_t board = {
        .name = "EPD GYD7N6 V1.1",
        // Touch reset, IRQ and supply, charger, EPD bus, PMIC and amplifier.
        .reserved = (3ULL << 1) | (7ULL << 5) | (0x3ffULL << 24) | (0xffULL << 37) | (3ULL << 53) | (1ULL << 57),
#ifdef BSP_USING_SDMMC1
        .wifi = &radio,
#endif
#ifdef BSP_USING_SDMMC2
        .sd = &tf,
#endif
    };
    return &board;
}
