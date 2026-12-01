/*
 * test_angle.c — таблица синусов и углы (ADR-0004).
 *
 * Контрольный хэш таблицы BN_SINTAB_FNV зафиксирован константой. Тест проходит
 * только если таблица побайтно одинакова на native и в wasm. Сравнение с libm
 * допустимо: тесты не входят в симуляцию.
 */
#include "bn_test.h"
#include <math.h>
#include <stdlib.h>
#include "core/bn_angle.h"
#include "core/bn_sintab_gen.h"
#include "core/bn_hash.h"

/* Хэш таблицы, зафиксированный при её создании (DEVLOG #002). Не менять без нового ADR. */
#define BN_SINTAB_FNV UINT64_C(0xaf315c208aca9c75)

static uint64_t table_hash(const int32_t *t)
{
    uint64_t h = BN_HASH_INIT;
    for (int i = 0; i <= BN_SINTAB_SIZE; ++i) h = bn_hash_u32(h, (uint32_t)t[i]);
    return h;
}

static void test_table_matches_generator(void)
{
    static int32_t regen[BN_SINTAB_SIZE + 1];
    bn_sintab_generate(regen);
    int mismatches = 0;
    for (int i = 0; i <= BN_SINTAB_SIZE; ++i) mismatches += regen[i] != bn_sintab[i];
    BN_CHECK_EQ_I64(mismatches, 0);
    uint64_t h = table_hash(bn_sintab);
    printf("sintab FNV-1a64 = 0x%016llx\n", (unsigned long long)h);
    BN_CHECK_EQ_U64(h, BN_SINTAB_FNV);
}

static void test_exact_points(void)
{
    BN_CHECK_EQ_I64(bn_sintab[0], 0);
    BN_CHECK_EQ_I64(bn_sintab[4096], BN_SIN_ONE);
    BN_CHECK_EQ_I64(bn_sintab[8192], 0);
    BN_CHECK_EQ_I64(bn_sintab[12288], -BN_SIN_ONE);
    BN_CHECK_EQ_I64(bn_sintab[16384], 0);
    BN_CHECK_EQ_I64(bn_sin(BN_ANG_90), BN_SIN_ONE);
    BN_CHECK_EQ_I64(bn_cos(BN_ANG_0), BN_SIN_ONE);
    BN_CHECK_EQ_I64(bn_cos(BN_ANG_180), -BN_SIN_ONE);
}

static void test_symmetry(void)
{
    int bad = 0;
    for (int i = 0; i <= 8192; ++i) bad += bn_sintab[i] != bn_sintab[8192 - i];          /* sin(π−x) = sin x */
    for (int i = 0; i <= 8192; ++i) bad += bn_sintab[i + 8192] != -bn_sintab[i];        /* sin(x+π) = −sin x */
    BN_CHECK_EQ_I64(bad, 0);
}

static void test_accuracy_vs_libm(void)
{
    const double two_pi = 6.283185307179586476925286766559;
    long max_err = 0;
    for (int i = 0; i <= BN_SINTAB_SIZE; ++i) {
        double ref = sin(two_pi * (double)i / (double)BN_SINTAB_SIZE) * (double)BN_SIN_ONE;
        long err = labs((long)bn_sintab[i] - lround(ref));
        if (err > max_err) max_err = err;
    }
    printf("sintab max |err| vs libm = %ld LSB (Q30)\n", max_err);
    BN_CHECK(max_err <= 4);
}

static void test_build_compat(void)
{
    BN_CHECK_EQ_U64(bn_angle_from_build(512), BN_ANG_90);
    BN_CHECK_EQ_U64(bn_angle_from_build(1024), BN_ANG_180);
    BN_CHECK_EQ_U64(bn_angle_from_build(2048), BN_ANG_0);      /* & 2047 */
    BN_CHECK_EQ_U64(bn_angle_from_build(-512), BN_ANG_270);
    for (int a = 0; a < 2048; ++a) BN_CHECK_EQ_I64(bn_angle_to_build(bn_angle_from_build(a)), a);
    /* sintab Build: sin(512) = 16384 → у нас 2^30, то есть масштаб отличается на 2^16 */
    BN_CHECK_EQ_I64(bn_sin(bn_angle_from_build(512)) >> 16, 16384);
}

static void test_wraparound_and_diff(void)
{
    bn_angle a = BN_ANG_270;
    a += BN_ANG_180;                               /* 450° = 90° */
    BN_CHECK_EQ_U64(a, BN_ANG_90);
    BN_CHECK_EQ_I64(bn_angle_diff(BN_ANG_0 + 10u, BN_ANG_0 - 10u), 20);
    BN_CHECK_EQ_I64(bn_angle_diff(BN_ANG_90, BN_ANG_0), 0x40000000);
    BN_CHECK_EQ_U64(bn_angle_from_u16(bn_angle_to_u16(BN_ANG_270)), BN_ANG_270);
}

static void test_lerp(void)
{
    /* на узлах таблицы lerp совпадает с таблицей */
    for (uint32_t i = 0; i < BN_SINTAB_SIZE; i += 97) {
        bn_angle a = (bn_angle)(i << (32 - BN_SINTAB_BITS));
        BN_CHECK_EQ_I64(bn_sin_lerp(a), bn_sintab[i]);
    }
    /* посередине между узлами — между значениями узлов */
    bn_angle mid = (bn_angle)((100u << 18) + (1u << 17));
    int32_t v = bn_sin_lerp(mid);
    BN_CHECK(v > bn_sintab[100] && v < bn_sintab[101]);
}

static int64_t bam_err(bn_angle a, bn_angle b)
{
    int32_t d = (int32_t)(a - b);
    return d < 0 ? -(int64_t)d : d;
}

static void test_atan2(void)
{
    BN_CHECK_EQ_U64(bn_atan2(0, 0), 0);
    BN_CHECK(bam_err(bn_atan2(0, 5), BN_ANG_0) <= 4);
    BN_CHECK(bam_err(bn_atan2(7, 0), BN_ANG_90) <= 4);
    BN_CHECK(bam_err(bn_atan2(0, -3), BN_ANG_180) <= 4);
    BN_CHECK(bam_err(bn_atan2(-9, 0), BN_ANG_270) <= 4);
    BN_CHECK(bam_err(bn_atan2(1000, 1000), 0x20000000u) <= 4);
    BN_CHECK(bam_err(bn_atan2(-1, -1), 0xA0000000u) <= 4);
    /* крайние значения не переполняются */
    BN_CHECK(bam_err(bn_atan2(INT64_C(1) << 40, -(INT64_C(1) << 40)), 0x60000000u) <= 4);
    BN_CHECK(bam_err(bn_atan2(1, INT64_C(1) << 50), 0) <= 4);
    /* обратная функция к (cos, sin): ошибка — единицы BAM (лимит — точность таблицы синусов) */
    int64_t worst = 0;
    for (uint32_t k = 0; k < 4096; ++k) {
        bn_angle a = k * 1048573u + 12345u;
        int64_t e = bam_err(bn_atan2(bn_sin_lerp(a), bn_cos_lerp(a)), a);
        if (e > worst) worst = e;
    }
    printf("atan2 worst error: %lld BAM\n", (long long)worst);
    BN_CHECK(worst <= 256);
}

int main(void)
{
    BN_RUN(test_atan2);
    BN_RUN(test_table_matches_generator);
    BN_RUN(test_exact_points);
    BN_RUN(test_symmetry);
    BN_RUN(test_accuracy_vs_libm);
    BN_RUN(test_build_compat);
    BN_RUN(test_wraparound_and_diff);
    BN_RUN(test_lerp);
    BN_TEST_MAIN_END();
}
