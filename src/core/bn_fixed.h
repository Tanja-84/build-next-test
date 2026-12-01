/*
 * bn_fixed.h — детерминированная целочисленная арифметика Build-Next.
 *
 * ADR-0002: координаты — int32 в единицах Build (Z ×16), промежуточные
 * произведения — только int64. Здесь собраны аналоги семейства
 * mulscale/divscale/dmulscale из Build (написаны заново, не скопированы).
 *
 * Семантика округления (совпадает с Build):
 *   - сдвиг вправо int64 — арифметический, то есть округление к −∞;
 *   - деление `/` — к нулю (как x86 idiv).
 * Приведение int64 → int32 вне диапазона в C11 implementation-defined.
 * Поддерживаемые компиляторы (gcc, clang, emcc, MSVC) берут младшие 32 бита.
 * Вызывающий код обязан держать результат в диапазоне int32.
 */
#ifndef BN_FIXED_H
#define BN_FIXED_H

#include <stdint.h>

/* Арифметический сдвиг вправо отрицательных чисел в C11 — implementation-defined.
 * Требуем его явно: на неподходящем компиляторе сборка остановится. */
_Static_assert(((int32_t)-1 >> 1) == -1, "bn_fixed: arithmetic right shift (int32) required");
_Static_assert(((int64_t)-1 >> 1) == -1, "bn_fixed: arithmetic right shift (int64) required");
_Static_assert((-7 / 2) == -3, "bn_fixed: division must truncate toward zero");

/* Мир Build: ±131072 по X/Y (editorgridextent), Z в 16 раз точнее. */
#define BN_WORLD_EXTENT      131072
#define BN_Z_SHIFT           4          /* z = xy_units << 4 */

/* v · 2^s без неопределённого поведения: сдвиг влево отрицательного числа в C11 — UB
 * (UBSan его ловит), умножение — нет; компилятор всё равно выдаёт сдвиг. s в [0..62]. */
static inline int64_t bn_shl64(int64_t v, int s)
{
    return v * ((int64_t)1 << s);
}

/* (a*b) >> s, s в [0..62] */
static inline int32_t bn_mulscale(int32_t a, int32_t b, int s)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> s);
}

/* (a*b + c*d) >> s — без промежуточного переполнения int32 */
static inline int32_t bn_dmulscale(int32_t a, int32_t b, int32_t c, int32_t d, int s)
{
    return (int32_t)(((int64_t)a * (int64_t)b + (int64_t)c * (int64_t)d) >> s);
}

/* (a << s) / b. Сдвиг влево отрицательного числа — UB, поэтому умножение. b != 0. */
static inline int32_t bn_divscale(int32_t a, int32_t b, int s)
{
    return (int32_t)(((int64_t)a * ((int64_t)1 << s)) / (int64_t)b);
}

/* a*b/c с промежуточным int64 (аналог scale() из Build). c != 0. */
static inline int32_t bn_scale(int32_t a, int32_t b, int32_t c)
{
    return (int32_t)(((int64_t)a * (int64_t)b) / (int64_t)c);
}

static inline int32_t bn_abs32(int32_t v)  { return v < 0 ? -v : v; }
static inline int64_t bn_abs64(int64_t v)  { return v < 0 ? -v : v; }
static inline int32_t bn_min32(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t bn_max32(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t bn_clamp32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* floor(sqrt(v)) для v >= 0, побитовый метод: детерминирован и не требует FPU.
 * Нужен для длин в мире ±131072 (dx*dx+dy*dy до ~6.9e10 не влезает в int32). */
static inline uint32_t bn_isqrt64(uint64_t v)
{
    uint64_t res = 0;
    uint64_t bit = (uint64_t)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= res + bit) {
            v  -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

/* Длина вектора (dx, dy) в единицах мира, округление вниз. */
static inline int32_t bn_length2d(int32_t dx, int32_t dy)
{
    uint64_t sq = (uint64_t)((int64_t)dx * dx) + (uint64_t)((int64_t)dy * dy);
    return (int32_t)bn_isqrt64(sq);
}

/* ---- 128-битные промежуточные значения без __int128 (переносимо, включая MSVC) ---- */
typedef struct { uint64_t hi, lo; } bn_u128;

static inline bn_u128 bn_umul64(uint64_t a, uint64_t b)
{
    uint64_t a0 = (uint32_t)a, a1 = a >> 32, b0 = (uint32_t)b, b1 = b >> 32;
    uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    bn_u128 r;
    r.lo = (mid << 32) | (uint32_t)p00;
    r.hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    return r;
}

/* n / d, d > 0. Если частное не помещается в 64 бита — UINT64_MAX (насыщение). */
static inline uint64_t bn_udiv128(bn_u128 n, uint64_t d)
{
    if (n.hi >= d) return UINT64_MAX;
    uint64_t q = 0, r = n.hi;
    for (int i = 63; i >= 0; --i) {
        uint64_t carry = r >> 63;
        r = (r << 1) | ((n.lo >> i) & 1u);
        q <<= 1;
        if (carry || r >= d) { r -= d; q |= 1u; }
    }
    return q;
}

/* a·b/c с округлением к нулю и точным 128-битным промежуточным произведением.
 * c != 0. Результат насыщается до ±INT64_MAX. */
static inline int64_t bn_muldiv64(int64_t a, int64_t b, int64_t c)
{
    int neg = (a < 0) ^ (b < 0) ^ (c < 0);
    uint64_t ua = a < 0 ? (uint64_t)0 - (uint64_t)a : (uint64_t)a;
    uint64_t ub = b < 0 ? (uint64_t)0 - (uint64_t)b : (uint64_t)b;
    uint64_t uc = c < 0 ? (uint64_t)0 - (uint64_t)c : (uint64_t)c;
    bn_u128 p = bn_umul64(ua, ub);
    /* быстрый путь: произведение помещается в 64 бита — то же точное частное */
    uint64_t q = p.hi == 0 ? p.lo / uc : bn_udiv128(p, uc);
    if (q > (uint64_t)INT64_MAX) q = (uint64_t)INT64_MAX;
    return neg ? -(int64_t)q : (int64_t)q;
}

#endif /* BN_FIXED_H */
