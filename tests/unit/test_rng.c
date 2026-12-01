/* test_rng.c — PCG32: эталонные значения и равномерность bn_rng_below. */
#include "bn_test.h"
#include "core/bn_rng.h"

static void test_reference_sequence(void)
{
    /* Эталон pcg32 (pcg32-demo, seed=42, seq=54): первые шесть выходов. */
    static const uint32_t expect[6] = {
        0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu
    };
    bn_rng r;
    bn_rng_seed(&r, 42u, 54u);
    for (int i = 0; i < 6; ++i) BN_CHECK_EQ_U64(bn_rng_u32(&r), expect[i]);
}

static void test_below_and_range(void)
{
    bn_rng r;
    bn_rng_seed(&r, 1u, 1u);
    uint32_t hist[6] = {0};
    for (int i = 0; i < 60000; ++i) {
        uint32_t v = bn_rng_below(&r, 6);
        BN_CHECK(v < 6);
        if (v < 6) hist[v]++;
    }
    for (int i = 0; i < 6; ++i) BN_CHECK(hist[i] > 9500 && hist[i] < 10500);

    int lo_seen = 0, hi_seen = 0;
    for (int i = 0; i < 10000; ++i) {
        int32_t v = bn_rng_range(&r, -3, 3);
        BN_CHECK(v >= -3 && v <= 3);
        lo_seen |= v == -3;
        hi_seen |= v == 3;
    }
    BN_CHECK(lo_seen && hi_seen);
    (void)bn_rng_range(&r, INT32_MIN, INT32_MAX);   /* полный диапазон не зависает */
}

static void test_streams_differ(void)
{
    bn_rng a, b;
    bn_rng_seed(&a, 7u, 1u);
    bn_rng_seed(&b, 7u, 2u);
    int same = 0;
    for (int i = 0; i < 64; ++i) same += bn_rng_u32(&a) == bn_rng_u32(&b);
    BN_CHECK(same < 4);
}

int main(void)
{
    BN_RUN(test_reference_sequence);
    BN_RUN(test_below_and_range);
    BN_RUN(test_streams_differ);
    BN_TEST_MAIN_END();
}
