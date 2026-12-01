/*
 * sw8_masks.c — второй проход SW8 (аналог drawmasks в Build, реализация своя):
 * спрайты FACE / WALL / FLOOR и маскированные стены «сзади вперёд».
 *
 * Размеры спрайта как в Build (jfbuild engine.c, drawsprite(), только чтение):
 *   ширина = ширина_тайла · xrepeat / 4 единиц, высота = высота_тайла · yrepeat · 4 Z-единиц;
 *   z — низ спрайта (с BN_SPR_CENTER — середина), yoff поднимает на yoff · yrepeat · 4.
 * FACE-тайл с флагом BN_TILE_ROT5 — 5 кадров на 8 направлений (BN_TILE_ROT8 — все 8, без
 * отражения): кадр по углу от спрайта
 * к камере относительно sprite.ang, направления 5–7 — отражённые 3–1.
 *
 * Отсечение: окно колонок [clip_top, clip_bot] = экран ∩ плоскости своего сектора (FACE)
 * ∩ силуэты стен, перед которыми спрайт не стоит. Пиксель 255 прозрачен. Прозрачность
 * (BN_SPR_TRANS / BN_WALL_TRANS, «обратная» — *_TRANS_REV) — через таблицу transluc.
 */
#include "sw8_internal.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    int     seg;                 /* 0 — точка (FACE, FLOOR), 1 — отрезок (WALL) */
    int64_t px, py, f;           /* точка (мир) и её глубина (Q8) */
    int64_t ax, ay, bx, by;      /* отрезок (мир) */
} sprite_geom;

static int trans_mode(uint16_t cstat, uint16_t trans_bit, uint16_t rev_bit)
{
    if (!(cstat & trans_bit)) return 0;
    return (cstat & rev_bit) ? 2 : 1;
}

/* Колонка с прозрачностью: rows [y0, y1], V (Q16) и шаг; wrap — повтор (стены) или
 * зажим (спрайты). mode: 0 — непрозрачно, 1 — ⅓ спрайта, 2 — ⅔ спрайта. */
static void masked_column(bn_sw8_renderer *r, int32_t x, int32_t y0, int32_t y1, const uint8_t *col,
                          int32_t th, int wrap, int64_t v, int64_t dv, const uint8_t *shade, int mode)
{
    const int32_t pitch = r->f->pitch;
    const uint8_t (*tr)[256] = r->pd->transluc;
    uint8_t *dst = r->f->pixels + (size_t)y0 * (size_t)pitch + (size_t)x;
    for (int32_t y = y0; y <= y1; ++y, v += dv, dst += pitch) {
        int64_t tv = v >> 16;
        if (wrap) tv &= th - 1;
        else if (tv < 0) tv = 0;
        else if (tv > th - 1) tv = th - 1;
        uint8_t c = col[tv];
        if (c == BN_PAL_TRANSPARENT) continue;
        c = shade[c];
        if (mode == 0) *dst = c;
        else if (mode == 1) *dst = tr[c][*dst];
        else *dst = tr[*dst][c];
    }
}

/* ---- отсечение ---- */

/* Спрайт перед стеной силуэта: тогда стена его не закрывает. Точка — по стороне прямой и
 * глубине (ближе хотя бы одного конца, как spritewallfront + проверка yb в Build);
 * отрезок — общим тестом «кто спереди». */
static int in_front_of(const bn_sw8_renderer *r, const bn_sw8_sil *sl, const sprite_geom *g)
{
    const bn_vis_wall *vw = &r->vis.walls[sl->vwall];
    if (g->seg) {
        const bn_wall *a = &r->w->walls[vw->wall], *b = &r->w->walls[a->point2];
        return bn_vis_segfront(&r->vis, g->ax, g->ay, g->bx, g->by, a->x, a->y, b->x, b->y) == 1;
    }
    if (!bn_vis_point_in_front(&r->vis, vw->wall, g->px, g->py)) return 0;
    return g->f <= vw->f1 || g->f <= vw->f2;
}

static void clip_init(bn_sw8_renderer *r, int32_t x1, int32_t x2, int32_t top, int32_t bot)
{
    for (int32_t x = x1; x <= x2; ++x) { r->clip_top[x] = top; r->clip_bot[x] = bot; }
}

static void clip_by_walls(bn_sw8_renderer *r, int32_t x1, int32_t x2, const sprite_geom *g)
{
    for (int32_t i = 0; i < r->nsils; ++i) {
        const bn_sw8_sil *sl = &r->sils[i];
        if (sl->x2 < x1 || sl->x1 > x2) continue;
        if (in_front_of(r, sl, g)) continue;
        const int32_t a = bn_max32(x1, sl->x1), b = bn_min32(x2, sl->x2);
        const int16_t *tp = r->sil_top + sl->off - sl->x1, *bp = r->sil_bot + sl->off - sl->x1;
        for (int32_t x = a; x <= b; ++x) {
            if (tp[x] > r->clip_top[x]) r->clip_top[x] = tp[x];
            if (bp[x] < r->clip_bot[x]) r->clip_bot[x] = bp[x];
        }
    }
}

/* Окно отсечения спрайта-точки (FACE, воксели): [top, bot] по колонкам x1..x2 ∩ силуэты стен,
 * перед которыми точка (px, py) на глубине f не стоит. */
void bn_sw8i_clip_point(bn_sw8_renderer *r, int32_t x1, int32_t x2, int32_t top, int32_t bot, int64_t px, int64_t py,
                        int64_t f)
{
    clip_init(r, x1, x2, top, bot);
    sprite_geom g = { 0, px, py, f, 0, 0, 0, 0 };
    clip_by_walls(r, x1, x2, &g);
}

/* ---- FACE ---- */

static void sprite_z(const bn_sprite *sp, const bn_tile *t, int64_t *zt, int64_t *zb)
{
    const int64_t th = (int64_t)1 << t->hlog;
    int64_t z = sp->z - ((int64_t)(t->yoff + sp->yoffset) * sp->yrepeat * 4);
    if (sp->cstat & BN_SPR_CENTER) z += (th * sp->yrepeat) << 1;
    *zb = z;
    *zt = z - ((th * sp->yrepeat) << 2);
}

static void draw_face(bn_sw8_renderer *r, const bn_sw8_vspr *vs)
{
    const bn_world *w = r->w;
    const bn_sprite *sp = &w->sprites[vs->sprite];
    const bn_view *vw = &r->view;
    const bn_tile *t = bn_tileset_get(r->ts, sp->picnum);
    int flipx = (sp->cstat & BN_SPR_XFLIP) != 0;
    if (t->flags & (BN_TILE_ROT5 | BN_TILE_ROT8)) {
        /* кадр по углу «спрайт → камера» относительно направления спрайта: 0 — анфас */
        bn_angle view = bn_atan2((int64_t)r->cam->y - sp->y, (int64_t)r->cam->x - sp->x);
        int fl = 0;
        int32_t k = (t->flags & BN_TILE_ROT8) ? bn_tile_rot_frame8(view, sp->ang) : bn_tile_rot_frame(view, sp->ang, &fl);
        flipx ^= fl;
        t = bn_tileset_get(r->ts, sp->picnum + k);
    }
    const int64_t f = vs->f;
    if (f < (1 << BN_VIS_Q)) return;                       /* ближе 1 единицы — не рисуется */
    const int32_t tw = 1 << t->wlog, th = 1 << t->hlog;
    const int64_t wq8 = (int64_t)tw * sp->xrepeat * 64;    /* ширина, Q8 */
    int32_t xoff = t->xoff + sp->xoffset;
    if (flipx) xoff = -xoff;
    const int64_t left = vs->r - wq8 / 2 + (int64_t)xoff * sp->xrepeat * 64;
    const int64_t sxl = ((int64_t)vw->cx << 16) + bn_muldiv64(left, (int64_t)vw->focal << 16, f);
    const int64_t sxr = ((int64_t)vw->cx << 16) + bn_muldiv64(left + wq8, (int64_t)vw->focal << 16, f);
    if (sxr <= sxl) return;
    const int32_t x1 = bn_max32(bn_sw8i_first_at(sxl, vw->w), 0);
    const int32_t x2 = bn_min32(bn_sw8i_first_at(sxr, vw->w) - 1, vw->w - 1);
    if (x1 > x2) return;
    int64_t zt, zb;
    sprite_z(sp, t, &zt, &zb);
    const int64_t syt = bn_sw8i_y_of_z(r, zt, f), syb = bn_sw8i_y_of_z(r, zb, f);
    if (syb <= syt) return;
    int32_t top = bn_max32(bn_sw8i_first_at(syt, vw->h), 0);
    int32_t bot = bn_min32(bn_sw8i_first_at(syb, vw->h) - 1, vw->h - 1);
    /* пол и потолок своего сектора на глубине спрайта (как startum/startdm в Build) */
    const bn_sector *sec = &w->sectors[sp->sectnum];
    if (!(sec->ceiling.stat & BN_PLANE_PARALLAX))
        top = bn_max32(top, bn_sw8i_row_of_z(r, bn_plane_z_at(w, sp->sectnum, &sec->ceiling, sp->x, sp->y), f));
    if (!(sec->floor.stat & BN_PLANE_PARALLAX))
        bot = bn_min32(bot, bn_sw8i_row_of_z(r, bn_plane_z_at(w, sp->sectnum, &sec->floor, sp->x, sp->y), f) - 1);
    if (top > bot) return;
    clip_init(r, x1, x2, top, bot);
    sprite_geom g = { 0, sp->x, sp->y, f, 0, 0, 0, 0 };
    clip_by_walls(r, x1, x2, &g);

    const uint8_t *shade = bn_sw8i_shade(r, sp->pal, sp->shade, f, bn_sw8i_vis_factor(sec->visibility));
    const int mode = trans_mode(sp->cstat, BN_SPR_TRANS, BN_SPR_TRANS_REV);
    const int64_t dv = bn_muldiv64((int64_t)th << 16, (int64_t)1 << 16, syb - syt);
    for (int32_t x = x1; x <= x2; ++x) {
        const int32_t ya = r->clip_top[x], yb = r->clip_bot[x];
        if (ya > yb) continue;
        int64_t u = bn_muldiv64(((int64_t)x << 16) + 32768 - sxl, tw, sxr - sxl);
        if (u < 0) u = 0;
        if (u > tw - 1) u = tw - 1;
        if (flipx) u = tw - 1 - u;
        int64_t v = bn_muldiv64(((int64_t)ya << 16) + 32768 - syt, (int64_t)th << 16, syb - syt);
        int64_t d = dv;
        if (sp->cstat & BN_SPR_YFLIP) { v = ((int64_t)th << 16) - 1 - v; d = -d; }
        masked_column(r, x, ya, yb, t->data + ((size_t)u << t->hlog), th, 0, v, d, shade, mode);
    }
    r->stats.sprites++;
}

/* ---- WALL ---- */

/* Мир (Q8) → камера (Q8). */
static void to_cam_q8(const bn_sw8_renderer *r, int64_t x_q8, int64_t y_q8, int64_t *f, int64_t *rr)
{
    const int64_t dx = x_q8 - bn_shl64(r->cam->x, 8), dy = y_q8 - bn_shl64(r->cam->y, 8);
    *f = (dx * r->view.cos_q30 + dy * r->view.sin_q30) >> 30;
    *rr = (dy * r->view.cos_q30 - dx * r->view.sin_q30) >> 30;
}

static void draw_wallspr(bn_sw8_renderer *r, const bn_sw8_vspr *vs)
{
    const bn_world *w = r->w;
    const bn_sprite *sp = &w->sprites[vs->sprite];
    const bn_view *vw = &r->view;
    const bn_tile *t = bn_tileset_get(r->ts, sp->picnum);
    const int32_t tw = 1 << t->wlog, th = 1 << t->hlog;
    int flipx = (sp->cstat & BN_SPR_XFLIP) != 0;
    const int64_t ca = bn_cos_lerp(sp->ang), sa = bn_sin_lerp(sp->ang);
    /* отрезок вдоль (sin a, −cos a), лицо смотрит в сторону ang; длина tw·xrepeat/4 */
    int32_t xoff = t->xoff + sp->xoffset;
    if (flipx) xoff = -xoff;
    const int64_t k = tw / 2 + xoff;
    const int64_t p1x = bn_shl64(sp->x, 8) - ((sa * sp->xrepeat * k) >> 24);
    const int64_t p1y = bn_shl64(sp->y, 8) + ((ca * sp->xrepeat * k) >> 24);
    const int64_t p2x = p1x + ((sa * sp->xrepeat * tw) >> 24);
    const int64_t p2y = p1y - ((ca * sp->xrepeat * tw) >> 24);
    const int64_t facing = ((int64_t)r->cam->x - sp->x) * ca + ((int64_t)r->cam->y - sp->y) * sa;
    if (facing == 0) return;
    const int back = facing < 0;
    if (back && (sp->cstat & BN_SPR_ONESIDED)) return;

    int64_t f1, r1, f2, r2;
    if (!back) { to_cam_q8(r, p1x, p1y, &f1, &r1); to_cam_q8(r, p2x, p2y, &f2, &r2); }
    else       { to_cam_q8(r, p2x, p2y, &f1, &r1); to_cam_q8(r, p1x, p1y, &f2, &r2); }
    if (f1 < BN_VIS_NEAR && f2 < BN_VIS_NEAR) return;
    int64_t cf1 = f1, cr1 = r1, cf2 = f2, cr2 = r2;
    if (cf1 < BN_VIS_NEAR) { cr1 = r1 + bn_muldiv64(r2 - r1, BN_VIS_NEAR - f1, f2 - f1); cf1 = BN_VIS_NEAR; }
    else if (cf2 < BN_VIS_NEAR) { cr2 = r2 + bn_muldiv64(r1 - r2, BN_VIS_NEAR - f2, f1 - f2); cf2 = BN_VIS_NEAR; }
    const int64_t sx1 = ((int64_t)vw->cx << 16) + bn_muldiv64(cr1, (int64_t)vw->focal << 16, cf1);
    const int64_t sx2 = ((int64_t)vw->cx << 16) + bn_muldiv64(cr2, (int64_t)vw->focal << 16, cf2);
    if (sx1 >= sx2) return;
    const int32_t x1 = bn_max32(bn_sw8i_first_at(sx1, vw->w), 0);
    const int32_t x2 = bn_min32(bn_sw8i_first_at(sx2, vw->w) - 1, vw->w - 1);
    if (x1 > x2) return;

    int64_t zt, zb;
    sprite_z(sp, t, &zt, &zb);
    clip_init(r, x1, x2, 0, vw->h - 1);
    sprite_geom g = { 1, 0, 0, 0, p1x >> 8, p1y >> 8, p2x >> 8, p2y >> 8 };
    clip_by_walls(r, x1, x2, &g);

    const bn_sector *sec = &w->sectors[sp->sectnum];
    const int32_t factor = bn_sw8i_vis_factor(sec->visibility);
    const int mode = trans_mode(sp->cstat, BN_SPR_TRANS, BN_SPR_TRANS_REV);
    const int64_t den_s = 2 * (int64_t)vw->focal;
    for (int32_t x = x1; x <= x2; ++x) {
        /* пересечение луча колонки с отрезком (как bn_vis_column_hit) */
        const int64_t num_s = 2 * (int64_t)x + 1 - 2 * (int64_t)vw->cx;
        const int64_t tn = num_s * f1 - den_s * r1, td = den_s * (r2 - r1) - num_s * (f2 - f1);
        int64_t tq = td != 0 ? bn_muldiv64(tn, 65536, td) : 0;
        if (tq < 0) tq = 0;
        if (tq > 65535) tq = 65535;
        int64_t d = f1 + (((f2 - f1) * tq) >> 16);
        if (d < BN_VIS_NEAR) d = BN_VIS_NEAR;
        int32_t ya = bn_max32(bn_sw8i_row_of_z(r, (bn_coord)zt, d), r->clip_top[x]);
        int32_t yb = bn_min32(bn_sw8i_row_of_z(r, (bn_coord)zb, d) - 1, r->clip_bot[x]);
        if (ya > yb) continue;
        int64_t u = (tq * tw) >> 16;
        if (back) u = tw - 1 - u;                           /* с изнанки — зеркально, как в Build */
        if (flipx) u = tw - 1 - u;
        const int64_t zpr = bn_muldiv64(d, (int64_t)1 << 28, vw->focal_y_q16);
        const int64_t zc = bn_shl64(r->cam->z, 16) + ((2 * (int64_t)ya + 1 - 2 * (int64_t)vw->horizon) * zpr) / 2;
        int64_t v = (zc - bn_shl64(zt, 16)) / ((int64_t)sp->yrepeat * 4);
        int64_t dv = zpr / ((int64_t)sp->yrepeat * 4);
        if (sp->cstat & BN_SPR_YFLIP) { v = ((int64_t)th << 16) - 1 - v; dv = -dv; }
        masked_column(r, x, ya, yb, t->data + ((size_t)u << t->hlog), th, 0, v, dv,
                      bn_sw8i_shade(r, sp->pal, sp->shade, d, factor), mode);
    }
    r->stats.sprites++;
}

/* ---- FLOOR ---- */

typedef struct { int64_t f, r; } cam_pt;

/* Отсечь выпуклый многоугольник ближней плоскостью f ≥ NEAR (Сазерленд — Ходжмен). */
static int32_t clip_near(const cam_pt *in, int32_t n, cam_pt *out)
{
    int32_t m = 0;
    for (int32_t i = 0; i < n; ++i) {
        const cam_pt *a = &in[i], *b = &in[(i + 1) % n];
        const int ina = a->f >= BN_VIS_NEAR, inb = b->f >= BN_VIS_NEAR;
        if (ina) out[m++] = *a;
        if (ina != inb) {
            cam_pt c;
            c.f = BN_VIS_NEAR;
            c.r = a->r + bn_muldiv64(b->r - a->r, BN_VIS_NEAR - a->f, b->f - a->f);
            out[m++] = c;
        }
    }
    return m;
}

static void draw_floorspr(bn_sw8_renderer *r, const bn_sw8_vspr *vs)
{
    const bn_world *w = r->w;
    const bn_sprite *sp = &w->sprites[vs->sprite];
    const bn_view *vw = &r->view;
    const bn_tile *t = bn_tileset_get(r->ts, sp->picnum);
    const int32_t tw = 1 << t->wlog, th = 1 << t->hlog;
    const int64_t dz = (int64_t)sp->z - r->cam->z;
    if (dz == 0) return;
    if ((sp->cstat & BN_SPR_ONESIDED) && dz < 0) return;     /* односторонний — только сверху */
    /* оси тайла: U (вправо по картинке) = (−sin a, cos a), V (вниз) = (−cos a, −sin a);
     * верх картинки смотрит в сторону ang */
    const int64_t ca = bn_cos_lerp(sp->ang), sa = bn_sin_lerp(sp->ang);
    const int64_t hw = (int64_t)tw * sp->xrepeat * 32, hh = (int64_t)th * sp->yrepeat * 32;   /* полуразмеры, Q8 */
    const int64_t cx8 = bn_shl64(sp->x, 8), cy8 = bn_shl64(sp->y, 8);
    const int64_t ux = (-sa * hw) >> 30, uy = (ca * hw) >> 30, vx = (-ca * hh) >> 30, vy = (-sa * hh) >> 30;
    cam_pt q[4], c[8];
    const int64_t sgnu[4] = { -1, 1, 1, -1 }, sgnv[4] = { -1, -1, 1, 1 };
    for (int32_t i = 0; i < 4; ++i)
        to_cam_q8(r, cx8 + sgnu[i] * ux + sgnv[i] * vx, cy8 + sgnu[i] * uy + sgnv[i] * vy, &q[i].f, &q[i].r);
    const int32_t n = clip_near(q, 4, c);
    if (n < 3) return;
    int64_t xmin = INT64_MAX, xmax = INT64_MIN, ymin = INT64_MAX, ymax = INT64_MIN;
    for (int32_t i = 0; i < n; ++i) {
        int64_t sx = ((int64_t)vw->cx << 16) + bn_muldiv64(c[i].r, (int64_t)vw->focal << 16, c[i].f);
        int64_t sy = bn_sw8i_y_of_z(r, sp->z, c[i].f);
        if (sx < xmin) xmin = sx;
        if (sx > xmax) xmax = sx;
        if (sy < ymin) ymin = sy;
        if (sy > ymax) ymax = sy;
    }
    const int32_t x1 = bn_max32(bn_sw8i_first_at(xmin, vw->w), 0), x2 = bn_min32(bn_sw8i_first_at(xmax, vw->w) - 1, vw->w - 1);
    const int32_t y1 = bn_max32(bn_sw8i_first_at(ymin, vw->h), 0), y2 = bn_min32(bn_sw8i_first_at(ymax, vw->h) - 1, vw->h - 1);
    if (x1 > x2 || y1 > y2) return;
    clip_init(r, x1, x2, 0, vw->h - 1);
    sprite_geom g = { 0, sp->x, sp->y, vs->f, 0, 0, 0, 0 };
    clip_by_walls(r, x1, x2, &g);

    const bn_sector *sec = &w->sectors[sp->sectnum];
    const int32_t factor = bn_sw8i_vis_factor(sec->visibility);
    const int mode = trans_mode(sp->cstat, BN_SPR_TRANS, BN_SPR_TRANS_REV);
    const int flipx = (sp->cstat & BN_SPR_XFLIP) != 0, flipy = (sp->cstat & BN_SPR_YFLIP) != 0;
    /* единичные оси в Q16 и масштаб «единицы → тексели»: 4 / repeat */
    const int64_t Ux = -sa >> 14, Uy = ca >> 14, Vx = -ca >> 14, Vy = -sa >> 14;
    const int32_t pitch = r->f->pitch;
    const uint8_t (*tr)[256] = r->pd->transluc;
    for (int32_t y = y1; y <= y2; ++y) {
        const int64_t den = 2 * (int64_t)y + 1 - 2 * (int64_t)vw->horizon;
        int64_t d = bn_muldiv64(dz, vw->focal_y_q16, 2048 * den);
        if (d <= 0) continue;
        if (d < BN_VIS_NEAR) d = BN_VIS_NEAR;
        const int64_t sx = 2 * (int64_t)x1 + 1 - 2 * (int64_t)vw->cx;
        const int64_t rr = (d * sx) / (2 * (int64_t)vw->focal);
        /* точка пикселя относительно центра спрайта и шаг, Q16 единиц */
        const int64_t wx = (((int64_t)r->cam->x - sp->x) * 65536) + ((d * vw->cos_q16 - rr * vw->sin_q16) >> BN_VIS_Q);
        const int64_t wy = (((int64_t)r->cam->y - sp->y) * 65536) + ((d * vw->sin_q16 + rr * vw->cos_q16) >> BN_VIS_Q);
        const int64_t dwx = -(d * vw->sin_q16) / ((int64_t)vw->focal << BN_VIS_Q);
        const int64_t dwy = (d * vw->cos_q16) / ((int64_t)vw->focal << BN_VIS_Q);
        int64_t tu = (((wx * Ux + wy * Uy) >> 16) * 4) / sp->xrepeat + ((int64_t)tw << 15);
        int64_t tv = (((wx * Vx + wy * Vy) >> 16) * 4) / sp->yrepeat + ((int64_t)th << 15);
        const int64_t du = (((dwx * Ux + dwy * Uy) >> 16) * 4) / sp->xrepeat;
        const int64_t dv = (((dwx * Vx + dwy * Vy) >> 16) * 4) / sp->yrepeat;
        const uint8_t *shade = bn_sw8i_shade(r, sp->pal, sp->shade, d, factor);
        uint8_t *dst = r->f->pixels + (size_t)y * (size_t)pitch + (size_t)x1;
        for (int32_t x = x1; x <= x2; ++x, ++dst, tu += du, tv += dv) {
            if (y < r->clip_top[x] || y > r->clip_bot[x]) continue;
            if (tu < 0 || tv < 0 || tu >= ((int64_t)tw << 16) || tv >= ((int64_t)th << 16)) continue;
            int32_t u = (int32_t)(tu >> 16), v = (int32_t)(tv >> 16);
            if (flipx) u = tw - 1 - u;
            if (flipy) v = th - 1 - v;
            uint8_t col = t->data[((size_t)u << t->hlog) | (size_t)v];
            if (col == BN_PAL_TRANSPARENT) continue;
            col = shade[col];
            if (mode == 0) *dst = col;
            else if (mode == 1) *dst = tr[col][*dst];
            else *dst = tr[*dst][col];
        }
    }
    r->stats.sprites++;
}

/* ---- маскированные стены ---- */

static void draw_maskwall(bn_sw8_renderer *r, const bn_sw8_sil *m)
{
    const bn_world *w = r->w;
    const bn_vis_wall *vw = &r->vis.walls[m->vwall];
    const bn_wall *wl = &w->walls[vw->wall];
    const bn_sector *sec = &w->sectors[vw->sector], *nsec = &w->sectors[wl->nextsector];
    const bn_tile *t = bn_tileset_get(r->ts, wl->overpicnum);
    const int32_t th = 1 << t->hlog;
    const int mode = trans_mode(wl->cstat, BN_WALL_TRANS, BN_WALL_TRANS_REV);
    /* привязка: верх проёма (выше из двух потолков), с bit 2 — низ проёма */
    const bn_coord zalign = (wl->cstat & BN_WALL_ALIGN_BOTTOM) ? bn_min32(sec->floor.z, nsec->floor.z)
                                                               : bn_max32(sec->ceiling.z, nsec->ceiling.z);
    const int32_t factor = bn_sw8i_vis_factor(sec->visibility);
    for (int32_t x = m->x1; x <= m->x2; ++x) {
        const int32_t ya = r->sil_top[m->off + x - m->x1], yb = r->sil_bot[m->off + x - m->x1];
        if (ya > yb) continue;
        bn_vis_hit hit;
        bn_vis_column_hit(&r->vis, vw, x, &hit);
        const int64_t d = hit.depth_q8;
        const int32_t u = bn_sw8i_wall_u(t, hit.t_q16, wl->xrepeat, wl->xpan, wl->cstat);
        const int64_t zpr = bn_muldiv64(d, (int64_t)1 << 28, r->view.focal_y_q16);
        const int64_t zc = bn_shl64(r->cam->z, 16) + ((2 * (int64_t)ya + 1 - 2 * (int64_t)r->view.horizon) * zpr) / 2;
        int64_t v = ((zc - bn_shl64(zalign, 16)) * wl->yrepeat) / 1024 + ((int64_t)wl->ypan << t->hlog);
        int64_t dv = (zpr * wl->yrepeat) / 1024;
        if (wl->cstat & BN_WALL_YFLIP) { v = -v; dv = -dv; }
        masked_column(r, x, ya, yb, t->data + ((size_t)u << t->hlog), th, 1, v, dv,
                      bn_sw8i_shade(r, wl->pal, wl->shade, d, factor), mode);
    }
    r->stats.masks++;
}

/* ---- сбор, порядок и рисование ---- */

static int cmp_vspr(const void *pa, const void *pb)
{
    const bn_sw8_vspr *a = (const bn_sw8_vspr *)pa, *b = (const bn_sw8_vspr *)pb;
    if (a->f != b->f) return a->f > b->f ? -1 : 1;          /* дальние первыми */
    return a->sprite < b->sprite ? -1 : (a->sprite > b->sprite);   /* полный порядок */
}

static void collect_sprites(bn_sw8_renderer *r)
{
    const bn_world *w = r->w;
    r->nvspr = 0;
    for (int32_t i = 0; i < r->vis.sectors_scanned; ++i) {
        const int32_t s = r->vis.scanned_list[i];
        for (int32_t j = w->head_sect[s]; j >= 0; j = w->next_sect[j]) {
            const bn_sprite *sp = &w->sprites[j];
            if ((sp->cstat & BN_SPR_INVISIBLE) || sp->xrepeat == 0 || sp->yrepeat == 0) continue;
            if (!bn_vis_beyond_clip(&r->vis, sp->x, sp->y)) continue;          /* M8: между камерой и порталом */
            if (r->nvspr >= BN_SW8_MAXVSPR) { r->stats.overflow = 1; break; }
            bn_sw8_vspr *v = &r->vspr[r->nvspr++];
            v->sprite = j;
            to_cam_q8(r, bn_shl64(sp->x, 8), bn_shl64(sp->y, 8), &v->f, &v->r);
        }
    }
    qsort(r->vspr, (size_t)r->nvspr, sizeof r->vspr[0], cmp_vspr);
}

static void geom_of(const bn_sw8_renderer *r, const bn_sw8_vspr *vs, sprite_geom *g)
{
    const bn_sprite *sp = &r->w->sprites[vs->sprite];
    memset(g, 0, sizeof *g);
    g->px = sp->x;
    g->py = sp->y;
    g->f = vs->f;
    if ((sp->cstat & BN_SPR_TYPE_MASK) == BN_SPR_TYPE_WALL) {
        const bn_tile *t = bn_tileset_get(r->ts, sp->picnum);
        const int64_t ca = bn_cos_lerp(sp->ang), sa = bn_sin_lerp(sp->ang);
        const int64_t half = (((int64_t)1 << t->wlog) * sp->xrepeat) / 8;
        g->seg = 1;
        g->ax = sp->x - ((sa * half) >> 30); g->ay = sp->y + ((ca * half) >> 30);
        g->bx = sp->x + ((sa * half) >> 30); g->by = sp->y - ((ca * half) >> 30);
    }
}

static void draw_sprite(bn_sw8_renderer *r, const bn_sw8_vspr *vs)
{
    const bn_sprite *sp = &r->w->sprites[vs->sprite];
    switch (sp->cstat & BN_SPR_TYPE_MASK) {
    case BN_SPR_TYPE_FACE:  draw_face(r, vs); break;
    case BN_SPR_TYPE_WALL:  draw_wallspr(r, vs); break;
    case BN_SPR_TYPE_FLOOR: draw_floorspr(r, vs); break;
    default: {                                                /* M9.6 (ADR-0014): модель тайла, без неё — «лицо» */
        const bn_voxmodel *m = bn_voxset_model(r->ts->vox, sp->picnum);
        if (m) bn_sw8i_draw_voxel(r, vs, m);
        else draw_face(r, vs);
        break;
    }
    }
}

/* M9.4 (ADR-0011): спрайты и маскированные стены вида — в список видов для GPU. */
static void export_view_lists(bn_sw8_renderer *r)
{
    bn_sw8_visibility *vo = r->vout;
    bn_sw8_viewinfo *vi = &vo->views[r->vid];
    vi->spr0 = vo->nsprites;
    vi->nspr = 0;
    for (int32_t i = 0; i < r->nvspr; ++i) {
        if (vo->nsprites >= BN_SW8_VIS_MAXSPRITES) { vo->overflow = 1; break; }
        vo->sprites[vo->nsprites++] = r->vspr[i].sprite;
        vi->nspr++;
    }
    vi->mask0 = vo->nmasks;
    vi->nmask = 0;
    for (int32_t k = 0; k < r->nmasks; ++k) {
        if (vo->nmasks >= BN_SW8_VIS_MAXMASKS) { vo->overflow = 1; break; }
        vo->masks[vo->nmasks++] = r->vis.walls[r->sils[r->masks[k]].vwall].wall;
        vi->nmask++;
    }
}

void bn_sw8i_draw_masks(bn_sw8_renderer *r)
{
    collect_sprites(r);
    if (r->vout && r->vid >= 0) export_view_lists(r);
    if (r->owner_only) return;
    /* Маски — в обратном порядке рисования (сзади вперёд). Перед каждой маской рисуются
     * все спрайты дальше последнего спрайта, стоящего за ней: спрайты остаются в порядке
     * глубины, маска ложится поверх тех, что за ней. */
    int32_t si = 0;
    for (int32_t k = r->nmasks - 1; k >= 0; --k) {
        const bn_sw8_sil *m = &r->sils[r->masks[k]];
        int32_t last = -1;
        for (int32_t j = si; j < r->nvspr; ++j) {
            sprite_geom g;
            geom_of(r, &r->vspr[j], &g);
            if (!in_front_of(r, m, &g)) last = j;
        }
        for (; si <= last; ++si) draw_sprite(r, &r->vspr[si]);
        draw_maskwall(r, m);
    }
    for (; si < r->nvspr; ++si) draw_sprite(r, &r->vspr[si]);
}
