/*
 * bn_angle.h — углы Build-Next (ADR-0004).
 *
 * bn_angle — двоичный угол (BAM): 2^32 соответствует 360°. Переполнение
 * беззнаковых чисел в C определено, поэтому сложение углов автоматически
 * берётся по модулю круга. Направление совпадает с Build: угол растёт по часовой
 * стрелке в системе мира (Y вниз), 0 — вдоль +X.
 *
 * Синус и косинус берутся из таблицы bn_sintab (Q30, 16384 элемента на круг
 * + 1 замыкающий). Таблицу при сборке генерирует tools/sintab_gen целочисленным
 * алгоритмом (bn_sintab_gen.c), а не sin() из libm. Значения одинаковы на всех
 * платформах.
 */
#ifndef BN_ANGLE_H
#define BN_ANGLE_H

#include <stdint.h>

typedef uint32_t bn_angle;

#define BN_SINTAB_BITS   14
#define BN_SINTAB_SIZE   (1 << BN_SINTAB_BITS)          /* 16384 */
#define BN_SIN_ONE       ((int32_t)1 << 30)              /* Q30: 1.0 */

#define BN_ANG_0         ((bn_angle)0x00000000u)
#define BN_ANG_90        ((bn_angle)0x40000000u)
#define BN_ANG_180       ((bn_angle)0x80000000u)
#define BN_ANG_270       ((bn_angle)0xC0000000u)

/* Сгенерированная таблица (build/<preset>/gen/bn_sintab_data.c). */
extern const int32_t bn_sintab[BN_SINTAB_SIZE + 1];

/* Синус и косинус угла в Q30 по ближайшему меньшему узлу таблицы. */
static inline int32_t bn_sin(bn_angle a)
{
    return bn_sintab[a >> (32 - BN_SINTAB_BITS)];
}
static inline int32_t bn_cos(bn_angle a)
{
    return bn_sin(a + BN_ANG_90);
}

/* Синус с линейной интерполяцией по младшим 18 битам (точнее для mouse-look). */
static inline int32_t bn_sin_lerp(bn_angle a)
{
    uint32_t idx  = a >> (32 - BN_SINTAB_BITS);
    uint32_t frac = a & ((1u << (32 - BN_SINTAB_BITS)) - 1u);   /* 18 бит */
    int64_t  s0   = bn_sintab[idx];
    int64_t  s1   = bn_sintab[idx + 1];
    return (int32_t)(s0 + (((s1 - s0) * (int64_t)frac) >> (32 - BN_SINTAB_BITS)));
}
static inline int32_t bn_cos_lerp(bn_angle a)
{
    return bn_sin_lerp(a + BN_ANG_90);
}

/* Знаковая разность углов в диапазоне [-180°, 180°). */
static inline int32_t bn_angle_diff(bn_angle a, bn_angle b)
{
    return (int32_t)(a - b);
}

/* Совместимость с Build: угол 0..2047 ↔ BAM. */
static inline bn_angle bn_angle_from_build(int32_t build_ang)
{
    return (bn_angle)((uint32_t)(build_ang & 2047) << 21);
}
static inline int32_t bn_angle_to_build(bn_angle a)
{
    return (int32_t)(a >> 21);
}

/* Квантование до 16 бит для сети и демо (ADR-0004 п.4). */
static inline uint16_t bn_angle_to_u16(bn_angle a)    { return (uint16_t)(a >> 16); }
static inline bn_angle bn_angle_from_u16(uint16_t q)  { return (bn_angle)q << 16; }

/* Угол направления (dx, dy) в BAM: (cos, sin) результата сонаправлен (dx, dy).
 * Для (0, 0) — 0. Целочисленный CORDIC (bn_atan.c), точность — единицы BAM. */
bn_angle bn_atan2(int64_t dy, int64_t dx);

#endif /* BN_ANGLE_H */
