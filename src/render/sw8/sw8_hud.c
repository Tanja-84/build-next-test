/* sw8_hud.c — аффинный блиттер с поворотом и масштабом (аналог rotatesprite), целочисленно. */
#include "sw8_hud.h"
#include "core/bn_fixed.h"
#include "render/vis/bn_camera.h"

bn_sw8_src bn_sw8_src_tile(const bn_tile *t)
{
    bn_sw8_src s;
    s.data = t->data;
    s.w = 1 << t->wlog;
    s.h = 1 << t->hlog;
    s.su = s.h;
    s.sv = 1;
    s.xoff = t->xoff;
    s.yoff = t->yoff;
    return s;
}

bn_sw8_src bn_sw8_src_frame(const bn_frame8 *f)
{
    bn_sw8_src s;
    s.data = f->pixels;
    s.w = f->width;
    s.h = f->height;
    s.su = 1;
    s.sv = f->pitch;
    s.xoff = s.yoff = 0;
    return s;
}

void bn_sw8_rotatesprite(bn_frame8 *dst, const bn_sw8_src *src, const bn_paldata *pd,
                         int32_t x_q16, int32_t y_q16, int32_t scale_q16, bn_angle ang,
                         int32_t shade, int32_t pal, uint32_t flags, const bn_sw8_rect *clip)
{
    if (scale_q16 <= 0 || src->w <= 0 || src->h <= 0) return;
    /* единица координат в пикселях кадра (Q16): виртуальные 320×200 или 1:1. Широкий кадр
     * (ADR-0012, пиксель квадратный): виртуальный экран — область 4:3 по центру кадра */
    const int wide = bn_frame_wide(dst->width, dst->height);
    int64_t ux = 65536, uy = 65536, x0 = 0;
    if (!(flags & BN_RS_NOSCALE)) {
        if (wide) {
            const int64_t area_w = ((int64_t)dst->height << 16) * 4 / 3;     /* ширина области 4:3, Q16 */
            ux = area_w / 320;
            x0 = (((int64_t)dst->width << 16) - area_w) / 2;
        } else {
            ux = ((int64_t)dst->width << 16) / 320;
        }
        uy = ((int64_t)dst->height << 16) / 200;
    }
    /* точка привязки в пикселях кадра (Q16) и размер текселя в пикселях (Q16) по X */
    const int64_t px = x0 + (((int64_t)x_q16 * ux) >> 16), py = ((int64_t)y_q16 * uy) >> 16;
    const int64_t tex_px = ((int64_t)scale_q16 * ux) >> 16;
    if (tex_px <= 0) return;
    /* опорный тексель: угол или центр (+ смещения тайла) */
    int64_t pu = 0, pv = 0;
    if (!(flags & BN_RS_TOPLEFT)) {
        pu = ((int64_t)src->w << 15) + ((int64_t)src->xoff << 16);
        pv = ((int64_t)src->h << 15) + ((int64_t)src->yoff << 16);
    }
    /* высота пикселя относительно ширины на экране 4:3: a = 3W / 4H (1,2 для 640×400); у широкого
     * кадра пиксель квадратный */
    const int64_t a_q16 = wide ? 65536 : ((int64_t)3 * dst->width << 16) / (4 * (int64_t)dst->height);
    const int64_t c = bn_cos_lerp(ang) >> 14, s = bn_sin_lerp(ang) >> 14;   /* Q16 */
    /* обратное отображение: пиксель (dx, dy) от точки привязки → тексель
     *   u = pu + ( c·dx + s·a·dy) / tex_px,  v = pv + (−s·dx/a + c·dy) / tex_px · ... */
    const int64_t du_dx = bn_shl64(c, 16) / tex_px, du_dy = bn_shl64((s * a_q16) >> 16, 16) / tex_px;
    const int64_t dv_dx = -bn_shl64(bn_shl64(s, 16) / a_q16, 16) / tex_px, dv_dy = bn_shl64(c, 16) / tex_px;

    /* рамка: радиус описанной окружности в «экранных» единицах */
    const int64_t hw = ((int64_t)src->w * tex_px) >> 16, hh = ((int64_t)src->h * tex_px) >> 16;
    const int64_t rad = (int64_t)bn_isqrt64((uint64_t)(hw * hw + hh * hh)) + 2;
    int32_t x1 = (int32_t)((px >> 16) - rad), x2 = (int32_t)((px >> 16) + rad);
    int32_t y1 = (int32_t)((py >> 16) - (rad << 16) / a_q16 - 2), y2 = (int32_t)((py >> 16) + (rad << 16) / a_q16 + 2);
    bn_sw8_rect cr = { 0, 0, dst->width - 1, dst->height - 1 };
    if (clip) {
        if (clip->x1 > cr.x1) cr.x1 = clip->x1;
        if (clip->y1 > cr.y1) cr.y1 = clip->y1;
        if (clip->x2 < cr.x2) cr.x2 = clip->x2;
        if (clip->y2 < cr.y2) cr.y2 = clip->y2;
    }
    if (x1 < cr.x1) x1 = cr.x1;
    if (y1 < cr.y1) y1 = cr.y1;
    if (x2 > cr.x2) x2 = cr.x2;
    if (y2 > cr.y2) y2 = cr.y2;
    if (x1 > x2 || y1 > y2) return;

    const uint8_t *tab = bn_pal_lookup(pd, pal, shade);
    const int mode = !(flags & BN_RS_TRANS) ? 0 : ((flags & BN_RS_TRANS_REV) ? 2 : 1);
    const int64_t wq = (int64_t)src->w << 16, hq = (int64_t)src->h << 16;
    for (int32_t y = y1; y <= y2; ++y) {
        const int64_t dy = ((int64_t)y << 16) + 32768 - py, dx0 = ((int64_t)x1 << 16) + 32768 - px;
        int64_t u = pu + ((dx0 * du_dx) >> 16) + ((dy * du_dy) >> 16);
        int64_t v = pv + ((dx0 * dv_dx) >> 16) + ((dy * dv_dy) >> 16);
        uint8_t *d = dst->pixels + (size_t)y * (size_t)dst->pitch + (size_t)x1;
        for (int32_t x = x1; x <= x2; ++x, ++d, u += du_dx, v += dv_dx) {
            if (u < 0 || v < 0 || u >= wq || v >= hq) continue;
            int32_t tu = (int32_t)(u >> 16), tv = (int32_t)(v >> 16);
            if (flags & BN_RS_XFLIP) tu = src->w - 1 - tu;
            uint8_t col = src->data[(size_t)tu * (size_t)src->su + (size_t)tv * (size_t)src->sv];
            if (col == BN_PAL_TRANSPARENT && !(flags & BN_RS_NOMASK)) continue;
            if (!(flags & BN_RS_NOSHADE)) col = tab[col];
            if (mode == 0) *d = col;
            else if (mode == 1) *d = pd->transluc[col][*d];
            else *d = pd->transluc[*d][col];
        }
    }
}
