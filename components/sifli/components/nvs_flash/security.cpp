// SPDX-License-Identifier: Apache-2.0
#include "nvs_partition_manager.hpp"

// The port has no encrypted key partition. Reject these operations before any flash access.
esp_err_t nvs::NVSPartitionManager::secure_init_partition(const char *, nvs_sec_cfg_t *)
{
    return ESP_ERR_NOT_SUPPORTED;
}

extern "C" esp_err_t nvs_flash_generate_keys(const esp_partition_t *, nvs_sec_cfg_t *)
{
    return ESP_ERR_NOT_SUPPORTED;
}

extern "C" esp_err_t nvs_flash_read_security_cfg(const esp_partition_t *, nvs_sec_cfg_t *)
{
    return ESP_ERR_NOT_SUPPORTED;
}
