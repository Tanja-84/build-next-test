/*
 * bn_atan.c — целочисленный atan2 в BAM (аналог getangle из Build по смыслу, реализация
 * своя): CORDIC в режиме «векторизации», 31 итерация, int64. Детерминированно, без FPU.
 */
#include "bn_angle.h"

/* atan(2^-i) · 2^32 / 2π, округлено до целого (i = 0..30). Значения — математические
 * константы, посчитаны один раз; погрешность результата — единицы BAM (≈1e-9 круга). */
static const uint32_t k_cordic[31] = {
    UINT32_C(536870912), UINT32_C(316933406), UINT32_C(167458907), UINT32_C(85004756),
    UINT32_C(42667331),  UINT32_C(21354465),  UINT32_C(10679838),  UINT32_C(5340245),
    UINT32_C(2670163),   UINT32_C(1335087),   UINT32_C(667544),    UINT32_C(333772),
    UINT32_C(166886),    UINT32_C(83443),     UINT32_C(41722),     UINT32_C(20861),
    UINT32_C(10430),     UINT32_C(5215),      UINT32_C(2608),      UINT32_C(1304),
    UINT32_C(652),       UINT32_C(326),       UINT32_C(163),       UINT32_C(81),
    UINT32_C(41),        UINT32_C(20),        UINT32_C(10),        UINT32_C(5),
    UINT32_C(3),         UINT32_C(1),         UINT32_C(1),
};

bn_angle bn_atan2(int64_t dy, int64_t dx)
{
    if (dx == 0 && dy == 0) return 0;
    bn_angle a = 0;
    /* в правую полуплоскость: поворот на 180° */
    if (dx < 0) { dx = -dx; dy = -dy; a = BN_ANG_180; }
    /* нормировка до ~2^40: точность итераций и запас от переполнения (рост ×1,65) */
    uint64_t m = (uint64_t)dx | (uint64_t)(dy < 0 ? -dy : dy);
    while (m < ((uint64_t)1 << 39)) { dx *= 2; dy *= 2; m <<= 1; }
    while (m >= ((uint64_t)1 << 41)) { dx /= 2; dy /= 2; m >>= 1; }
    for (int i = 0; i < 31; ++i) {
        int64_t nx, ny;
        if (dy > 0) { nx = dx + (dy >> i); ny = dy - (dx >> i); a += k_cordic[i]; }
        else        { nx = dx - (dy >> i); ny = dy + (dx >> i); a -= k_cordic[i]; }
        dx = nx;
        dy = ny;
    }
    return a;
}
