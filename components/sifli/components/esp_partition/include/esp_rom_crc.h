#pragma once
#include <stdint.h>
static inline uint32_t esp_rom_crc32_le(uint32_t seed, const uint8_t *data, uint32_t len)
{
    uint32_t crc = ~seed;
    while (len--) {
        crc ^= *data++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1u));
        }
    }
    return ~crc;
}
