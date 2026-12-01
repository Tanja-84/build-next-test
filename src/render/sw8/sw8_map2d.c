/*
 * sw8_map2d.c — вид карты сверху (как 2D-режим BUILD.EXE / Mapster32), основа будущего
 * 2D-режима редактора (M7) и автокарты. Целочисленный, побайтно тестируемый.
 *
 * Цвета: глухие стены — белые, порталы — красные (как в редакторе Build), стены
 * подсвеченного сектора — жёлтые, спрайты — бирюзовые кресты, старт — зелёная стрелка.
 */
#include "sw8.h"
#include "sw8_map2d.h"
#include "../palette.h"
#include "world/bn_geom.h"
#include "core/bn_angle.h"

#define C_WALL     ((uint8_t)(0 * 16 + 13))
#define C_PORTAL   ((uint8_t)(1 * 16 + 11))
#define C_HILITE   ((uint8_t)(3 * 16 + 15))
#define C_SPRITE   ((uint8_t)(6 * 16 + 13))
#define C_START    ((uint8_t)(5 * 16 + 15))
#define C_PROBE    ((uint8_t)(BN_TC_ACCENT + 6))
#define line       bn_sw8_line

/* Мир → экран: sx = cx + (x - wx) * scale, sy = cy + (y - wy) * scale * 5/6 (пиксель 1:1,2). */
static void w2s(const bn_map2d_view *v, int64_t x, int64_t y, int64_t *sx, int64_t *sy)
{
    *sx = v->screen_cx + (((x - v->world_cx) * v->scale_q16) >> 16);
    *sy = v->screen_cy + ((((y - v->world_cy) * v->scale_q16) >> 16) * 5) / 6;
}

static void put(bn_frame8 *f, int64_t x, int64_t y, uint8_t c)
{
    if (x >= 0 && y >= 0 && x < f->width && y < f->height) f->pixels[y * f->pitch + x] = c;
}

/* Отсечение Коэна–Сазерленда в int64, затем Брезенхэм. */
static int outcode(const bn_frame8 *f, int64_t x, int64_t y)
{
    int c = 0;
    if (x < 0) c |= 1; else if (x >= f->width) c |= 2;
    if (y < 0) c |= 4; else if (y >= f->height) c |= 8;
    return c;
}

void bn_sw8_line(bn_frame8 *f, int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint8_t c)
{
    int64_t xmax = f->width - 1, ymax = f->height - 1;
    int o0 = outcode(f, x0, y0), o1 = outcode(f, x1, y1);
    for (int guard = 0; guard < 8; ++guard) {
        if (!(o0 | o1)) break;
        if (o0 & o1) return;
        int o = o0 ? o0 : o1;
        int64_t x, y;
        if (o & 8)      { y = ymax; x = x0 + (x1 - x0) * (ymax - y0) / (y1 - y0); }
        else if (o & 4) { y = 0;    x = x0 + (x1 - x0) * (0 - y0) / (y1 - y0); }
        else if (o & 2) { x = xmax; y = y0 + (y1 - y0) * (xmax - x0) / (x1 - x0); }
        else            { x = 0;    y = y0 + (y1 - y0) * (0 - x0) / (x1 - x0); }
        if (o == o0) { x0 = x; y0 = y; o0 = outcode(f, x0, y0); }
        else         { x1 = x; y1 = y; o1 = outcode(f, x1, y1); }
    }
    if (o0 | o1) return;
    int64_t dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int64_t dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int64_t err = dx + dy;
    for (;;) {
        put(f, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int64_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void bn_map2d_fit(const bn_world *w, const bn_frame8 *f, int32_t margin, bn_map2d_view *v)
{
    v->screen_cx = f->width / 2;
    v->screen_cy = f->height / 2;
    v->highlight_sector = -1;
    v->probe_x = v->probe_y = 0;
    v->show_probe = 0;
    if (!w->derived_ok || w->numsectors == 0) {
        v->world_cx = v->world_cy = 0;
        v->scale_q16 = 1 << 10;
        return;
    }
    int64_t bw = (int64_t)w->map_bbox.x1 - w->map_bbox.x0 + 1;
    int64_t bh = (int64_t)w->map_bbox.y1 - w->map_bbox.y0 + 1;
    v->world_cx = (bn_coord)(((int64_t)w->map_bbox.x0 + w->map_bbox.x1) / 2);
    v->world_cy = (bn_coord)(((int64_t)w->map_bbox.y0 + w->map_bbox.y1) / 2);
    int64_t avail_w = f->width - 2 * margin, avail_h = f->height - 2 * margin;
    if (avail_w < 1) avail_w = 1;
    if (avail_h < 1) avail_h = 1;
    /* по вертикали масштаб × 5/6, поэтому по высоте помещается в 6/5 раза больше мира */
    int64_t sx = (avail_w << 16) / bw;
    int64_t sy = ((avail_h * 6 / 5) << 16) / bh;
    v->scale_q16 = (int32_t)(sx < sy ? sx : sy);
    if (v->scale_q16 < 1) v->scale_q16 = 1;
}

void bn_sw8_map2d(bn_frame8 *f, const bn_world *w, const bn_map2d_view *v)
{
    /* сначала обычные стены, затем порталы и подсветка (поверх) */
    for (int pass = 0; pass < 3; ++pass) {
        for (int32_t s = 0; s < w->numsectors; ++s) {
            if (pass == 2 && s != v->highlight_sector) continue;
            const bn_sector *sec = &w->sectors[s];
            for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
                const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
                int portal = a->nextwall >= 0;
                if (pass == 0 && portal) continue;
                if (pass == 1 && !portal) continue;
                /* у пары порталов рисуем одну стену из двух */
                if (pass == 1 && a->nextwall < i) continue;
                int64_t x0, y0, x1, y1;
                w2s(v, a->x, a->y, &x0, &y0);
                w2s(v, b->x, b->y, &x1, &y1);
                line(f, x0, y0, x1, y1, pass == 2 ? C_HILITE : (portal ? C_PORTAL : C_WALL));
            }
        }
    }
    for (int32_t i = 0; i < w->sprite_hiwater; ++i) {
        const bn_sprite *sp = &w->sprites[i];
        if (sp->statnum == BN_STAT_FREE) continue;
        int64_t x, y;
        w2s(v, sp->x, sp->y, &x, &y);
        line(f, x - 2, y, x + 2, y, C_SPRITE);
        line(f, x, y - 2, x, y + 2, C_SPRITE);
    }
    if (w->start.sector >= 0) {
        int64_t x, y, tx, ty;
        w2s(v, w->start.x, w->start.y, &x, &y);
        /* стрелка длиной 10 px по углу старта (Q30 → пиксели) */
        int64_t dx = ((int64_t)bn_cos(w->start.ang) * 10) >> 30;
        int64_t dy = ((int64_t)bn_sin(w->start.ang) * 10) >> 30;
        tx = x + dx;
        ty = y + dy * 5 / 6;
        line(f, x, y, tx, ty, C_START);
        bn_sw8_fill_rect(f, (int32_t)x - 1, (int32_t)y - 1, 3, 3, C_START);
    }
    if (v->show_probe) {
        int64_t x, y;
        w2s(v, v->probe_x, v->probe_y, &x, &y);
        bn_sw8_fill_rect(f, (int32_t)x - 2, (int32_t)y - 2, 5, 5, C_PROBE);
    }
}
