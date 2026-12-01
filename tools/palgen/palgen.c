/*
 * palgen — палитра Build-Next и таблицы SW8 в файл (M3, spec v2 §8).
 *
 *   palgen OUT.bnpal [SWATCH.ppm]
 *
 * OUT.bnpal — палитра, тени, перекраски и прозрачность (формат — sw8_pal.h). Файл можно
 * править (например, вручную поправить тени у отдельного цвета) и читать bn_pal_read.
 * SWATCH.ppm — картинка для просмотра: палитра 16×16; для каждой рампы 32 тени × 16
 * оттенков; перекраски рампы неба и серой рампы; полоса прозрачности.
 */
#include <stdio.h>
#include <stdlib.h>
#include "render/sw8/sw8_pal.h"

#define SW 512

static bn_paldata g_pd;

static void put(uint8_t *img, int32_t w, int32_t x0, int32_t y0, int32_t cw, int32_t ch, uint8_t c)
{
    for (int32_t y = y0; y < y0 + ch; ++y)
        for (int32_t x = x0; x < x0 + cw; ++x) {
            uint8_t *p = img + ((size_t)y * (size_t)w + (size_t)x) * 3u;
            p[0] = g_pd.pal.rgb[c][0]; p[1] = g_pd.pal.rgb[c][1]; p[2] = g_pd.pal.rgb[c][2];
        }
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: palgen OUT.bnpal [SWATCH.ppm]\n"); return 2; }
    bn_pal_make_base(&g_pd);
    bn_wbuf w;
    bn_wbuf_init(&w);
    bn_pal_write(&g_pd, &w);
    FILE *f = fopen(argv[1], "wb");
    if (!f || w.failed || fwrite(w.data, 1, w.size, f) != w.size) { fprintf(stderr, "cannot write %s\n", argv[1]); return 1; }
    fclose(f);
    printf("wrote %s (%zu bytes, %d remaps)\n", argv[1], w.size, (int)g_pd.nremaps);
    bn_wbuf_free(&w);
    if (argc < 3) return 0;

    /* 1) палитра 16×16 по 32 px; 2) тени: 15 рамп × (16 оттенков по 2 px) × 32 тени по 4 px;
     * 3) перекраски: 7 × 16 оттенков неба и серого; 4) прозрачность серого поверх рамп */
    const int32_t H = 512 + 15 * 0 + 32 * 4 + 8 + 7 * 16 + 8 + 16;
    uint8_t *img = (uint8_t *)calloc((size_t)SW * (size_t)H * 3u, 1);
    if (!img) return 1;
    for (int32_t c = 0; c < 256; ++c) put(img, SW, (c % 16) * 32, (c / 16) * 32, 32, 32, (uint8_t)c);
    int32_t y0 = 512;
    for (int32_t r = 0; r < 15; ++r)
        for (int32_t k = 0; k < 16; ++k)
            for (int32_t s = 0; s < 32; ++s)
                put(img, SW, r * 34 + k * 2, y0 + s * 4, 2, 4, g_pd.shade[s][bn_pal_index(r, k)]);
    y0 += 32 * 4 + 8;
    for (int32_t p = 0; p < g_pd.nremaps; ++p)
        for (int32_t k = 0; k < 16; ++k) {
            put(img, SW, k * 16, y0 + p * 16, 16, 16, g_pd.remap[p][bn_pal_index(BN_RAMP_SKY, k)]);
            put(img, SW, 256 + k * 16, y0 + p * 16, 16, 16, g_pd.remap[p][bn_pal_index(BN_RAMP_GRAY, k)]);
        }
    y0 += 7 * 16 + 8;
    for (int32_t x = 0; x < SW; ++x) {
        uint8_t bg = bn_pal_index(x / 34 % 15, 12);
        put(img, SW, x, y0, 1, 8, bg);
        put(img, SW, x, y0 + 8, 1, 8, g_pd.transluc[bn_pal_index(BN_RAMP_GRAY, 15)][bg]);
    }
    f = fopen(argv[2], "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fprintf(f, "P6\n%d %d\n255\n", SW, (int)H);
    fwrite(img, 1, (size_t)SW * (size_t)H * 3u, f);
    fclose(f);
    free(img);
    printf("wrote %s\n", argv[2]);
    return 0;
}
