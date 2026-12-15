#pragma once
#include "esp_err.h"
typedef struct esp_flash_t esp_flash_t;
#ifdef __cplusplus
extern "C"
#endif
    esp_err_t esp_flash_get_size(esp_flash_t *chip, uint32_t *size);
#define ESP_ERR_FLASH_OP_FAIL (ESP_ERR_FLASH_BASE + 1)
