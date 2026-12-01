/*
 * present.h — вывод 8-битного кадра на экран через GPU (ADR-0005, spec v2 §4.3).
 * Кадр загружается как текстура R8, палитра как RGBA8 256×1, цвет выбирается в шейдере.
 * Загрузка в 4 раза меньше, чем RGBA, а смена палитры (вода, ПНВ, вспышки) стоит
 * одной загрузки 1 КБ.
 */
#ifndef BN_PRESENT_H
#define BN_PRESENT_H

#include <stdint.h>
#include "sw8/sw8.h"
#include "palette.h"

typedef struct bn_present bn_present;

/* Создать ресурсы GL для кадра w×h. Нужен текущий GL-контекст. NULL при ошибке
 * (текст ошибки пишется в stderr). */
bn_present *bn_present_create(int32_t w, int32_t h);
void        bn_present_destroy(bn_present *p);

void bn_present_set_palette(bn_present *p, const bn_palette *pal);
void bn_present_set_scanlines(bn_present *p, int32_t percent);   /* 0..100 */

/* Загрузить кадр и нарисовать в окно размером win_w×win_h (в пикселях
 * drawable) с аспектом 4:3 и полями. */
void bn_present_frame(bn_present *p, const bn_frame8 *f, int32_t win_w, int32_t win_h);
/* M9: кадр GPU (текстура R8 того же размера, строки снизу вверх) и поверх — слой overlay
 * (HUD, индекс 255 прозрачен). Кадр GPU не читается обратно в память. */
void bn_present_frame_over(bn_present *p, uint32_t base_tex, const bn_frame8 *overlay, int32_t win_w, int32_t win_h);
/* M9.5: кадр true color (текстура RGBA8 sRGB любого размера, строки снизу вверх) с вспышкой
 * flash (r, g, b, доля 0..1; NULL — нет) и слоем overlay поверх. */
void bn_present_frame_over_rgb(bn_present *p, uint32_t rgb_tex, const float flash[4], const bn_frame8 *overlay,
                               int32_t win_w, int32_t win_h);

/* Прямоугольник 4:3 внутри окна (для тестов и ввода мыши). */
/* Прямоугольник вывода кадра frame_w×frame_h в окне (x, y, w, h): классический кадр — 4:3,
 * широкий — в своей пропорции (ADR-0012), по центру с полями. */
void bn_present_fit(int32_t frame_w, int32_t frame_h, int32_t win_w, int32_t win_h, int32_t out[4]);

#endif /* BN_PRESENT_H */
