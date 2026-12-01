/*
 * test_pal.c — базовая палитра и таблицы SW8 (M3): эталонные хэши (native = wasm),
 * свойства теней, перекрасок и прозрачности, файл .bnpal «запись → чтение».
 * Эталоны BN_*_FNV меняются только намеренно и с записью в DEVLOG.
 */
#include "bn_test.h"
#include <stdlib.h>
#include <string.h>
#include "core/bn_hash.h"
#include "render/sw8/sw8_pal.h"

#define BN_PAL_RGB_FNV      UINT64_C(0x7a6058b14646b47e)
#define BN_PAL_SHADE_FNV    UINT64_C(0x7c15b4cce53bd6fd)
#define BN_PAL_REMAP_FNV    UINT64_C(0xd89083212238b56a)
#define BN_PAL_TRANSLUC_FNV UINT64_C(0x4751fce9cb10e761)

static bn_paldata g_pd, g_pd2;

static int32_t lum(const bn_palette *p, int32_t c)
{
    return p->rgb[c][0] * 3 + p->rgb[c][1] * 6 + p->rgb[c][2];
}

static void test_hashes(void)
{
    uint64_t h_rgb = bn_hash_bytes(BN_HASH_INIT, g_pd.pal.rgb, sizeof g_pd.pal.rgb);
    uint64_t h_sh = bn_hash_bytes(BN_HASH_INIT, g_pd.shade, sizeof g_pd.shade);
    uint64_t h_rm = bn_hash_bytes(BN_HASH_INIT, g_pd.remap, (size_t)g_pd.nremaps * 256u);
    uint64_t h_tr = bn_hash_bytes(BN_HASH_INIT, g_pd.transluc, sizeof g_pd.transluc);
    printf("rgb=0x%016llx shade=0x%016llx remap=0x%016llx transluc=0x%016llx\n", (unsigned long long)h_rgb,
           (unsigned long long)h_sh, (unsigned long long)h_rm, (unsigned long long)h_tr);
    BN_CHECK_EQ_U64(h_rgb, BN_PAL_RGB_FNV);
    BN_CHECK_EQ_U64(h_sh, BN_PAL_SHADE_FNV);
    BN_CHECK_EQ_U64(h_rm, BN_PAL_REMAP_FNV);
    BN_CHECK_EQ_U64(h_tr, BN_PAL_TRANSLUC_FNV);
}

static void test_shades(void)
{
    const bn_palette *p = &g_pd.pal;
    int32_t nonmono = 0;
    for (int32_t c = 0; c < 256; ++c) {
        if (c < BN_PAL_FULLBRIGHT) BN_CHECK_EQ_I64(g_pd.shade[0][c], c);          /* тень 0 — тождество */
        else BN_CHECK_EQ_I64(g_pd.shade[31][c], c);                               /* fullbright и 255 не темнеют */
        for (int32_t s = 0; s < BN_PAL_SHADES; ++s) {
            if (c < BN_PAL_FULLBRIGHT) BN_CHECK(g_pd.shade[s][c] < BN_PAL_FULLBRIGHT);   /* тень не светится */
            if (s > 0 && c < BN_PAL_FULLBRIGHT && lum(p, g_pd.shade[s][c]) > lum(p, g_pd.shade[s - 1][c]) + 60) nonmono++;
        }
        BN_CHECK(lum(p, g_pd.shade[31][c < BN_PAL_FULLBRIGHT ? c : 0]) <= 400);  /* тень 31 почти чёрная */
    }
    BN_CHECK_EQ_I64(nonmono, 0);                                                  /* тени темнеют монотонно */
    /* рампы: оттенок 0 темнее 15 */
    for (int32_t r = 0; r < BN_PAL_RAMPS; ++r) BN_CHECK(lum(p, bn_pal_index(r, 0)) < lum(p, bn_pal_index(r, 15)));
}

static void test_remaps(void)
{
    BN_CHECK_EQ_I64(g_pd.nremaps, BN_REMAP_COUNT);
    for (int32_t c = 0; c < 256; ++c) {
        BN_CHECK_EQ_I64(g_pd.remap[BN_REMAP_NONE][c], c);
        for (int32_t k = 0; k < g_pd.nremaps; ++k) {
            if (c >= BN_PAL_FULLBRIGHT) BN_CHECK_EQ_I64(g_pd.remap[k][c], c);       /* лампы не перекрашиваются */
            BN_CHECK_EQ_I64(g_pd.lookup[k][0][c], c == 255 ? 255 : g_pd.shade[0][g_pd.remap[k][c]]);
        }
    }
    /* синий → красный: рампа неба становится рампой кирпича, остальное не трогается */
    BN_CHECK_EQ_I64(g_pd.remap[BN_REMAP_BLUE_TO_RED][bn_pal_index(BN_RAMP_SKY, 9)], bn_pal_index(BN_RAMP_BRICK, 9));
    BN_CHECK_EQ_I64(g_pd.remap[BN_REMAP_BLUE_TO_RED][bn_pal_index(BN_RAMP_WOOD, 9)], bn_pal_index(BN_RAMP_WOOD, 9));
    /* «тревога» краснит: у результата красный канал преобладает */
    uint8_t a = g_pd.remap[BN_REMAP_RED_ALERT][bn_pal_index(BN_RAMP_GRAY, 12)];
    BN_CHECK(g_pd.pal.rgb[a][0] > g_pd.pal.rgb[a][1] && g_pd.pal.rgb[a][0] > g_pd.pal.rgb[a][2]);
    /* таблица доступа: pal по модулю, тень зажимается */
    BN_CHECK(bn_pal_lookup(&g_pd, BN_REMAP_COUNT, 0) == g_pd.lookup[0][0]);
    BN_CHECK(bn_pal_lookup(&g_pd, 1, 99) == g_pd.lookup[1][31]);
    BN_CHECK(bn_pal_lookup(&g_pd, 1, -5) == g_pd.lookup[1][0]);
}

static void test_transluc(void)
{
    const bn_palette *p = &g_pd.pal;
    int32_t far_off = 0;
    for (int32_t fg = 0; fg < 255; fg += 7)
        for (int32_t bg = 0; bg < 255; bg += 5) {
            uint8_t t = g_pd.transluc[fg][bg];
            BN_CHECK(t < BN_PAL_FULLBRIGHT);
            /* смесь ближе к фону, чем к переднему цвету (⅔ фона) — по яркости, с допуском */
            int32_t want = (lum(p, fg) + 2 * lum(p, bg)) / 3;
            int32_t got = lum(p, t);
            if (got - want > 400 || want - got > 400) far_off++;
        }
    BN_CHECK(far_off == 0);
    for (int32_t c = 0; c < 256; ++c) {
        BN_CHECK_EQ_I64(g_pd.transluc[255][c], c);
        BN_CHECK_EQ_I64(g_pd.transluc[c][255], c);
    }
}

static void test_file(void)
{
    bn_wbuf w;
    bn_wbuf_init(&w);
    bn_pal_write(&g_pd, &w);
    BN_CHECK(!w.failed);
    printf("bnpal: %zu bytes\n", w.size);
    BN_CHECK(bn_pal_read(&g_pd2, w.data, w.size) == 0);
    BN_CHECK(memcmp(g_pd.pal.rgb, g_pd2.pal.rgb, sizeof g_pd.pal.rgb) == 0);
    BN_CHECK(memcmp(g_pd.lookup, g_pd2.lookup, sizeof g_pd.lookup) == 0);
    BN_CHECK(memcmp(g_pd.transluc, g_pd2.transluc, sizeof g_pd.transluc) == 0);
    BN_CHECK_EQ_I64(g_pd2.nremaps, g_pd.nremaps);
    /* испорченный файл не читается: магия, версия, усечение, лишние байты */
    w.data[0] ^= 1;
    BN_CHECK(bn_pal_read(&g_pd2, w.data, w.size) != 0);
    w.data[0] ^= 1;
    w.data[8] = 2;
    BN_CHECK(bn_pal_read(&g_pd2, w.data, w.size) != 0);
    w.data[8] = 1;
    BN_CHECK(bn_pal_read(&g_pd2, w.data, w.size - 1) != 0);
    bn_wbuf_u8(&w, 0);
    BN_CHECK(bn_pal_read(&g_pd2, w.data, w.size) != 0);
    bn_wbuf_free(&w);
}

int main(void)
{
    bn_pal_make_base(&g_pd);
    BN_RUN(test_hashes);
    BN_RUN(test_shades);
    BN_RUN(test_remaps);
    BN_RUN(test_transluc);
    BN_RUN(test_file);
    BN_TEST_MAIN_END();
}
