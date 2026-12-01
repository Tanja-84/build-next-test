/*
 * test_sw8.c — первый golden-тест SW8 (ADR-0005): тестовый кадр с фиксированными
 * параметрами побайтно совпадает с эталонным хэшем на native и wasm.
 */
#include "bn_test.h"
#include <stdlib.h>
#include "render/sw8/sw8.h"
#include "render/palette.h"
#include "core/bn_hash.h"
#include "render/sw8/sw8_map2d.h"
#include "world/bn_world.h"
#include "world/bn_geom.h"
#include "world/bn_testmaps.h"

#define BN_TESTCARD_FNV UINT64_C(0x618d64ba82432b89)
#define BN_MAP2D_TESTBED_FNV UINT64_C(0xf243defbaf0209ae)
#define BN_PALETTE_FNV  UINT64_C(0x7c3370b8b1847292)

static bn_frame8 make_frame(void)
{
    bn_frame8 f;
    f.width = BN_SW8_CLASSIC_W;
    f.height = BN_SW8_CLASSIC_H;
    f.pitch = BN_SW8_CLASSIC_W;
    f.pixels = (uint8_t *)calloc((size_t)f.pitch * (size_t)f.height, 1);
    return f;
}

static uint64_t frame_hash(const bn_frame8 *f)
{
    uint64_t h = BN_HASH_INIT;
    for (int32_t y = 0; y < f->height; ++y)
        h = bn_hash_bytes(h, f->pixels + y * f->pitch, (size_t)f->width);
    return h;
}

static void test_palette(void)
{
    bn_palette p;
    bn_palette_make_test(&p);
    BN_CHECK_EQ_I64(p.rgb[0][0] + p.rgb[0][1] + p.rgb[0][2], 0);
    BN_CHECK_EQ_I64(p.rgb[BN_TC_WHITE][0], 255);
    uint64_t h = bn_hash_bytes(BN_HASH_INIT, p.rgb, sizeof p.rgb);
    printf("palette FNV-1a64 = 0x%016llx\n", (unsigned long long)h);
    BN_CHECK_EQ_U64(h, BN_PALETTE_FNV);
}

static void test_golden_testcard(void)
{
    bn_frame8 f = make_frame();
    BN_CHECK(f.pixels != NULL);
    if (!f.pixels) return;
    bn_testcard_params p = { 123u, 32768, 60u, 144u, 0u };
    bn_sw8_testcard(&f, &p);
    uint64_t h = frame_hash(&f);
    printf("testcard FNV-1a64 = 0x%016llx\n", (unsigned long long)h);
    BN_CHECK_EQ_U64(h, BN_TESTCARD_FNV);
    /* ячейка палитры с индексом 0x57 стоит на своём месте */
    BN_CHECK_EQ_I64(f.pixels[(72 + 5 * 10 + 2) * f.pitch + 16 + 7 * 14 + 2], 0x57);
    free(f.pixels);
}

static void test_interpolation_moves_bar(void)
{
    bn_frame8 a = make_frame(), b = make_frame();
    if (!a.pixels || !b.pixels) { BN_CHECK(0); free(a.pixels); free(b.pixels); return; }
    bn_testcard_params pa = { 100u, 0, 60u, 60u, 0u };
    bn_testcard_params pb = { 100u, 49152, 60u, 60u, 0u };      /* 3/4 тика: полоса сдвигается на 4 px */
    bn_sw8_testcard(&a, &pa);
    bn_sw8_testcard(&b, &pb);
    /* находим левый край полосы (акцентный цвет) в ряду полосы */
    int32_t row = 300 + 10, xa = -1, xb = -1;
    for (int32_t x = 0; x < a.width; ++x) {
        if (xa < 0 && a.pixels[row * a.pitch + x] == BN_TC_ACCENT + 6) xa = x;
        if (xb < 0 && b.pixels[row * b.pitch + x] == BN_TC_ACCENT + 6) xb = x;
    }
    BN_CHECK(xa >= 0 && xb >= 0);
    BN_CHECK_EQ_I64(xb - xa, 4);
    free(a.pixels);
    free(b.pixels);
}

static void test_map2d_golden(void)
{
    bn_world *w = bn_world_create();
    bn_frame8 f = make_frame();
    BN_CHECK(w && f.pixels);
    if (!w || !f.pixels) { bn_world_destroy(w); free(f.pixels); return; }
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    bn_map2d_view v;
    bn_map2d_fit(w, &f, 28, &v);
    v.show_probe = 1;
    v.probe_x = 3584;
    v.probe_y = 3584;
    v.highlight_sector = bn_updatesector(w, v.probe_x, v.probe_y, -1);
    BN_CHECK_EQ_I64(v.highlight_sector, 6);
    bn_sw8_map2d(&f, w, &v);
    uint64_t h = frame_hash(&f);
    printf("map2d testbed FNV-1a64 = 0x%016llx\n", (unsigned long long)h);
    BN_CHECK_EQ_U64(h, BN_MAP2D_TESTBED_FNV);
    /* 6 стен-порталов из 3 проёмов видны красными: хотя бы по несколько пикселей */
    int32_t red = 0;
    for (int32_t i = 0; i < f.width * f.height; ++i) red += f.pixels[i] == (uint8_t)(1 * 16 + 11);
    BN_CHECK(red >= 6 * 8);
    bn_world_destroy(w);
    free(f.pixels);
}

int main(void)
{
    BN_RUN(test_palette);
    BN_RUN(test_golden_testcard);
    BN_RUN(test_interpolation_moves_bar);
    BN_RUN(test_map2d_golden);
    BN_TEST_MAIN_END();
}
