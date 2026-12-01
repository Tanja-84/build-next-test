/* bn_rng.c — PCG32 XSH-RR, реализация по описанию алгоритма (pcg-random.org). */
#include "bn_rng.h"

#define PCG_MULT UINT64_C(6364136223846793005)

uint32_t bn_rng_u32(bn_rng *r)
{
    uint64_t old = r->state;
    r->state = old * PCG_MULT + r->inc;
    uint32_t xorshifted = (uint32_t)(((old >> 18) ^ old) >> 27);
    uint32_t rot = (uint32_t)(old >> 59);
    return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
}

void bn_rng_seed(bn_rng *r, uint64_t seed, uint64_t stream)
{
    r->state = 0;
    r->inc   = (stream << 1) | 1u;
    (void)bn_rng_u32(r);
    r->state += seed;
    (void)bn_rng_u32(r);
}

uint32_t bn_rng_below(bn_rng *r, uint32_t bound)
{
    /* Отбрасываем «хвост», чтобы распределение было равномерным:
     * threshold = 2^32 mod bound. */
    uint32_t threshold = (0u - bound) % bound;
    for (;;) {
        uint32_t v = bn_rng_u32(r);
        if (v >= threshold) return v % bound;
    }
}

int32_t bn_rng_range(bn_rng *r, int32_t lo, int32_t hi)
{
    uint32_t span = (uint32_t)((int64_t)hi - (int64_t)lo) + 1u;
    if (span == 0) return (int32_t)bn_rng_u32(r);        /* полный диапазон int32 */
    return (int32_t)((int64_t)lo + (int64_t)bn_rng_below(r, span));
}
