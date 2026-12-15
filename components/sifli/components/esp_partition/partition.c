// SPDX-License-Identifier: Apache-2.0
#include <rtthread.h>
#include <bf0_hal.h>
#include <drv_flash.h>
#include <ptab.h>
#include <string.h>
#include "esp_partition.h"

static const esp_partition_t nvs = {.type = ESP_PARTITION_TYPE_DATA,
                                    .subtype = ESP_PARTITION_SUBTYPE_DATA_NVS,
                                    .label = "nvs",
                                    .address = IDF_NVS_OFFSET,
                                    .size = IDF_NVS_SIZE,
                                    .erase_size = 4096};

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                const char *label)
{
    return (type == nvs.type || type == ESP_PARTITION_TYPE_ANY) &&
                   (subtype == nvs.subtype || subtype == ESP_PARTITION_SUBTYPE_ANY) &&
                   (!label || !strcmp(label, nvs.label)) &&
                   rt_flash_get_erase_alignment(IDF_NVS_START_ADDR) == nvs.erase_size
               ? &nvs
               : NULL;
}

static bool valid(const esp_partition_t *p, size_t offset, size_t length)
{
    return p == &nvs && offset <= nvs.size && length <= nvs.size - offset;
}

esp_err_t esp_partition_read(const esp_partition_t *p, size_t offset, void *dst, size_t length)
{
    if (!dst || !valid(p, offset, length)) {
        return ESP_ERR_INVALID_ARG;
    }
    return rt_flash_read(IDF_NVS_START_ADDR + offset, dst, length) == length ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_partition_write(const esp_partition_t *p, size_t offset, const void *src, size_t length)
{
    if (!src || !valid(p, offset, length)) {
        return ESP_ERR_INVALID_ARG;
    }
    return rt_flash_write(IDF_NVS_START_ADDR + offset, src, length) == length ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t offset, size_t length)
{
    if (!valid(p, offset, length) || offset % 4096 || length % 4096) {
        return ESP_ERR_INVALID_ARG;
    }
    return rt_flash_erase(IDF_NVS_START_ADDR + offset, length) == RT_EOK ? ESP_OK : ESP_FAIL;
}
