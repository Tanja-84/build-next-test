/*
 * bn_hash.h — FNV-1a 64: хэш состояния для replay-тестов и проверки синхронизации.
 * Не криптографический. Важна только побайтная воспроизводимость (native = wasm).
 */
#ifndef BN_HASH_H
#define BN_HASH_H

#include <stddef.h>
#include <stdint.h>

#define BN_HASH_INIT UINT64_C(0xcbf29ce484222325)

uint64_t bn_hash_bytes(uint64_t h, const void *data, size_t len);
/* Хэширование целых в little-endian, независимо от порядка байтов платформы. */
uint64_t bn_hash_u32(uint64_t h, uint32_t v);
uint64_t bn_hash_u64(uint64_t h, uint64_t v);

/* Быстрое смешивание 32-битного слова (M5): одно умножение и сдвиг вместо побайтного FNV.
 * Для больших объёмов (мир в хэше симуляции на каждом тике). Целочисленно, одинаково на
 * всех платформах; на результат влияет порядок слов. */
static inline uint64_t bn_hash_mix32(uint64_t h, uint32_t v)
{
    h = (h ^ v) * UINT64_C(0x9E3779B97F4A7C15);
    return h ^ (h >> 29);
}

#endif /* BN_HASH_H */
