// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint64_t pins;
    void (*supply)(bool on);
    void (*bus_connect)(void);
    bool (*off)(void);     // SDIO radio only
    bool (*present)(void); // removable storage only
} sifli_slot_t;
typedef struct {
    const char *name;
    uint64_t reserved;
    const sifli_slot_t *wifi;
    const sifli_slot_t *sd;
} sifli_board_t;
const sifli_board_t *sifli_board(void);
void sifli_board_init(void);
// A slot with only partial wiring must never reach the power sequence.
const sifli_slot_t *sifli_wifi_slot(void);
esp_err_t sifli_pins_claim(uint64_t pins);
void sifli_pins_release(uint64_t pins);
#ifdef __cplusplus
}
#endif
