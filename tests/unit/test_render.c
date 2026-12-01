/*
 * test_render.c — 3D-рендер SW8 (M2, ADR-0005):
 *   - фронтенд bn_vis: bunches, wallfront;
 *   - тайлы: эталонный хэш (палитру и таблицы проверяет test_pal.c);
 *   - golden-кадры: 10 камер на testbed / overlap / grid, хэш кадра 640×400 совпадает
 *     побайтно на native и wasm;
 *   - «без дыр»: на случайных камерах внутри карты каждый пиксель закрашен.
 *
 * Эталоны BN_*_FNV меняются только намеренно и с записью в DEVLOG (CLAUDE.md, п. 7).
 */
#include "bn_test.h"
#include <stdlib.h>
#include <string.h>
#include "core/bn_hash.h"
#include "core/bn_rng.h"
#include "render/palette.h"
#include "render/sw8/sw8.h"
#include "render/sw8/sw8_render.h"
#include "render/sw8/sw8_tiles.h"
#include "render/sw8/sw8_hud.h"
#include "render/sw8/sw8_vox.h"
#include "render/vis/bn_vis.h"
#include "world/bn_geom.h"
#include "world/bn_map_builder.h"
#include "world/bn_testmaps.h"
#include "world/bn_world.h"

#define BN_HUD_FNV      UINT64_C(0x0b00a40459e9dea7)
#define BN_TILT_FNV     UINT64_C(0x38fb9a608e82a58b)
#define BN_TILES_FNV    UINT64_C(0x2de2c7d8eec7d0db)
/* ADR-0012: широкий кадр 426×240 (квадратный пиксель, Hor+) — свои эталоны */
#define BN_WIDE_FNV     UINT64_C(0x172d6f0fbcdc103a)
#define BN_VISMAP_FNV   UINT64_C(0x84ca65d400a7cdcd)   /* M9.4: карты владельцев и виды (ADR-0011) */
#define BN_VOXMAP_FNV   UINT64_C(0x484c58664ed4dbaa)   /* M9.6: воксели (ADR-0014), 640×400 и 426×240 */

typedef struct {
    bn_testmap_id map;
    int32_t       param;
    int32_t       x, y, z, ang_build, horiz;
    uint64_t      fnv;
} golden_cam;

/* Камеры: x, y, z (z ×16, вниз), угол Build, horiz. Подписи — что должно быть в кадре. */
static const golden_cam k_golden[] = {
    { BN_TESTMAP_TESTBED, 0,   200,  200, -10240,  256,    0, UINT64_C(0xb3645b265c3c5831) }, /* A: колонна «F», пол, потолок */
    { BN_TESTMAP_TESTBED, 0,  1800, 1024, -10240,    0,    0, UINT64_C(0x9ab497951eb0ea8b) }, /* A → проём AB → B → C */
    { BN_TESTMAP_TESTBED, 0,  3000, 1024,  -8192,    0,    0, UINT64_C(0x304e37a416e721f5) }, /* B: наклон, ступень в C */
    { BN_TESTMAP_TESTBED, 0,  3584,  700,  -8192,  512, -100, UINT64_C(0x3f57bb97f355cedb) }, /* B: взгляд вниз на наклон */
    { BN_TESTMAP_TESTBED, 0,  3000, 4300,  -6144, 1700,   80, UINT64_C(0xb9d936b62a501172) }, /* D: небо, взгляд вверх; M5: тайл 30 («предмет») теперь свой, а не 30 % 25 */
    { BN_TESTMAP_TESTBED, 0,  6500, 1024, -11264, 1024,    0, UINT64_C(0x4ee6e215dbf2bb4b) }, /* C: туман (visibility 16) */
    { BN_TESTMAP_OVERLAP, 0,   512,  512,  -4096,    0,    0, UINT64_C(0x58e78127ae756e11) }, /* нижний «этаж» → сосед */
    { BN_TESTMAP_OVERLAP, 0,   512,  512, -20000,    0,    0, UINT64_C(0x21e7bca4fd564710) }, /* верхний «этаж» (тот же контур) */
    { BN_TESTMAP_GRID,   16, -7680, -7680, -10240,  224,    0, UINT64_C(0x6ea6b28eed856841) }, /* сетка 16×16 по диагонали */
    { BN_TESTMAP_GRID,   16,     0,   100, -10240, 1100,   40, UINT64_C(0x0ce67fb17d67c15d) }, /* сетка, наклон взгляда */
    /* M3: «витрина» — небо, спрайты всех типов, маски, прозрачность, наклоны */
    { BN_TESTMAP_SHOWCASE, 0, 2048, 3800,  -8192, 1536,    0, UINT64_C(0xcd99ecf2822b0494) }, /* старт: фонарь, бочки, навес */
    { BN_TESTMAP_SHOWCASE, 0, 2048, 1200,  -8192, 1536,   20, UINT64_C(0x59a706b3360b36ab) }, /* решётка, стекло, проём */
    { BN_TESTMAP_SHOWCASE, 0,  600, 3900,  -8192, 1792,    0, UINT64_C(0xa37891af68087f84) }, /* «часовые» в 3 ракурсах */
    { BN_TESTMAP_SHOWCASE, 0, 3300, 3600,  -6144, 1280,  -40, UINT64_C(0x6b53c604dc2867d0) }, /* красный, коврики */
    { BN_TESTMAP_SHOWCASE, 0, 2048, -300,  -8192, 1536,    0, UINT64_C(0x64f5d90ae3e17d94) }, /* дом: зеркало, плакат */
    { BN_TESTMAP_SHOWCASE, 0, -600, 2048,  -8192, 1024,    0, UINT64_C(0xe77bc6d1a441c6d1) }, /* зал зеркал */
    { BN_TESTMAP_SHOWCASE, 0, 1024, 2048,  -4000,    0,  100, UINT64_C(0xfba672701476f788) }, /* под наклонным навесом */
    { BN_TESTMAP_SHOWCASE, 0, 2300, 2048, -12000,    0, -150, UINT64_C(0x7d585cc569d807d2) }, /* пандус: наклон + ALIGN */
};
#define NGOLDEN ((int32_t)(sizeof k_golden / sizeof k_golden[0]))

static bn_vis       g_vis;           /* ~1 МБ — не на стеке */
static bn_tileset   g_ts;
static bn_paldata   g_pd;
static bn_voxset    g_vs;

static uint64_t frame_hash(const bn_frame8 *f)
{
    uint64_t h = BN_HASH_INIT;
    for (int32_t y = 0; y < f->height; ++y)
        h = bn_hash_bytes(h, f->pixels + (size_t)y * (size_t)f->pitch, (size_t)f->width);
    return h;
}

static bn_camera make_cam(const bn_world *w, int32_t x, int32_t y, int32_t z, int32_t ang_build, int32_t horiz)
{
    bn_camera c;
    c.x = x; c.y = y; c.z = z;
    c.ang = bn_angle_from_build(ang_build);
    c.horiz = horiz;
    c.sector = bn_updatesector_z(w, x, y, z, -1);
    return c;
}

/* ---- фронтенд ---- */

static void test_vis_room(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) return;
    BN_CHECK(bn_mb_begin_sector(w, -16384, 0) == 0);
    BN_CHECK(bn_mb_add_rect(w, 0, 0, 1024, 1024) == 0);
    BN_CHECK(bn_world_rebuild_derived(w) == 0);

    /* взгляд на северо-восток (−45°): видны северная и восточная стены, угол — в центре */
    bn_camera c = make_cam(w, 512, 512, -8192, 1792, 0);
    bn_view v;
    bn_view_setup(&v, &c, 640, 400);
    bn_vis_begin(&g_vis, w, &c, &v);
    bn_vis_scan_sector(&g_vis, c.sector);
    BN_CHECK_EQ_I64(g_vis.nwalls, 2);
    BN_CHECK_EQ_I64(g_vis.alive, 1);
    int32_t b = bn_vis_pick_closest(&g_vis);
    BN_CHECK(b >= 0);
    if (b >= 0) {
        const bn_vis_bunch *bb = &g_vis.bunches[b];
        BN_CHECK_EQ_I64(bb->x1, 0);
        BN_CHECK_EQ_I64(bb->x2, 639);
        const bn_vis_wall *a = &g_vis.walls[bb->first];
        BN_CHECK(a->next >= 0);
        if (a->next >= 0) {
            const bn_vis_wall *n = &g_vis.walls[a->next];
            BN_CHECK_EQ_I64(a->x2 + 1, n->x1);     /* соседние стены без зазора */
            BN_CHECK(a->x2 >= 318 && a->x2 <= 320); /* угол на оси взгляда */
            BN_CHECK_EQ_I64(n->next, -1);
        }
    }
    /* точка столкновения луча центральной колонки — у угла (1024, 0) */
    bn_vis_hit hit;
    bn_vis_column_hit(&g_vis, &g_vis.walls[0], 319, &hit);
    BN_CHECK(hit.px >= 1016 && hit.py <= 8);
    bn_vis_kill(&g_vis, b);
    BN_CHECK_EQ_I64(bn_vis_pick_closest(&g_vis), -1);
    bn_world_destroy(w);
}

static int32_t find_wall(const bn_world *w, bn_coord x1, bn_coord y1, bn_coord x2, bn_coord y2)
{
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
        if (a->x == x1 && a->y == y1 && b->x == x2 && b->y == y2) return i;
    }
    return -1;
}

static void test_vis_wallfront(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w && bn_testmap_build(w, BN_TESTMAP_TESTBED, 0) == 0);
    bn_camera c = make_cam(w, 512, 1024, -10240, 0, 0);
    bn_view v;
    bn_view_setup(&v, &c, 640, 400);
    bn_vis_begin(&g_vis, w, &c, &v);
    /* западная грань колонны (обход острова против часовой) и восточная стена A */
    int32_t pillar = find_wall(w, 768, 768, 768, 1280);
    if (pillar < 0) pillar = find_wall(w, 768, 1280, 768, 768);
    int32_t east = find_wall(w, 2048, 1152, 2048, 2048);
    if (east < 0) east = find_wall(w, 2048, 2048, 2048, 1152);
    BN_CHECK(pillar >= 0 && east >= 0);
    if (pillar >= 0 && east >= 0) {
        BN_CHECK_EQ_I64(bn_vis_wallfront(&g_vis, pillar, east), 1);
        BN_CHECK_EQ_I64(bn_vis_wallfront(&g_vis, east, pillar), 0);
    }
    /* сектор камеры сканируется один раз */
    bn_vis_scan_sector(&g_vis, c.sector);
    int32_t n = g_vis.nwalls;
    bn_vis_scan_sector(&g_vis, c.sector);
    BN_CHECK_EQ_I64(g_vis.nwalls, n);
    BN_CHECK(bn_vis_is_scanned(&g_vis, c.sector));
    bn_world_destroy(w);
}

/* ---- тайлы и тени ---- */

/* Кадр «8 направлений»: 0 — анфас, 4 — спина, 5–7 — отражённые 3–1; границы секторов по 45°. */
static void test_rot_frames(void)
{
    int fl;
    const bn_angle a = bn_angle_from_build(300);
    BN_CHECK_EQ_I64(bn_tile_rot_frame(a, a, &fl), 0);            BN_CHECK_EQ_I64(fl, 0);
    BN_CHECK_EQ_I64(bn_tile_rot_frame(a + BN_ANG_90, a, &fl), 2); BN_CHECK_EQ_I64(fl, 0);
    BN_CHECK_EQ_I64(bn_tile_rot_frame(a + BN_ANG_180, a, &fl), 4); BN_CHECK_EQ_I64(fl, 0);
    BN_CHECK_EQ_I64(bn_tile_rot_frame(a + BN_ANG_270, a, &fl), 2); BN_CHECK_EQ_I64(fl, 1);
    BN_CHECK_EQ_I64(bn_tile_rot_frame(a - 0x0FFFFFFFu, a, &fl), 0);   /* чуть меньше 22,5° — ещё анфас */
    BN_CHECK_EQ_I64(bn_tile_rot_frame(a + 0x10000000u, a, &fl), 1);   /* ровно 22,5° — уже кадр 1 */
    BN_CHECK_EQ_I64(bn_tile_rot_frame(a - 0x10000001u, a, &fl), 1); BN_CHECK_EQ_I64(fl, 1);
    for (uint32_t k = 0; k < 8; ++k) {
        int32_t f = bn_tile_rot_frame(a + k * 0x20000000u, a, &fl);
        BN_CHECK_EQ_I64(f, k <= 4 ? (int32_t)k : (int32_t)(8 - k));
        BN_CHECK_EQ_I64(fl, k > 4);
    }
}

static void test_tiles(void)
{
    uint64_t h = BN_HASH_INIT;
    int has255 = 0;
    for (int32_t i = 0; i < g_ts.count; ++i) {
        const bn_tile *t = &g_ts.tiles[i];
        size_t n = (size_t)1 << (t->wlog + t->hlog);
        h = bn_hash_u32(h, t->wlog);
        h = bn_hash_u32(h, t->hlog);
        h = bn_hash_u32(h, t->flags);
        h = bn_hash_u32(h, (uint32_t)(int32_t)t->xoff);
        h = bn_hash_u32(h, (uint32_t)(int32_t)t->yoff);
        h = bn_hash_bytes(h, t->data, n);
        if (!(t->flags & BN_TILE_MASKED))
            for (size_t k = 0; k < n; ++k) has255 |= t->data[k] == BN_COLOR_TRANSPARENT;
    }
    printf("tiles FNV-1a64 = 0x%016llx\n", (unsigned long long)h);
    BN_CHECK_EQ_U64(h, BN_TILES_FNV);
    BN_CHECK(!has255);    /* 255 — только в тайлах с BN_TILE_MASKED (маркер дыр в test_no_holes) */
}

/* ---- golden-кадры ---- */

static void test_golden(bn_sw8_renderer *r, bn_frame8 *f)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) return;
    for (int32_t i = 0; i < NGOLDEN; ++i) {
        const golden_cam *g = &k_golden[i];
        BN_CHECK(bn_testmap_build(w, g->map, g->param) == 0);
        bn_camera c = make_cam(w, g->x, g->y, g->z, g->ang_build, g->horiz);
        BN_CHECK(c.sector >= 0);
        bn_sw8_update_viewscreens(r, &g_ts, w);
        bn_sw8_stats st;
        bn_sw8_render_view(r, f, w, &c, NULL, &st);
        uint64_t h = frame_hash(f);
        printf("golden %d: sector=%d sectors=%d bunches=%d spans=%d sprites=%d masks=%d FNV=0x%016llx\n", (int)i,
               (int)c.sector, (int)st.sectors, (int)st.bunches, (int)st.spans, (int)st.sprites, (int)st.masks,
               (unsigned long long)h);
        BN_CHECK_EQ_I64(st.open_columns, 0);
        BN_CHECK_EQ_I64(st.overflow, 0);
        BN_CHECK_EQ_U64(h, g->fnv);
    }
    /* верхний «этаж» overlap: виден только свой сектор (рёбра не связаны) */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_OVERLAP, 0) == 0);
    bn_camera up = make_cam(w, 512, 512, -20000, 0, 0);
    bn_camera lo = make_cam(w, 512, 512, -4096, 0, 0);
    BN_CHECK_EQ_I64(up.sector, 1);
    BN_CHECK_EQ_I64(lo.sector, 0);
    bn_sw8_stats su, sl;
    bn_sw8_render_view(r, f, w, &up, NULL, &su);
    bn_sw8_render_view(r, f, w, &lo, NULL, &sl);
    BN_CHECK_EQ_I64(su.sectors, 1);
    BN_CHECK_EQ_I64(sl.sectors, 2);
    bn_world_destroy(w);
}

/* ---- зеркала, камера в тайл, HUD, наклон (M3) ---- */

static void test_mirrors(bn_sw8_renderer *r, bn_frame8 *f)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w && bn_testmap_build(w, BN_TESTMAP_SHOWCASE, 0) == 0);
    if (!w) return;
    /* зал: два зеркала друг напротив друга → зеркало в зеркале, глубина 2 */
    bn_camera c = make_cam(w, -1280, 2800, -8192, 1536, 0);
    bn_sw8_stats st;
    bn_sw8_render_view(r, f, w, &c, NULL, &st);
    printf("mirrors: hall views=%d depth=%d\n", (int)st.mirrors, (int)st.mirror_depth);
    BN_CHECK_EQ_I64(st.mirror_depth, 2);
    BN_CHECK(st.mirrors >= 2);
    BN_CHECK_EQ_I64(st.open_columns, 0);
    /* одно зеркало в доме: глубина 1 */
    c = make_cam(w, 2048, -1000, -8192, 1536, 0);
    bn_sw8_render_view(r, f, w, &c, NULL, &st);
    BN_CHECK_EQ_I64(st.mirror_depth, 1);
    BN_CHECK_EQ_I64(st.mirrors, 1);
    /* без зеркал в кадре: 0 */
    c = make_cam(w, 2048, 3800, -8192, 512, 0);
    bn_sw8_render_view(r, f, w, &c, NULL, &st);
    BN_CHECK_EQ_I64(st.mirrors, 0);

    /* камера в тайл: экран перерисован, в нём нет прозрачных пикселей */
    bn_tile *scr = &g_ts.tiles[BN_PIC_VIEWSCREEN];
    const size_t n = (size_t)1 << (scr->wlog + scr->hlog);
    uint64_t before = bn_hash_bytes(BN_HASH_INIT, scr->data, n);
    for (size_t k = 0; k < n; ++k) scr->data[k] = 0;
    BN_CHECK_EQ_I64(bn_sw8_update_viewscreens(r, &g_ts, w), 1);
    uint64_t after = bn_hash_bytes(BN_HASH_INIT, scr->data, n);
    int has255 = 0, nonzero = 0;
    for (size_t k = 0; k < n; ++k) { has255 |= scr->data[k] == 255; nonzero += scr->data[k] != 0; }
    BN_CHECK(!has255);
    BN_CHECK(nonzero > (int)(n / 2));
    BN_CHECK(after != BN_HASH_INIT);
    (void)before;
    bn_world_destroy(w);
}

static void test_rotatesprite(bn_frame8 *f)
{
    /* 1:1 без поворота, левый верхний угол: пиксели = тексели (тень 0 — тождество) */
    const bn_tile *t = &g_ts.tiles[BN_PIC_TEST_F];
    bn_sw8_src src = bn_sw8_src_tile(t);
    memset(f->pixels, 0, (size_t)f->pitch * (size_t)f->height);
    bn_sw8_rotatesprite(f, &src, &g_pd, 10 << 16, 20 << 16, 65536, 0, 0, 0, BN_RS_NOSCALE | BN_RS_TOPLEFT, NULL);
    int bad = 0;
    for (int32_t u = 0; u < 64; ++u)
        for (int32_t v = 0; v < 64; ++v) bad += f->pixels[(20 + v) * f->pitch + 10 + u] != t->data[(u << 6) | v];
    BN_CHECK_EQ_I64(bad, 0);
    BN_CHECK_EQ_I64(f->pixels[19 * f->pitch + 10], 0);       /* за пределами — не тронуто */
    BN_CHECK_EQ_I64(f->pixels[20 * f->pitch + 74], 0);
    /* масштаб 2 в виртуальных координатах на 640×400: тексель = 2×2 пикселя */
    memset(f->pixels, 0, (size_t)f->pitch * (size_t)f->height);
    bn_sw8_rotatesprite(f, &src, &g_pd, 0, 0, 65536, 0, 0, 0, BN_RS_TOPLEFT, NULL);
    bad = 0;
    for (int32_t y = 0; y < 128; ++y)
        for (int32_t x = 0; x < 128; ++x) bad += f->pixels[y * f->pitch + x] != t->data[((x / 2) << 6) | (y / 2)];
    BN_CHECK_EQ_I64(bad, 0);
    /* поворот на 90° на кадре с квадратным пикселем (400×300 → 4:3): тексель (u, v) уходит в
     * точку, повёрнутую по часовой стрелке вокруг центра */
    uint8_t *sq = (uint8_t *)calloc(400 * 300, 1);
    BN_CHECK(sq != NULL);
    if (!sq) return;
    bn_frame8 g = { sq, 400, 300, 400 };
    bn_sw8_rotatesprite(&g, &src, &g_pd, 200 << 16, 150 << 16, 65536, BN_ANG_90, 0, 0, BN_RS_NOSCALE, NULL);
    bad = 0;
    for (int32_t v = 0; v < 64; ++v)
        for (int32_t u = 0; u < 64; ++u) {
            /* смещение текселя от центра (u−31,5; v−31,5) после поворота на 90° по часовой: (−dv, du) */
            int32_t x = 200 - (v - 32) - 1, y = 150 + (u - 32);
            bad += sq[y * 400 + x] != t->data[(u << 6) | v];
        }
    BN_CHECK_EQ_I64(bad, 0);
    free(sq);
}

/* HUD поверх кадра витрины и наклон экрана: эталонные хэши (native = wasm). */
static void test_hud_and_tilt(bn_sw8_renderer *r, bn_frame8 *f)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w && bn_testmap_build(w, BN_TESTMAP_SHOWCASE, 0) == 0);
    if (!w) return;
    bn_sw8_update_viewscreens(r, &g_ts, w);
    bn_camera c = make_cam(w, 2048, 3800, -8192, 1536, 0);
    uint8_t *buf = (uint8_t *)malloc((size_t)f->pitch * (size_t)f->height);
    BN_CHECK(buf != NULL);
    if (!buf) { bn_world_destroy(w); return; }
    bn_frame8 tf = { buf, f->width, f->height, f->pitch };
    bn_sw8_render_view(r, &tf, w, &c, NULL, NULL);
    /* наклон 8° с масштабом 1,15 */
    memset(f->pixels, 0, (size_t)f->pitch * (size_t)f->height);
    bn_sw8_src fs = bn_sw8_src_frame(&tf);
    bn_sw8_rotatesprite(f, &fs, &g_pd, f->width << 15, f->height << 15, 75366, (bn_angle)(BN_ANG_90 / 90 * 8), 0, 0,
                        BN_RS_NOSCALE | BN_RS_NOSHADE | BN_RS_NOMASK, NULL);
    uint64_t ht = frame_hash(f);
    int32_t black = 0;
    for (int32_t k = 0; k < f->pitch * f->height; ++k) black += f->pixels[k] == 0;
    printf("tilt FNV=0x%016llx black=%d\n", (unsigned long long)ht, (int)black);
    BN_CHECK_EQ_U64(ht, BN_TILT_FNV);
    BN_CHECK(black < f->pitch * f->height / 50);       /* масштаб 1,15 прячет углы почти целиком */
    /* HUD: прицел, полупрозрачная панель, повёрнутый «F» с перекраской */
    bn_sw8_src cross = bn_sw8_src_tile(&g_ts.tiles[BN_PIC_CROSSHAIR]);
    bn_sw8_src panel = bn_sw8_src_tile(&g_ts.tiles[BN_PIC_HUD_PANEL]);
    bn_sw8_src ff = bn_sw8_src_tile(&g_ts.tiles[BN_PIC_TEST_F]);
    bn_sw8_rotatesprite(f, &cross, &g_pd, 160 << 16, 100 << 16, 65536, 0, 0, 0, 0, NULL);
    bn_sw8_rotatesprite(f, &panel, &g_pd, 252 << 16, 182 << 16, 65536, 0, 0, 0, BN_RS_TRANS | BN_RS_TRANS_REV, NULL);
    bn_sw8_rect clip = { 0, 0, 200, 150 };
    bn_sw8_rotatesprite(f, &ff, &g_pd, 40 << 16, 40 << 16, 49152, BN_ANG_90 / 3, 4, BN_REMAP_GRAY, BN_RS_XFLIP, &clip);
    uint64_t hh = frame_hash(f);
    printf("hud FNV=0x%016llx\n", (unsigned long long)hh);
    BN_CHECK_EQ_U64(hh, BN_HUD_FNV);
    free(buf);
    bn_world_destroy(w);
}

/* ---- «без дыр» ---- */

static int64_t dist2_to_segment(int64_t px, int64_t py, int64_t ax, int64_t ay, int64_t bx, int64_t by)
{
    int64_t ex = bx - ax, ey = by - ay, qx = px - ax, qy = py - ay;
    int64_t len2 = ex * ex + ey * ey, dot = ex * qx + ey * qy;
    if (len2 == 0 || dot <= 0) return qx * qx + qy * qy;
    if (dot >= len2) { int64_t rx = px - bx, ry = py - by; return rx * rx + ry * ry; }
    int64_t cross = ex * qy - ey * qx;
    return (cross / len2) * cross + ((cross % len2) * cross) / len2;   /* cross² / len2 без переполнения */
}

static int far_from_walls(const bn_world *w, bn_coord x, bn_coord y, int64_t min_d)
{
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
        if (dist2_to_segment(x, y, a->x, a->y, b->x, b->y) < min_d * min_d) return 0;
    }
    return 1;
}

static void no_holes_on(bn_sw8_renderer *r, bn_frame8 *f, bn_testmap_id id, int32_t param, int32_t count, uint64_t seed)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w && bn_testmap_build(w, id, param) == 0);
    if (!w) return;
    bn_rng rng;
    bn_rng_seed(&rng, seed, 11u);
    bn_sw8_opts opts;
    opts.no_clear = 1;
    opts.clear_color = 0;
    int32_t done = 0, bad = 0, tries = 0;
    const bn_bbox *bb = &w->map_bbox;
    while (done < count && tries < count * 50) {
        ++tries;
        bn_coord x = (bn_coord)bn_rng_range(&rng, bb->x0, bb->x1);
        bn_coord y = (bn_coord)bn_rng_range(&rng, bb->y0, bb->y1);
        int32_t s = bn_updatesector(w, x, y, -1);
        if (s < 0 || !far_from_walls(w, x, y, 4)) continue;
        bn_coord cz, fz;
        bn_getzsofslope(w, s, x, y, &cz, &fz);
        if (fz - cz < 1024) continue;
        bn_camera c;
        c.x = x; c.y = y;
        c.z = (bn_coord)bn_rng_range(&rng, cz + 256, fz - 256);
        c.ang = bn_rng_u32(&rng);
        c.horiz = (int32_t)bn_rng_range(&rng, -150, 150);
        c.sector = s;
        memset(f->pixels, BN_COLOR_TRANSPARENT, (size_t)f->pitch * (size_t)f->height);
        bn_sw8_stats st;
        bn_sw8_render_view(r, f, w, &c, &opts, &st);
        int32_t holes = 0;
        for (int32_t k = 0; k < f->pitch * f->height; ++k) holes += f->pixels[k] == BN_COLOR_TRANSPARENT;
        if (holes || st.open_columns) {
            if (bad < 5)
                fprintf(stderr, "holes=%d open=%d at cam %d,%d,%d ang=%u horiz=%d sector=%d\n", (int)holes,
                        (int)st.open_columns, (int)c.x, (int)c.y, (int)c.z, (unsigned)(c.ang >> 21), (int)c.horiz, (int)s);
            ++bad;
        }
        ++done;
    }
    printf("no-holes: map %d: %d cameras, %d with holes\n", (int)id, (int)done, (int)bad);
    BN_CHECK_EQ_I64(done, count);
    BN_CHECK_EQ_I64(bad, 0);
    bn_world_destroy(w);
}

/* M9.4 (ADR-0011): SW8 как оракул видимости для GPU. На golden-камерах (включая зеркала) и на
 * карте порталов (стены-порталы, TROR, вода):
 *   - кадр с картой владельцев побайтно тот же, что обычный (golden не меняются);
 *   - режим «только видимость» даёт те же отрезки владельцев и те же виды;
 *   - отрезки не пересекаются и лежат в кадре;
 *   - видов столько же, сколько вложенных у SW8 + основной; дерево видов согласовано;
 *   - закрытый кадр — у каждого пикселя есть владелец; владелец — существующий вид и сектор;
 *   - общий хэш карт и видов — эталон native = wasm. */
static bn_sw8_visibility g_visout;

static void test_visibility(bn_sw8_renderer *r, bn_frame8 *f)
{
    static const struct { bn_testmap_id map; int32_t x, y, z, ang, horiz; } extra[] = {
        { BN_TESTMAP_SHOWCASE, -1280,  2800,  -8192, 1536,    0 },   /* зал зеркал: глубина 2 */
        { BN_TESTMAP_PORTALS,  -2560,  3200, -10240, 1536,    0 },   /* будка: зал внутри */
        { BN_TESTMAP_PORTALS, -14336,   800, -10240, 1536,    0 },   /* зал через тамбур */
        { BN_TESTMAP_PORTALS,  -1400,  -256, -10240,    0,    0 },   /* петля */
        { BN_TESTMAP_PORTALS,   1600,  2560, -43008,    0, -120 },   /* 3-й этаж: вниз на два этажа */
        { BN_TESTMAP_PORTALS,   2300,  2560, -10240,    0,  180 },   /* атриум снизу */
        { BN_TESTMAP_PORTALS,  -2560,  5300,  -9000,  512, -110 },   /* бассейн сверху */
        { BN_TESTMAP_PORTALS,  -2560,  6000,   4000,  512,  120 },   /* из-под воды вверх */
        { BN_TESTMAP_SPIRAL,    1300,   768, -10240, 1024,    0 },   /* «спираль»: комната A (в ней же — коридор C5) */
        { BN_TESTMAP_SPIRAL,    -256,   768, -10240,    0,    0 },   /* «спираль»: коридор C5 внутри A */
    };
    const int32_t W = f->width, H = f->height, n = NGOLDEN + (int32_t)(sizeof extra / sizeof extra[0]);
    uint32_t *own1 = (uint32_t *)malloc((size_t)W * (size_t)H * sizeof(uint32_t));
    uint32_t *own2 = (uint32_t *)malloc((size_t)W * (size_t)H * sizeof(uint32_t));
    bn_world *w = bn_world_create();
    BN_CHECK(own1 && own2 && w);
    if (!own1 || !own2 || !w) { free(own1); free(own2); bn_world_destroy(w); return; }
    uint64_t fold = BN_HASH_INIT;
    int32_t nested = 0, maxviews = 0, maxruns = 0;
    for (int32_t i = 0; i < n; ++i) {
        bn_camera c;
        if (i < NGOLDEN) {
            const golden_cam *g = &k_golden[i];
            BN_CHECK(bn_testmap_build(w, g->map, g->param) == 0);
            c = make_cam(w, g->x, g->y, g->z, g->ang_build, g->horiz);
        } else {
            BN_CHECK(bn_testmap_build(w, extra[i - NGOLDEN].map, 0) == 0);
            c = make_cam(w, extra[i - NGOLDEN].x, extra[i - NGOLDEN].y, extra[i - NGOLDEN].z, extra[i - NGOLDEN].ang,
                         extra[i - NGOLDEN].horiz);
            c.sector = bn_updatesector_z(w, c.x, c.y, c.z, -1);
        }
        bn_sw8_stats sa, sb, sc;
        bn_sw8_render_view(r, f, w, &c, NULL, &sa);
        const uint64_t ha = frame_hash(f);
        bn_sw8_render_visibility(r, &g_visout, f, 0, 0, w, &c, &sb);
        BN_CHECK_EQ_U64(frame_hash(f), ha);
        const int32_t nv = g_visout.nviews, nruns = g_visout.nruns;
        const uint64_t hruns = bn_hash_bytes(BN_HASH_INIT, g_visout.runs, (size_t)nruns * 4 * sizeof(uint32_t));
        BN_CHECK(!g_visout.overflow);
        BN_CHECK_EQ_I64(nv, sa.mirrors + 1);
        bn_sw8_visibility_owner_map(&g_visout, own1);
        bn_sw8_render_visibility(r, &g_visout, NULL, W, H, w, &c, &sc);
        BN_CHECK_EQ_I64(g_visout.nviews, nv);
        BN_CHECK_EQ_I64(g_visout.nruns, nruns);
        BN_CHECK_EQ_U64(bn_hash_bytes(BN_HASH_INIT, g_visout.runs, (size_t)nruns * 4 * sizeof(uint32_t)), hruns);
        /* отрезки в кадре и не пересекаются: сумма длин = закрашенные пиксели карты */
        int64_t covered = 0;
        int32_t badrun = 0;
        for (int32_t k = 0; k < g_visout.nruns; ++k) {
            const uint32_t *e = g_visout.runs + 4 * (size_t)k;
            if (e[0] >= (uint32_t)W || e[1] > e[2] || e[2] >= (uint32_t)H || !e[3]) badrun++;
            else covered += (int64_t)(e[2] - e[1] + 1);
        }
        BN_CHECK_EQ_I64(badrun, 0);
        bn_sw8_visibility_owner_map(&g_visout, own2);
        BN_CHECK(memcmp(own1, own2, (size_t)W * (size_t)H * sizeof(uint32_t)) == 0);
        int32_t none = 0, badown = 0;
        for (int32_t k = 0; k < W * H; ++k) {
            const uint32_t o = own2[k];
            if (!o) { none++; continue; }
            if (BN_SW8_OWNER_VIEW(o) >= nv || BN_SW8_OWNER_SECTOR(o) < 0 || BN_SW8_OWNER_SECTOR(o) >= w->numsectors) badown++;
        }
        if (sa.open_columns == 0) BN_CHECK_EQ_I64(none, 0);
        BN_CHECK_EQ_I64(covered, (int64_t)W * H - none);
        BN_CHECK_EQ_I64(badown, 0);
        for (int32_t v = 0; v < nv; ++v) {
            const bn_sw8_viewinfo *vi = &g_visout.views[v];
            BN_CHECK(vi->end >= v && vi->end < nv);
            if (v == 0) { BN_CHECK(vi->parent == -1 && vi->kind == BN_SW8_VK_MAIN && vi->end == nv - 1); }
            else {
                const bn_sw8_viewinfo *pv = &g_visout.views[vi->parent];
                BN_CHECK(vi->parent >= 0 && vi->parent < v && vi->end <= pv->end && vi->depth == pv->depth + 1);
                BN_CHECK(vi->kind == BN_SW8_VK_PLANE ? vi->sector >= 0 : vi->wall >= 0);
                BN_CHECK_EQ_I64(vi->mirrored, pv->mirrored ^ (vi->kind == BN_SW8_VK_MIRROR));
            }
            BN_CHECK(vi->spr0 + vi->nspr <= g_visout.nsprites && vi->mask0 + vi->nmask <= g_visout.nmasks);
            const int32_t row[] = { vi->cam.x, vi->cam.y, vi->cam.z, (int32_t)vi->cam.ang, vi->cam.sector, vi->kind, vi->parent,
                                    vi->end, vi->mirrored, vi->plane_view, vi->clip_on, vi->wall, vi->sector, vi->floor,
                                    vi->water, vi->nspr, vi->nmask };
            fold = bn_hash_bytes(fold, row, sizeof row);
        }
        fold = bn_hash_bytes(fold, own2, (size_t)W * (size_t)H * sizeof(uint32_t));
        fold = bn_hash_bytes(fold, g_visout.sprites, (size_t)g_visout.nsprites * sizeof(int32_t));
        fold = bn_hash_bytes(fold, g_visout.masks, (size_t)g_visout.nmasks * sizeof(int32_t));
        nested += nv > 1;
        if (nv > maxviews) maxviews = nv;
        if (g_visout.nruns > maxruns) maxruns = g_visout.nruns;
    }
    printf("visibility: %d cameras, %d with nested views (up to %d views), up to %d runs, FNV=0x%016llx\n", (int)n,
           (int)nested, (int)maxviews, (int)maxruns, (unsigned long long)fold);
    BN_CHECK(nested >= 8);
    BN_CHECK_EQ_U64(fold, BN_VISMAP_FNV);
    bn_world_destroy(w);
    bn_sw8_visibility_free(&g_visout);
    free(own1);
    free(own2);
}

/* ADR-0012: кадр 426×240 — квадратный пиксель, вертикальный обзор как у 4:3 (Hor+). Проверки:
 *   - проекция: focal = focal_y = 160, обзор шире 90°; наклон взгляда — в опорных пикселях
 *     (сдвиг 100 у 640×400 → 60 у 426×240: угол тот же); у 640×400 всё как раньше;
 *   - те же камеры, что golden M2–M8, в широком кадре — без дыр и закрыты; свёртка кадров —
 *     эталон native = wasm (BN_WIDE_FNV). */
static void test_wide(bn_sw8_renderer *r)
{
    bn_camera c0;
    memset(&c0, 0, sizeof c0);
    c0.horiz = 100;
    bn_view v;
    bn_view_setup(&v, &c0, 426, 240);
    BN_CHECK(bn_frame_wide(426, 240) && !bn_frame_wide(640, 400) && !bn_frame_wide(320, 200));
    BN_CHECK_EQ_I64(v.focal, 160);
    BN_CHECK_EQ_I64(v.focal_y_q16, (int64_t)160 << 16);
    BN_CHECK_EQ_I64(v.cx, 213);
    BN_CHECK_EQ_I64(v.horizon, 120 + 60);
    bn_view_setup(&v, &c0, 640, 400);
    BN_CHECK_EQ_I64(v.focal, 320);
    BN_CHECK_EQ_I64(v.horizon, 200 + 100);
    c0.horiz = -100;
    bn_view_setup(&v, &c0, 426, 240);
    BN_CHECK_EQ_I64(v.horizon, 120 - 60);

    bn_frame8 f;
    f.width = BN_SW8_DEFAULT_W;
    f.height = BN_SW8_DEFAULT_H;
    f.pitch = BN_SW8_DEFAULT_W;
    f.pixels = (uint8_t *)calloc((size_t)f.pitch * (size_t)f.height, 1);
    bn_world *w = bn_world_create();
    BN_CHECK(f.pixels && w && f.width == 426 && f.height == 240);
    if (!f.pixels || !w) { free(f.pixels); bn_world_destroy(w); return; }
    uint64_t fold = BN_HASH_INIT;
    for (int32_t i = 0; i < NGOLDEN; ++i) {
        const golden_cam *g = &k_golden[i];
        BN_CHECK(bn_testmap_build(w, g->map, g->param) == 0);
        bn_camera c = make_cam(w, g->x, g->y, g->z, g->ang_build, g->horiz);
        bn_sw8_update_viewscreens(r, &g_ts, w);
        bn_sw8_opts o;
        o.no_clear = 0;
        o.clear_color = BN_COLOR_TRANSPARENT;
        bn_sw8_stats st;
        bn_sw8_render_view(r, &f, w, &c, &o, &st);
        int32_t holes = 0;
        for (int32_t k = 0; k < f.pitch * f.height; ++k) holes += f.pixels[k] == BN_COLOR_TRANSPARENT;
        BN_CHECK_EQ_I64(st.open_columns, 0);
        BN_CHECK_EQ_I64(holes, 0);
        fold = bn_hash_u64(fold, frame_hash(&f));
    }
    printf("wide 426x240: %d cameras, FNV=0x%016llx\n", (int)NGOLDEN, (unsigned long long)fold);
    BN_CHECK_EQ_U64(fold, BN_WIDE_FNV);
    bn_world_destroy(w);
    free(f.pixels);
}

/* M9.6 (ADR-0014): галерея вокселей — модели рисуются (кадр отличается от «лиц» без набора),
 * спрайты типа 3 без модели — «лицом», кадры 640×400 и 426×240 одинаковы на native и wasm. */
static void test_voxels(bn_sw8_renderer *r, bn_frame8 *f)
{
    static const int32_t cams[][5] = {
        { 2048, 2950, -6144, 1536,   0 },      /* старт: колонна, бочки, аптечки, дерево */
        { 1700, 2900, -4000, 1350, -40 },      /* вплотную: бочка, фонарь, аптечка за колонной */
        { 3000, 1200, -6000,  512, -30 },      /* ящики, полупрозрачная бочка, ключ */
        { 3800, 1500, -6000,    0,   0 },      /* ниша: фонарь выше потолка */
        { 2048, 1000, -6000, 1536,   0 },      /* зеркало: модели в отражённом виде */
        { 1300, 2700, -9000, 1600, -140 },     /* сверху вниз: верхние грани, AO */
    };
    bn_world *w = bn_world_create();
    BN_CHECK(w && bn_testmap_build(w, BN_TESTMAP_VOXELS, 0) == 0);
    if (!w) return;
    bn_frame8 wf;
    wf.width = BN_SW8_DEFAULT_W; wf.height = BN_SW8_DEFAULT_H; wf.pitch = BN_SW8_DEFAULT_W;
    wf.pixels = (uint8_t *)calloc((size_t)wf.pitch * (size_t)wf.height, 1);
    BN_CHECK(wf.pixels != NULL);
    uint64_t fold = BN_HASH_INIT;
    int32_t differ = 0;
    for (int32_t i = 0; wf.pixels && i < (int32_t)(sizeof cams / sizeof cams[0]); ++i) {
        bn_camera c = make_cam(w, cams[i][0], cams[i][1], cams[i][2], cams[i][3], cams[i][4]);
        uint64_t with_models = 0;
        for (int32_t k = 0; k < 3; ++k) {
            bn_frame8 *fr = k == 1 ? &wf : f;
            g_ts.vox = k == 2 ? NULL : &g_vs;                 /* 2 — без моделей: «лица» */
            bn_sw8_opts o;
            o.no_clear = 0;
            o.clear_color = BN_COLOR_TRANSPARENT;
            bn_sw8_stats st;
            bn_sw8_render_view(r, fr, w, &c, &o, &st);
            int32_t holes = 0;
            for (int32_t p = 0; p < fr->pitch * fr->height; ++p) holes += fr->pixels[p] == BN_COLOR_TRANSPARENT;
            BN_CHECK_EQ_I64(holes, 0);
            const uint64_t h = frame_hash(fr);
            if (k == 0) with_models = h;
            if (k < 2) fold = bn_hash_u64(fold, h);
            else differ += h != with_models;                  /* «лица» ≠ модели */
        }
    }
    g_ts.vox = &g_vs;
    printf("voxels: %d cameras (640x400 + 426x240), %d differ from flat sprites, FNV=0x%016llx\n",
           (int)(sizeof cams / sizeof cams[0]), (int)differ, (unsigned long long)fold);
    BN_CHECK(differ >= 5);
    BN_CHECK_EQ_U64(fold, BN_VOXMAP_FNV);
    free(wf.pixels);
    bn_world_destroy(w);
}

int main(void)
{
    bn_pal_make_base(&g_pd);
    BN_CHECK(bn_tileset_make_test(&g_ts) == 0);
    bn_voxset_init(&g_vs);
    BN_CHECK(bn_voxset_make_builtin(&g_vs) == 0);
    g_ts.vox = &g_vs;                                   /* M9.6: на прежних картах спрайтов типа 3 нет */
    bn_sw8_renderer *r = bn_sw8_renderer_create(&g_ts, &g_pd);
    BN_CHECK(r != NULL);
    bn_frame8 f;
    f.width = BN_SW8_CLASSIC_W;
    f.height = BN_SW8_CLASSIC_H;
    f.pitch = BN_SW8_CLASSIC_W;
    f.pixels = (uint8_t *)calloc((size_t)f.pitch * (size_t)f.height, 1);
    BN_CHECK(f.pixels != NULL);
    if (!r || !f.pixels) BN_TEST_MAIN_END();

    BN_RUN(test_vis_room);
    BN_RUN(test_vis_wallfront);
    BN_RUN(test_tiles);
    BN_RUN(test_rot_frames);
    test_golden(r, &f);
    test_mirrors(r, &f);
    test_visibility(r, &f);
    test_wide(r);
    test_voxels(r, &f);
    test_rotatesprite(&f);
    test_hud_and_tilt(r, &f);
    no_holes_on(r, &f, BN_TESTMAP_TESTBED, 0, 300, 1);
    no_holes_on(r, &f, BN_TESTMAP_GRID, 12, 200, 2);
    no_holes_on(r, &f, BN_TESTMAP_OVERLAP, 0, 100, 3);
    no_holes_on(r, &f, BN_TESTMAP_SHOWCASE, 0, 200, 4);
    no_holes_on(r, &f, BN_TESTMAP_PORTALS, 0, 300, 5);     /* M8: вложенные виды порталов и TROR */
    no_holes_on(r, &f, BN_TESTMAP_SPIRAL, 0, 200, 6);      /* M9.4: перекрывающиеся секторы на одной высоте */
    no_holes_on(r, &f, BN_TESTMAP_VOXELS, 0, 200, 7);      /* M9.6: воксели */

    bn_sw8_renderer_destroy(r);
    bn_tileset_free(&g_ts);
    bn_voxset_free(&g_vs);
    free(f.pixels);
    BN_TEST_MAIN_END();
}
