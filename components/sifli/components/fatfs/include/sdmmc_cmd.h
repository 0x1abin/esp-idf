// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "driver/sdmmc_host.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    sdmmc_host_t host;
    struct {
        char name[6];
    } cid;
    struct {
        uint32_t capacity, sector_size;
    } csd;
    int real_freq_khz;
} sdmmc_card_t;
esp_err_t sdmmc_card_init(const sdmmc_host_t *, sdmmc_card_t *);
void sdmmc_card_print_info(FILE *, const sdmmc_card_t *);
esp_err_t sdmmc_read_sectors(sdmmc_card_t *, void *, size_t, size_t);
esp_err_t sdmmc_write_sectors(sdmmc_card_t *, const void *, size_t, size_t);
#ifdef __cplusplus
}
#endif
