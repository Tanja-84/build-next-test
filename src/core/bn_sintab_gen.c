/*
 * bn_sintab_gen.c — целочисленная генерация таблицы синусов.
 *
 * Алгоритм:
 *   1. Четверть круга — 4096 шагов, шаг θ_j = j·π/8192.
 *   2. Для j ≤ 2048 (θ ≤ π/4) считаем sin(θ) рядом Тейлора до x^13,
 *      для j > 2048 — sin(θ) = cos(π/2 − θ) тем же рядом для cos.
 *      Остаточный член при x ≤ π/4 меньше 1e-13, то есть пренебрежимо мал по
 *      сравнению с шагом Q30 (≈9.3e-10).
 *   3. Остальные четверти — точной симметрией, поэтому sin(π−x) = sin(x) и
 *      sin(−x) = −sin(x) выполняются бит-в-бит.
 * Вся арифметика int64 с явным округлением, результат одинаков на любой платформе.
 */
#include "bn_sintab_gen.h"

#define Q30_ONE   ((int64_t)1 << 30)
/* π·2^48, округлено до целого (из десятичного разложения π, 60 знаков). */
#define PI_Q48    INT64_C(884279719003555)

/* (a*b) >> 30 с округлением половины вверх; |a|,|b| < 2^31 → произведение < 2^62. */
static int64_t mul_q30(int64_t a, int64_t b)
{
    return (a * b + ((int64_t)1 << 29)) >> 30;
}

/* Деление положительного на положительное с округлением к ближайшему. */
static int64_t div_round(int64_t n, int64_t d)
{
    return (n + d / 2) / d;
}

/* θ_j = j·π/8192 в Q30 = j·π·2^17 = (j·PI_Q48) >> 31, j ∈ [0, 2048] */
static int64_t theta_q30(int64_t j)
{
    return (j * PI_Q48 + ((int64_t)1 << 30)) >> 31;
}

/* sin(x), x ∈ [0, π/4] в Q30. Схема Горнера:
 * sin x = x(1 − x²/(2·3)(1 − x²/(4·5)(1 − … ))) */
static int64_t sin_poly(int64_t x)
{
    int64_t x2 = mul_q30(x, x);
    int64_t r  = Q30_ONE;
    for (int k = 6; k >= 1; --k) {
        int64_t d = (int64_t)(2 * k) * (2 * k + 1);
        r = Q30_ONE - div_round(mul_q30(x2, r), d);
    }
    return mul_q30(x, r);
}

/* cos(x), x ∈ [0, π/4] в Q30: cos x = 1 − x²/(1·2)(1 − x²/(3·4)(1 − …)) */
static int64_t cos_poly(int64_t x)
{
    int64_t x2 = mul_q30(x, x);
    int64_t r  = Q30_ONE;
    for (int k = 6; k >= 1; --k) {
        int64_t d = (int64_t)(2 * k - 1) * (2 * k);
        r = Q30_ONE - div_round(mul_q30(x2, r), d);
    }
    return r;
}

/* sin(j·π/8192) для j ∈ [0, 4096] — первая четверть. */
static int32_t quarter(int32_t j)
{
    if (j <= 2048) return (int32_t)sin_poly(theta_q30(j));
    return (int32_t)cos_poly(theta_q30(4096 - j));
}

void bn_sintab_generate(int32_t out[16385])
{
    for (int32_t i = 0; i <= 16384; ++i) {
        int32_t k = i & 16383;          /* 16384 → 0 (sin 2π = 0) */
        int32_t q = k >> 12;            /* четверть 0..3 */
        int32_t j = k & 4095;
        int32_t v;
        switch (q) {
        case 0:  v =  quarter(j);        break;
        case 1:  v =  quarter(4096 - j); break;
        case 2:  v = -quarter(j);        break;
        default: v = -quarter(4096 - j); break;
        }
        out[i] = v;
    }
}
