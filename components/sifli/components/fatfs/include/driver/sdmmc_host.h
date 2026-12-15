// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
#define SDMMC_HOST_SLOT_1 1
#define SDMMC_FREQ_DEFAULT 20000
#define SDMMC_FREQ_HIGHSPEED 40000
typedef struct {
    int slot, max_freq_khz;
    unsigned flags;
    float io_voltage;
    size_t unaligned_multi_block_rw_max_chunk_size;
} sdmmc_host_t;
typedef struct {
    unsigned width, flags;
} sdmmc_slot_config_t;
#define SDMMC_SLOT_FLAG_INTERNAL_PULLUP 1
#define SDMMC_HOST_DEFAULT() {.slot = SDMMC_HOST_SLOT_1, .max_freq_khz = SDMMC_FREQ_DEFAULT, .io_voltage = 3.3f}
#define SDMMC_SLOT_CONFIG_DEFAULT() {.width = 4}
esp_err_t sdmmc_host_init(void);
esp_err_t sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *);
esp_err_t sdmmc_host_deinit(void);
#ifdef __cplusplus
}
#endif
