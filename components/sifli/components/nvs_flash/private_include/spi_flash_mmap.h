// SPDX-License-Identifier: Apache-2.0
#pragma once

// NVS storage only needs ESP_ERR_FLASH_OP_FAIL. No mmap API is provided.
#include "esp_flash.h"
