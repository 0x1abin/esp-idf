// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <psa/crypto.h>
#include <stdlib.h>
typedef psa_hash_operation_t md5_context_t;
static inline void esp_rom_md5_init(md5_context_t *ctx)
{
    *ctx = psa_hash_operation_init();
    if (psa_hash_setup(ctx, PSA_ALG_MD5) != PSA_SUCCESS)
        abort();
}
static inline void esp_rom_md5_update(md5_context_t *ctx, const void *p, size_t len)
{
    if (psa_hash_update(ctx, p, len) != PSA_SUCCESS)
        abort();
}
static inline void esp_rom_md5_final(unsigned char *out, md5_context_t *ctx)
{
    size_t written;
    if (psa_hash_finish(ctx, out, 16, &written) != PSA_SUCCESS)
        abort();
}
