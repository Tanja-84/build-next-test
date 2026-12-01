/*
 * bake.c — «запекание» модели в кадры спрайта (bn_content.h), как делали спрайты Build-игр
 * эпохи (рендер модели в несколько ракурсов, затем ручная доводка в палитре).
 *
 * Система модели: Y — вверх, начало координат — точка на полу под моделью (низ кадра,
 * середина по ширине), модель смотрит в −Z (bn_bake_opts.front меняет это). Камера
 * ортографическая, горизонтальная; кадр k — камера на k·45° от «анфаса» в сторону правого бока
 * модели (как выбирает кадры движок: bn_tile_rot_frame, sw8_tiles.h).
 *
 * Свет — один направленный (сверху-слева-спереди относительно камеры) плюс рассеянный;
 * освещённость грани (плоская, с двух сторон) выбирает оттенок в рампе палитры, к которой
 * ближе цвет материала (или в рампе bn_ramp из MTL). Так кадр сразу «в стиле палитры»:
 * чистые градиенты рамп, которые движок дальше затеняет своими таблицами.
 *
 * Всё в целых: координаты Q16, синусы — таблица движка (Q30 → Q16), экран — Q8 пикселя,
 * рёберные функции и глубина в int64.
 */
#include "bn_content.h"
#include "core/bn_angle.h"
#include "core/bn_fixed.h"
#include "render/sw8/sw8_pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAIL(...) do { if (err && errlen) snprintf(err, errlen, __VA_ARGS__); return -1; } while (0)
#define COORD_MAX ((int64_t)1 << 36)          /* |координата| ≤ 2^20 единиц (Q16) */

void bn_bake_defaults(bn_bake_opts *o)
{
    memset(o, 0, sizeof *o);
    o->views = 5;
    o->size = 64;
    o->outline = 1;
    o->ambient = 96;
}

/* Модель в «канонической» ориентации (смотрит в −Z, правый бок — +X). */
static bn_v3 orient(bn_v3 v, int32_t front)
{
    bn_v3 r = v;
    switch (front) {
    case 1: r.x = -v.x; r.z = -v.z; break;     /* +Z */
    case 2: r.x = v.z;  r.z = -v.x; break;     /* +X */
    case 3: r.x = -v.z; r.z = v.x;  break;     /* −X */
    default: break;
    }
    return r;
}

static int64_t abs64(int64_t v) { return v < 0 ? -v : v; }
static int64_t min3(int64_t a, int64_t b, int64_t c) { const int64_t m = a < b ? a : b; return m < c ? m : c; }
static int64_t max3(int64_t a, int64_t b, int64_t c) { const int64_t m = a > b ? a : b; return m > c ? m : c; }

/* Высота (над полом) и радиус модели в XZ, Q16. */
static void extents(const bn_model *m, int64_t *ymax, int64_t *rmax)
{
    int64_t y = 0;
    uint64_t r2 = 0;
    for (int32_t i = 0; i < m->nverts; ++i) {
        const bn_v3 *v = &m->verts[i];
        if (v->y > y) y = v->y;
        const int64_t x8 = v->x >> 8, z8 = v->z >> 8;           /* Q8: квадраты помещаются */
        const uint64_t d = (uint64_t)(x8 * x8) + (uint64_t)(z8 * z8);
        if (d > r2) r2 = d;
    }
    *ymax = y;
    *rmax = (int64_t)bn_isqrt64(r2) << 8;
}

int64_t bn_bake_auto_scale(const bn_model *const *models, int32_t n, int32_t size)
{
    int64_t best = 0;
    for (int32_t i = 0; i < n; ++i) {
        int64_t ymax, rmax;
        extents(models[i], &ymax, &rmax);
        const int64_t s = (ymax + size - 3) / (size - 2);        /* 2 пикселя сверху — на обводку */
        if (s > best) best = s;
    }
    return best > 0 ? best : 65536;
}

/* Ближайший fullbright-цвет (240..254). */
static uint8_t nearest_fullbright(const bn_palette *p, int32_t r, int32_t g, int32_t b)
{
    int32_t best = BN_PAL_FULLBRIGHT, bd = INT32_MAX;
    for (int32_t j = BN_PAL_FULLBRIGHT; j < BN_PAL_TRANSPARENT; ++j) {
        const int32_t dr = r - p->rgb[j][0], dg = g - p->rgb[j][1], db = b - p->rgb[j][2];
        const int32_t d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
        if (d < bd) { bd = d; best = j; }
    }
    return (uint8_t)best;
}

static int32_t lum(int32_t r, int32_t g, int32_t b) { return (r * 299 + g * 587 + b * 114) / 1000; }

typedef struct { int64_t x, y, d; } spt;      /* экран Q8 и глубина (Q8 пикселя) */

int bn_bake(const bn_model *m, const bn_bake_opts *o, const bn_palette *pal, bn_tile *out, char *err, size_t errlen)
{
    if (o->views != 1 && o->views != 5 && o->views != 8) FAIL("views must be 1, 5 or 8");
    if (o->size < 8 || o->size > 1024 || (o->size & (o->size - 1))) FAIL("size must be a power of two 8..1024");
    for (int32_t i = 0; i < m->nverts; ++i)
        if (abs64(m->verts[i].x) > COORD_MAX || abs64(m->verts[i].y) > COORD_MAX || abs64(m->verts[i].z) > COORD_MAX)
            FAIL("vertex %d is too far from the origin (limit 1048576 units)", (int)i + 1);
    const bn_model *one = m;
    const int64_t scale = o->scale_q16 > 0 ? o->scale_q16 : bn_bake_auto_scale(&one, 1, o->size);
    int64_t ymax, rmax;
    extents(m, &ymax, &rmax);
    if (ymax <= 0) FAIL("the model is below the floor (Y up, origin on the floor)");
    const int64_t half = bn_muldiv64(rmax, 1, scale) + 3;
    int32_t wl = 3;
    while (((int64_t)1 << wl) < 2 * half && wl < BN_TILE_LOG_MAX) ++wl;
    if (((int64_t)1 << wl) < 2 * half) FAIL("the model is too wide for 1024 pixels at this scale");
    int32_t hl = 0;
    while ((1 << hl) < o->size) ++hl;
    const int32_t W = 1 << wl, H = 1 << hl;

    /* цвета материалов: рампа и яркость */
    int32_t ramp[BN_MODEL_MATS], mlum[BN_MODEL_MATS], plum[256];
    uint8_t fb[BN_MODEL_MATS];
    for (int32_t i = 0; i < 256; ++i) plum[i] = lum(pal->rgb[i][0], pal->rgb[i][1], pal->rgb[i][2]);
    for (int32_t i = 0; i < m->nmats; ++i) {
        const bn_material *mt = &m->mats[i];
        ramp[i] = mt->ramp >= 0 ? mt->ramp : bn_pal_nearest(pal, mt->r, mt->g, mt->b, BN_PAL_FULLBRIGHT) / BN_PAL_RAMP_LEN;
        mlum[i] = lum(mt->r, mt->g, mt->b);
        fb[i] = mt->fullbright ? nearest_fullbright(pal, mt->r, mt->g, mt->b) : 0;
    }

    const size_t npix = (size_t)W * (size_t)H;
    uint8_t *img = (uint8_t *)malloc(npix);
    int64_t *zb = (int64_t *)malloc(npix * sizeof *zb);
    spt *sp = (spt *)malloc((size_t)(m->nverts ? m->nverts : 1) * sizeof *sp);
    if (!img || !zb || !sp) { free(img); free(zb); free(sp); FAIL("out of memory"); }
    memset(out, 0, sizeof *out * (size_t)o->views);

    static const int32_t k_light[3] = { -7373, 10650, 9994 };    /* на свет, Q14: влево, вверх, к камере */
    for (int32_t k = 0; k < o->views; ++k) {
        const bn_angle th = (bn_angle)((uint32_t)k << 29);
        const int64_t sn = bn_sin_lerp(th) >> 14, cs = bn_cos_lerp(th) >> 14;   /* Q16 */
        /* камера в (sin, 0, −cos): взгляд f = (−sin, 0, cos), право r = (−cos, 0, −sin) */
        for (int32_t i = 0; i < m->nverts; ++i) {
            const bn_v3 v = orient(m->verts[i], o->front);
            const int64_t dr = (-cs * v.x - sn * v.z) >> 16, df = (-sn * v.x + cs * v.z) >> 16;
            sp[i].x = (int64_t)W * 128 + bn_muldiv64(dr, 256, scale);
            sp[i].y = (int64_t)H * 256 - bn_muldiv64(v.y, 256, scale);
            sp[i].d = bn_muldiv64(df, 256, scale);
        }
        memset(img, BN_PAL_TRANSPARENT, npix);
        for (size_t i = 0; i < npix; ++i) zb[i] = INT64_MAX;
        for (int32_t t = 0; t < m->ntris; ++t) {
            const bn_tri *tr = &m->tris[t];
            const spt *a = &sp[tr->v[0]], *b = &sp[tr->v[1]], *c = &sp[tr->v[2]];
            int64_t area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
            if (area == 0) continue;
            /* цвет грани: нормаль в системе камеры (право, верх, к камере — по экрану: x, −y, −d) */
            int64_t e1[3] = { b->x - a->x, a->y - b->y, a->d - b->d }, e2[3] = { c->x - a->x, a->y - c->y, a->d - c->d };
            int64_t n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
            const int64_t nlim = (int64_t)1 << 30;
            while (abs64(n[0]) > nlim || abs64(n[1]) > nlim || abs64(n[2]) > nlim) { n[0] /= 2; n[1] /= 2; n[2] /= 2; }
            if (n[2] < 0) { n[0] = -n[0]; n[1] = -n[1]; n[2] = -n[2]; }   /* к камере: освещаем видимую сторону */
            const int64_t len = (int64_t)bn_isqrt64((uint64_t)(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
            int64_t diff = 0;
            if (len > 0) diff = (n[0] * k_light[0] + n[1] * k_light[1] + n[2] * k_light[2]) / len;   /* Q14 */
            if (diff < 0) diff = 0;
            const int32_t intensity = o->ambient + (int32_t)((256 - o->ambient) * diff / 16384);
            const int32_t mi = tr->mat;
            uint8_t col;
            if (fb[mi]) {
                col = fb[mi];
            } else {
                const int32_t want = mlum[mi] * intensity / 256;
                int32_t best = 0, bd = INT32_MAX;
                for (int32_t s = 0; s < BN_PAL_RAMP_LEN; ++s) {
                    const int32_t d = abs(plum[ramp[mi] * BN_PAL_RAMP_LEN + s] - want);
                    if (d < bd) { bd = d; best = s; }
                }
                col = bn_pal_index(ramp[mi], best);
            }
            /* растр: центры пикселей внутри (рёбра включительно), ближняя глубина побеждает */
            const int64_t sg = area > 0 ? 1 : -1;
            area *= sg;
            const int64_t x0 = min3(a->x, b->x, c->x), x1 = max3(a->x, b->x, c->x);
            const int64_t y0 = min3(a->y, b->y, c->y), y1 = max3(a->y, b->y, c->y);
            const int32_t px0 = (int32_t)(x0 < 0 ? 0 : x0 >> 8), px1 = (int32_t)((x1 >> 8) >= W ? W - 1 : x1 >> 8);
            const int32_t py0 = (int32_t)(y0 < 0 ? 0 : y0 >> 8), py1 = (int32_t)((y1 >> 8) >= H ? H - 1 : y1 >> 8);
            for (int32_t py = py0; py <= py1; ++py)
                for (int32_t px = px0; px <= px1; ++px) {
                    const int64_t qx = ((int64_t)px << 8) + 128, qy = ((int64_t)py << 8) + 128;
                    const int64_t wa = sg * ((c->x - b->x) * (qy - b->y) - (c->y - b->y) * (qx - b->x));
                    const int64_t wb = sg * ((a->x - c->x) * (qy - c->y) - (a->y - c->y) * (qx - c->x));
                    const int64_t wc = sg * ((b->x - a->x) * (qy - a->y) - (b->y - a->y) * (qx - a->x));
                    if (wa < 0 || wb < 0 || wc < 0) continue;
                    const int64_t d = (wa * a->d + wb * b->d + wc * c->d) / area;
                    const size_t at = (size_t)py * (size_t)W + (size_t)px;
                    if (d >= zb[at]) continue;
                    zb[at] = d;
                    img[at] = col;
                }
        }
        /* обводка: прозрачный пиксель рядом с непрозрачным — тёмный край рампы соседа */
        bn_tile *tl = &out[k];
        tl->wlog = (uint8_t)wl;
        tl->hlog = (uint8_t)hl;
        tl->data = (uint8_t *)malloc(npix);
        if (!tl->data) { free(img); free(zb); free(sp); FAIL("out of memory"); }
        for (int32_t y = 0; y < H; ++y)
            for (int32_t x = 0; x < W; ++x) {
                uint8_t c = img[(size_t)y * (size_t)W + (size_t)x];
                if (c == BN_PAL_TRANSPARENT && o->outline) {
                    static const int32_t dx[4] = { -1, 1, 0, 0 }, dy[4] = { 0, 0, -1, 1 };
                    for (int32_t q = 0; q < 4; ++q) {
                        const int32_t nx = x + dx[q], ny = y + dy[q];
                        if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                        const uint8_t nc = img[(size_t)ny * (size_t)W + (size_t)nx];
                        if (nc == BN_PAL_TRANSPARENT) continue;
                        c = nc >= BN_PAL_FULLBRIGHT ? bn_pal_index(BN_RAMP_GRAY, 0) : bn_pal_index(nc / BN_PAL_RAMP_LEN, 0);
                        break;
                    }
                }
                tl->data[(x << hl) | y] = c;
            }
        tl->flags = BN_TILE_MASKED;
    }
    if (o->views == 5) out[0].flags |= BN_TILE_ROT5;
    if (o->views == 8) out[0].flags |= BN_TILE_ROT8;
    free(img);
    free(zb);
    free(sp);
    return 0;
}
