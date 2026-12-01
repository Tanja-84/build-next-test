/* sw8_map2d.h — вид карты сверху в SW8 (2D-режим редактора и автокарта). */
#ifndef BN_SW8_MAP2D_H
#define BN_SW8_MAP2D_H

#include "sw8.h"
#include "world/bn_world.h"

typedef struct {
    bn_coord world_cx, world_cy;    /* точка мира в центре экрана */
    int32_t  screen_cx, screen_cy;
    int32_t  scale_q16;             /* пикселей на единицу мира, Q16 (по X; по Y × 5/6) */
    int32_t  highlight_sector;      /* -1 — без подсветки */
    int32_t  show_probe;
    bn_coord probe_x, probe_y;
} bn_map2d_view;

/* Вписать всю карту в кадр с полями margin пикселей. */
void bn_map2d_fit(const bn_world *w, const bn_frame8 *f, int32_t margin, bn_map2d_view *v);
/* Нарисовать стены, порталы, спрайты, старт (поверх текущего содержимого кадра). */
void bn_sw8_map2d(bn_frame8 *f, const bn_world *w, const bn_map2d_view *v);

#endif /* BN_SW8_MAP2D_H */
