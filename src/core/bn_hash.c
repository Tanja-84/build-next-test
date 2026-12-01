#include "bn_hash.h"

#define FNV_PRIME UINT64_C(0x100000001b3)

uint64_t bn_hash_bytes(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= FNV_PRIME;
    }
    return h;
}

uint64_t bn_hash_u32(uint64_t h, uint32_t v)
{
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    return bn_hash_bytes(h, b, sizeof b);
}

uint64_t bn_hash_u64(uint64_t h, uint64_t v)
{
    h = bn_hash_u32(h, (uint32_t)v);
    return bn_hash_u32(h, (uint32_t)(v >> 32));
}
