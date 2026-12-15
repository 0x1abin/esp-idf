// SPDX-License-Identifier: Apache-2.0
#include "nvs_platform.hpp"
#include "freertos/semphr.h"
#include <cstdlib>
namespace nvs
{
static SemaphoreHandle_t mutex()
{
    static auto lock = xSemaphoreCreateRecursiveMutex();
    return lock;
}
Lock::Lock()
{
    if (!mutex() || !xSemaphoreTakeRecursive(mutex(), portMAX_DELAY)) {
        std::abort();
    }
}
Lock::~Lock() { xSemaphoreGiveRecursive(mutex()); }
esp_err_t Lock::init() { return mutex() ? ESP_OK : ESP_ERR_NO_MEM; }
// Retain the process-wide lock while other callers may still be waiting.
void Lock::uninit() {}
} // namespace nvs
