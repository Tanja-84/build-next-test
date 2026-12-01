/*
 * bn_rng.h — детерминированный ГПСЧ PCG32 (O'Neill, 2014; XSH-RR).
 *
 * HANDBOOK §6: в симуляции запрещён rand(). Состояние генератора — часть
 * состояния симуляции и сериализуется вместе с ним.
 */
#ifndef BN_RNG_H
#define BN_RNG_H

#include <stdint.h>

typedef struct {
    uint64_t state;
    uint64_t inc;      /* всегда нечётный */
} bn_rng;

void     bn_rng_seed(bn_rng *r, uint64_t seed, uint64_t stream);
uint32_t bn_rng_u32(bn_rng *r);
/* Равномерно в [0, bound), без смещения (отбраковка). bound > 0. */
uint32_t bn_rng_below(bn_rng *r, uint32_t bound);
/* Равномерно в [lo, hi], lo <= hi. */
int32_t  bn_rng_range(bn_rng *r, int32_t lo, int32_t hi);

#endif /* BN_RNG_H */
