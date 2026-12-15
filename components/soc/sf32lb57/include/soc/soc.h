#pragma once
#include "soc_caps.h"
#include "esp_bit_defs.h"

#include <stdint.h>
// Cortex-M HCPU peripheral registers use 32-bit memory-mapped I/O.
// Use SiFli CMSIS register addresses, never ESP register numbers.
#define REG_READ(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define REG_WRITE(addr, value) (REG_READ(addr) = (uint32_t)(value))
#define REG_SET_BIT(addr, mask) (REG_READ(addr) |= (uint32_t)(mask))
#define REG_CLR_BIT(addr, mask) (REG_READ(addr) &= ~(uint32_t)(mask))
#define REG_GET_BIT(addr, mask) (REG_READ(addr) & (uint32_t)(mask))
