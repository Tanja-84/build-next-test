/* sw8_pal.c — генератор базовой палитры, теней, перекрасок и прозрачности (целочисленно). */
#include "sw8_pal.h"
#include <string.h>

/* Ключевые цвета рамп: тёмный (оттенок 0), средний (8), светлый (15). Тёмные концы
 * сдвинуты в холодную сторону, светлые — в тёплую: так материалы живее при тенях. */
static const uint8_t k_ramps[BN_PAL_RAMPS][3][3] = {
    { {  8,   8,  12 }, { 110, 110, 114 }, { 236, 236, 232 } },   /* 0  серый          */
    { { 24,   6,  10 }, { 150,  48,  36 }, { 250, 150, 120 } },   /* 1  кирпич         */
    { { 30,  14,  12 }, { 170, 110,  72 }, { 252, 214, 170 } },   /* 2  кожа, охра     */
    { { 20,  10,   8 }, { 112,  70,  40 }, { 220, 170, 110 } },   /* 3  дерево         */
    { { 14,  16,  10 }, { 104, 108,  60 }, { 214, 214, 150 } },   /* 4  хаки           */
    { {  6,  18,  14 }, {  52, 120,  48 }, { 180, 236, 120 } },   /* 5  зелень         */
    { {  4,  16,  22 }, {  30, 120, 120 }, { 150, 240, 220 } },   /* 6  бирюза         */
    { { 10,  18,  40 }, {  70, 120, 200 }, { 200, 230, 255 } },   /* 7  небо           */
    { { 10,  12,  22 }, {  76,  90, 120 }, { 196, 210, 232 } },   /* 8  сталь          */
    { { 14,   6,  24 }, { 100,  50, 140 }, { 220, 170, 250 } },   /* 9  фиолет         */
    { { 24,   8,   4 }, { 180,  80,  20 }, { 255, 196, 110 } },   /* 10 ржавчина       */
    { { 22,  16,   4 }, { 176, 140,  30 }, { 255, 244, 150 } },   /* 11 золото         */
    { { 14,  12,  12 }, { 120, 112, 100 }, { 236, 228, 210 } },   /* 12 бетон          */
    { {  8,  12,  16 }, {  90, 104, 110 }, { 214, 228, 232 } },   /* 13 металл         */
    { { 10,   8,  10 }, {  78,  66,  64 }, { 180, 164, 150 } },   /* 14 земля, потолок */
};

/* 240..254: светящиеся цвета (лампы, экраны, огонь, индикаторы). */
static const uint8_t k_fullbright[15][3] = {
    { 255, 255, 240 }, { 255, 230, 120 }, { 255, 160,  40 }, { 255,  60,  40 }, {  80, 255,  80 },
    {  80, 240, 255 }, {  90, 140, 255 }, { 255,  80, 220 }, { 255, 250, 200 }, { 120, 255, 170 },
    { 255, 190,  70 }, { 220,  20,  20 }, { 200, 240, 255 }, { 255, 150, 200 }, { 200, 255,  60 },
};

static int32_t clamp255(int32_t v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

static int32_t color_dist(int32_t r1, int32_t g1, int32_t b1, int32_t r2, int32_t g2, int32_t b2)
{
    /* «redmean»: дешёвое приближение воспринимаемой разницы цветов, целочисленно */
    int32_t rmean = (r1 + r2) >> 1, dr = r1 - r2, dg = g1 - g2, db = b1 - b2;
    return (((512 + rmean) * dr * dr) >> 8) + 4 * dg * dg + (((767 - rmean) * db * db) >> 8);
}

uint8_t bn_pal_nearest(const bn_palette *p, int32_t r, int32_t g, int32_t b, int32_t limit)
{
    int32_t best = 0, bestd = INT32_MAX;
    for (int32_t j = 0; j < limit; ++j) {
        int32_t d = color_dist(r, g, b, p->rgb[j][0], p->rgb[j][1], p->rgb[j][2]);
        if (d < bestd) { bestd = d; best = j; }
    }
    return (uint8_t)best;
}

static void make_rgb(bn_palette *p)
{
    for (int32_t r = 0; r < BN_PAL_RAMPS; ++r)
        for (int32_t s = 0; s < BN_PAL_RAMP_LEN; ++s)
            for (int32_t c = 0; c < 3; ++c) {
                int32_t d = k_ramps[r][0][c], m = k_ramps[r][1][c], l = k_ramps[r][2][c];
                int32_t v = s <= 8 ? d + (m - d) * s / 8 : m + (l - m) * (s - 8) / 7;
                p->rgb[r * BN_PAL_RAMP_LEN + s][c] = (uint8_t)v;
            }
    for (int32_t i = 0; i < 15; ++i)
        for (int32_t c = 0; c < 3; ++c) p->rgb[BN_PAL_FULLBRIGHT + i][c] = k_fullbright[i][c];
    p->rgb[255][0] = 255; p->rgb[255][1] = 0; p->rgb[255][2] = 255;
}

/* Ближайший среди своей рампы и трёх самых тёмных оттенков всех рамп: материал темнеет
 * в своих цветах (без скачков «кирпич → охра»), а глубокая тень может уйти в общий
 * холодный почти-чёрный. */
static uint8_t nearest_in_ramp(const bn_palette *p, int32_t ramp, int32_t r, int32_t g, int32_t b)
{
    int32_t best = 0, bestd = INT32_MAX;
    for (int32_t j = 0; j < BN_PAL_FULLBRIGHT; ++j) {
        if (j / BN_PAL_RAMP_LEN != ramp && j % BN_PAL_RAMP_LEN > 2) continue;
        int32_t d = color_dist(r, g, b, p->rgb[j][0], p->rgb[j][1], p->rgb[j][2]);
        if (d < bestd) { bestd = d; best = j; }
    }
    return (uint8_t)best;
}

static void make_shade(bn_paldata *pd)
{
    const bn_palette *p = &pd->pal;
    for (int32_t s = 0; s < BN_PAL_SHADES; ++s)
        for (int32_t c = 0; c < 256; ++c) {
            if (c >= BN_PAL_FULLBRIGHT) { pd->shade[s][c] = (uint8_t)c; continue; }
            const int32_t k = BN_PAL_SHADES - s;                  /* 32..1 */
            const int32_t shift = s * k;                          /* сильнее всего в полутенях */
            int32_t r = p->rgb[c][0] * k / BN_PAL_SHADES - 6 * shift / 256;
            int32_t g = p->rgb[c][1] * k / BN_PAL_SHADES - 2 * shift / 256;
            int32_t b = p->rgb[c][2] * k / BN_PAL_SHADES + 10 * shift / 256;
            pd->shade[s][c] = nearest_in_ramp(p, c / BN_PAL_RAMP_LEN, clamp255(r), clamp255(g), clamp255(b));
        }
}

static void make_remaps(bn_paldata *pd)
{
    const bn_palette *p = &pd->pal;
    pd->nremaps = BN_REMAP_COUNT;
    for (int32_t k = 0; k < BN_PAL_MAXREMAPS; ++k)
        for (int32_t c = 0; c < 256; ++c) pd->remap[k][c] = (uint8_t)c;
    for (int32_t c = 0; c < BN_PAL_FULLBRIGHT; ++c) {
        const int32_t ramp = c / BN_PAL_RAMP_LEN, s = c % BN_PAL_RAMP_LEN;
        if (ramp == BN_RAMP_SKY || ramp == BN_RAMP_STEEL) {
            pd->remap[BN_REMAP_BLUE_TO_RED][c] = bn_pal_index(BN_RAMP_BRICK, s);
            pd->remap[BN_REMAP_BLUE_TO_GREEN][c] = bn_pal_index(BN_RAMP_GREEN, s);
        }
        const int32_t lum = (p->rgb[c][0] * 3 + p->rgb[c][1] * 6 + p->rgb[c][2]) / 10;
        pd->remap[BN_REMAP_RED_ALERT][c] =
            bn_pal_nearest(p, clamp255(lum * 5 / 4 + 20), lum / 2, lum / 2, BN_PAL_FULLBRIGHT);
        pd->remap[BN_REMAP_ACID][c] =
            bn_pal_nearest(p, lum / 2, clamp255(lum * 5 / 4 + 20), lum / 3, BN_PAL_FULLBRIGHT);
        pd->remap[BN_REMAP_NIGHT][c] =
            bn_pal_nearest(p, lum / 3, lum / 2, clamp255(lum * 3 / 4 + 20), BN_PAL_FULLBRIGHT);
        pd->remap[BN_REMAP_GRAY][c] = bn_pal_nearest(p, lum, lum, lum, BN_PAL_FULLBRIGHT);
    }
}

void bn_pal_build_lookup(bn_paldata *pd)
{
    for (int32_t k = 0; k < pd->nremaps; ++k)
        for (int32_t s = 0; s < BN_PAL_SHADES; ++s)
            for (int32_t c = 0; c < 256; ++c)
                pd->lookup[k][s][c] = c == BN_PAL_TRANSPARENT ? (uint8_t)c : pd->shade[s][pd->remap[k][c]];
}

/* Прозрачность: ⅓ переднего + ⅔ заднего. Ближайший цвет ищется через ленивую обратную
 * карту 32×32×32 (5 бит на канал): различных смесей мало, полный перебор 65 536 раз не нужен. */
static void make_transluc(bn_paldata *pd)
{
    static uint16_t inv[32 * 32 * 32];
    const bn_palette *p = &pd->pal;
    for (int32_t i = 0; i < 32 * 32 * 32; ++i) inv[i] = 0xFFFF;
    for (int32_t fg = 0; fg < 256; ++fg)
        for (int32_t bg = 0; bg < 256; ++bg) {
            if (fg == BN_PAL_TRANSPARENT) { pd->transluc[fg][bg] = (uint8_t)bg; continue; }
            if (bg == BN_PAL_TRANSPARENT) { pd->transluc[fg][bg] = (uint8_t)fg; continue; }
            int32_t r = (p->rgb[fg][0] + 2 * p->rgb[bg][0]) / 3;
            int32_t g = (p->rgb[fg][1] + 2 * p->rgb[bg][1]) / 3;
            int32_t b = (p->rgb[fg][2] + 2 * p->rgb[bg][2]) / 3;
            int32_t cell = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
            if (inv[cell] == 0xFFFF)
                inv[cell] = bn_pal_nearest(p, ((r >> 3) << 3) + 4, ((g >> 3) << 3) + 4, ((b >> 3) << 3) + 4,
                                           BN_PAL_FULLBRIGHT);
            pd->transluc[fg][bg] = (uint8_t)inv[cell];
        }
}

void bn_pal_make_base(bn_paldata *pd)
{
    memset(pd, 0, sizeof *pd);
    make_rgb(&pd->pal);
    make_shade(pd);
    make_remaps(pd);
    bn_pal_build_lookup(pd);
    make_transluc(pd);
}

static const char k_magic[8] = { 'B', 'N', 'P', 'A', 'L', 0, 0, 0 };

void bn_pal_write(const bn_paldata *pd, bn_wbuf *out)
{
    bn_wbuf_bytes(out, k_magic, 8);
    bn_wbuf_u32(out, 1);
    bn_wbuf_u32(out, BN_PAL_SHADES);
    bn_wbuf_u32(out, (uint32_t)pd->nremaps);
    bn_wbuf_bytes(out, pd->pal.rgb, sizeof pd->pal.rgb);
    bn_wbuf_bytes(out, pd->shade, sizeof pd->shade);
    bn_wbuf_bytes(out, pd->remap, (size_t)pd->nremaps * 256u);
    bn_wbuf_bytes(out, pd->transluc, sizeof pd->transluc);
}

int bn_pal_read(bn_paldata *pd, const void *data, size_t size)
{
    bn_rbuf r;
    char magic[8];
    bn_rbuf_init(&r, data, size);
    if (!bn_rbuf_bytes(&r, magic, 8) || memcmp(magic, k_magic, 8)) return -1;
    uint32_t ver = bn_rbuf_u32(&r), nsh = bn_rbuf_u32(&r), nrm = bn_rbuf_u32(&r);
    if (r.failed || ver != 1 || nsh != BN_PAL_SHADES || nrm < 1 || nrm > BN_PAL_MAXREMAPS) return -1;
    memset(pd, 0, sizeof *pd);
    pd->nremaps = (int32_t)nrm;
    if (!bn_rbuf_bytes(&r, pd->pal.rgb, sizeof pd->pal.rgb) || !bn_rbuf_bytes(&r, pd->shade, sizeof pd->shade) ||
        !bn_rbuf_bytes(&r, pd->remap, (size_t)nrm * 256u) || !bn_rbuf_bytes(&r, pd->transluc, sizeof pd->transluc))
        return -1;
    if (bn_rbuf_left(&r) != 0) return -1;
    for (int32_t k = (int32_t)nrm; k < BN_PAL_MAXREMAPS; ++k)
        for (int32_t c = 0; c < 256; ++c) pd->remap[k][c] = (uint8_t)c;
    bn_pal_build_lookup(pd);
    return 0;
}
