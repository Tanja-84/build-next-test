/*
 * test_portal.c — порталы M8 (ADR-0009): целочисленные преобразования (обратимость,
 * композиция), карта portals (валидатор, пандусы, связи), поломки, которые ловит валидатор,
 * BNMAP туда и обратно, перенос точки через плоскости, путь между пространствами.
 * Приёмка M8 (test_tour, test_bots): экскурсия бота по карте — многоэтажное здание и
 * неевклидовы коридоры; кадр с камеры игрока на каждом тике без дыр, на переходе через
 * стену-портал кадр меняется не сильнее, чем при обычной ходьбе; запись → .bndemo → повтор
 * с тем же хэшем на каждом тике; боты 3 минуты — не вне сектора, не в стене, не под полом.
 * Эталоны BN_TOUR_*_FNV и BN_REPLAY_PORTALS_FNV совпадают на native и wasm (и в браузере).
 */
#include "bn_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bn_buf.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "core/bn_rng.h"
#include "world/bn_geom.h"
#include "world/bn_map_io.h"
#include "world/bn_map_validate.h"
#include "world/bn_portal.h"
#include "world/bn_testmaps.h"
#include "render/sw8/sw8_render.h"
#include "sim/bn_sim.h"
#include "sim/bn_game.h"
#include "world/bn_pics.h"
#include "world/bn_ray.h"
#include "world/bn_clip.h"
#include "sim/bn_demo.h"
#include "sim/bn_walk.h"

static bn_world *g_w;

static int32_t sect(bn_coord x, bn_coord y, bn_coord z) { return bn_updatesector_z(g_w, x, y, z, -1); }

static int32_t count_code(const bn_val_report *r, int code)
{
    int32_t n = 0;
    for (int32_t i = 0; i < r->stored; ++i) n += r->issues[i].code == code;
    return n;
}

static void test_xform(void)
{
    bn_rng rng;
    bn_rng_seed(&rng, 8, 8);
    int ok = 1;
    for (int k = 0; k < 2000 && ok; ++k) {
        bn_xform t, inv, id;
        t.q = (int32_t)(bn_rng_u32(&rng) & 3u);
        t.dx = (bn_coord)(bn_rng_u32(&rng) % 200000u) - 100000;
        t.dy = (bn_coord)(bn_rng_u32(&rng) % 200000u) - 100000;
        t.dz = (bn_coord)(bn_rng_u32(&rng) % 70000u) - 35000;
        const bn_coord x = (bn_coord)(bn_rng_u32(&rng) % 200000u) - 100000, y = (bn_coord)(bn_rng_u32(&rng) % 200000u) - 100000;
        bn_coord ax, ay, bx, by;
        bn_xform_xy(&t, x, y, &ax, &ay);
        bn_xform_invert(&t, &inv);
        bn_xform_xy(&inv, ax, ay, &bx, &by);
        ok = bx == x && by == y;                                  /* точно обратимо */
        bn_xform_then(&t, &inv, &id);
        ok = ok && bn_xform_is_identity(&id);
        const bn_angle a = (bn_angle)bn_rng_u32(&rng);
        ok = ok && bn_xform_angle(&inv, bn_xform_angle(&t, a)) == a;
        int64_t qx, qy;                                           /* Q8 — то же, что единицы ×256 */
        bn_xform_q8(&t, (int64_t)x * 256 + 77, (int64_t)y * 256 - 13, &qx, &qy);
        int64_t rx, ry;
        bn_xform_rotate(t.q, 77, -13, &rx, &ry);
        ok = ok && qx == (int64_t)ax * 256 + rx && qy == (int64_t)ay * 256 + ry;
    }
    BN_CHECK(ok);
    /* поворот на 90°: восток → юг (ось Y вниз), угол растёт на 512 единиц Build */
    bn_xform q1 = { 1, 0, 0, 0 };
    bn_coord ex, ey;
    bn_xform_xy(&q1, 100, 0, &ex, &ey);
    BN_CHECK(ex == 0 && ey == 100);
    BN_CHECK(bn_angle_to_build(bn_xform_angle(&q1, bn_angle_from_build(0))) == 512);
    BN_CHECK(bn_portal_rot_ok(0) && bn_portal_rot_ok(3u << 30) && !bn_portal_rot_ok(1u << 29));
    /* композиция: два поворота на 90° с переносами = один на 180° */
    bn_xform a = { 1, 10, 20, 5 }, b = { 1, -7, 3, -2 }, ab;
    bn_xform_then(&a, &b, &ab);
    bn_coord x1, y1, x2, y2;
    bn_xform_xy(&a, 123, -456, &x1, &y1);
    bn_xform_xy(&b, x1, y1, &x1, &y1);
    bn_xform_xy(&ab, 123, -456, &x2, &y2);
    BN_CHECK(ab.q == 2 && x1 == x2 && y1 == y2 && ab.dz == 3);
}

static void test_map(void)
{
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    bn_val_report r;
    const int32_t errs = bn_map_validate(g_w, &r);
    for (int32_t i = 0; i < r.stored; ++i) printf("  %s %s\n", r.issues[i].level == BN_VAL_ERROR ? "ERROR" : "warn", r.issues[i].msg);
    printf("portals map: %d sectors, %d walls, %d sprites, %d portal records, %d error(s), %d warning(s)\n", (int)g_w->numsectors,
           (int)g_w->numwalls, (int)g_w->sprites_used, (int)g_w->numportals, (int)errs, (int)r.warnings);
    BN_CHECK(errs == 0);
    BN_CHECK(g_w->numportals == 10);                              /* 2 TROR + вода + 2 стены, по паре записей */
    BN_CHECK(bn_world_check_lists(g_w) == 0);

    /* этажи в одних XY: сектор выбирается по высоте */
    const int32_t g = sect(1000, 1000, -100), u = sect(1000, 1000, -16484), t = sect(1000, 1000, -32868);
    const int32_t ga = sect(2560, 2560, -100), ua = sect(2560, 2560, -16484), ta = sect(2560, 2560, -32868);
    BN_CHECK(g >= 0 && u >= 0 && t >= 0 && g != u && u != t && ga >= 0 && ua >= 0 && ta >= 0);
    BN_CHECK(g_w->sectors[ua].floor.portal >= 0 && g_w->sectors[ga].ceiling.portal >= 0);
    BN_CHECK(g_w->sectors[ta].floor.portal >= 0 && g_w->sectors[ua].ceiling.portal >= 0);
    BN_CHECK(g_w->sectors[g].ceiling.portal < 0 && g_w->sectors[u].floor.portal < 0);   /* кольцо — сплошное перекрытие */

    /* пандусы: R — вниз на юг, N — вверх на восток */
    const int32_t rm = sect(5376, 2560, -9000), nm = sect(2560, -256, -25000);
    BN_CHECK(rm >= 0 && nm >= 0);
    if (rm >= 0 && nm >= 0) {
        bn_coord cz, fz;
        bn_getzsofslope(g_w, rm, 5376, 512, &cz, &fz);
        BN_CHECK(fz == -16384);
        bn_getzsofslope(g_w, rm, 5376, 4608, &cz, &fz);
        BN_CHECK(fz == 0);
        bn_getzsofslope(g_w, nm, 512, -256, &cz, &fz);
        BN_CHECK(fz == -16384);
        bn_getzsofslope(g_w, nm, 4608, -256, &cz, &fz);
        BN_CHECK(fz == -32768);
    }

    /* стеновые порталы: будка и петля — с поворотом */
    const int32_t h = sect(-2560, 3840, -100);
    int32_t booth = -1, loop = -1;
    for (int32_t i = 0; i < g_w->numwalls; ++i) {
        const bn_portal *p = bn_wall_xportal(g_w, i);
        if (!p) continue;
        if (bn_wall_sector(g_w, i) == h) booth = i;
        if (g_w->walls[i].x == 1536 && g_w->walls[i].y == -1024) loop = i;
    }
    BN_CHECK(booth >= 0 && loop >= 0);
    if (booth >= 0 && loop >= 0) {
        bn_xform tb, tl;
        bn_xform_of_portal(bn_wall_xportal(g_w, booth), &tb);
        bn_xform_of_portal(bn_wall_xportal(g_w, loop), &tl);
        BN_CHECK(tb.q == 2 && tl.q == 1 && tb.dz == 0 && tl.dz == 0);
        /* петля: шаг на юг из C1 — это шаг на запад в J */
        bn_coord x0, y0, x1, y1;
        bn_xform_xy(&tl, 1280, -1100, &x0, &y0);
        bn_xform_xy(&tl, 1280, -1000, &x1, &y1);
        BN_CHECK(x1 < x0 && y1 == y0 && bn_inside(g_w, x1, y1, sect(x1, y1, -100)));
    }
}

static void test_settle_and_path(void)
{
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    const int32_t ga = sect(2560, 2560, -100), ua = sect(2560, 2560, -16484), ta = sect(2560, 2560, -32868);
    int64_t x = 2560 * 256, y = 2560 * 256;
    int32_t z = -16384 + 200;                                     /* чуть ниже пола Ua */
    bn_xform acc;
    BN_CHECK(bn_portal_settle_z(g_w, ua, &x, &y, &z, &acc) == ga && bn_xform_is_identity(&acc) && z == -16384 + 200);
    z = -32768 - 100;                                             /* выше потолка Ua */
    BN_CHECK(bn_portal_settle_z(g_w, ua, &x, &y, &z, &acc) == ta);
    z = -100;                                                     /* из Ta сквозь два этажа */
    BN_CHECK(bn_portal_settle_z(g_w, ta, &x, &y, &z, &acc) == ga);
    z = -20000;                                                   /* внутри Ua — остаётся */
    BN_CHECK(bn_portal_settle_z(g_w, ua, &x, &y, &z, &acc) == ua);
    /* кольцо G: потолок сплошной — не проходит */
    const int32_t g = sect(1000, 1000, -100);
    x = 1000 * 256; y = 1000 * 256; z = -16384 - 300;
    BN_CHECK(bn_portal_settle_z(g_w, g, &x, &y, &z, &acc) == g);

    /* путь: из зала H в зал L — через будку (поворот 180°); из Ga в Ta — тождество */
    const int32_t h = sect(-2560, 3840, -100), l = sect(-14336, 0, -100);
    bn_xform t;
    BN_CHECK(bn_portal_path(g_w, ga, ta, 256, &t) == 0 && bn_xform_is_identity(&t));
    BN_CHECK(bn_portal_path(g_w, h, l, 256, &t) == 0 && t.q == 2);
    /* точка у будки в пространстве H видна из L по эту сторону тамбура */
    bn_coord ax, ay;
    bn_xform_xy(&t, -2560, 2000, &ax, &ay);
    BN_CHECK(ax == -14336 && ay == -1744);
    BN_CHECK(bn_portal_path(g_w, h, h, 256, &t) == 0 && bn_xform_is_identity(&t));
}

static void test_validator_catches(void)
{
    bn_world *w = bn_world_create();
    bn_val_report r;
    BN_CHECK(w != NULL);
    if (!w) return;
    /* поворот не кратен 90° */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_PORTALS, 0) == 0);
    w->portals[0].rot += 1u << 20;
    BN_CHECK(bn_map_validate(w, &r) > 0 && count_code(&r, BN_VE_XPORTAL_ROT) == 1);
    /* парная запись не обратна */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_PORTALS, 0) == 0);
    w->portals[1].dz += 16;
    BN_CHECK(bn_map_validate(w, &r) > 0 && count_code(&r, BN_VE_XPORTAL_PAIR) >= 1);
    /* плоскости не сходятся по высоте */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_PORTALS, 0) == 0);
    const int32_t ga = bn_updatesector_z(w, 2560, 2560, -100, -1);
    w->sectors[ga].ceiling.z -= 256;
    BN_CHECK(bn_map_validate(w, &r) > 0 && count_code(&r, BN_VE_XPORTAL_GEOM) >= 1);
    /* стена-портал: сдвинутое ребро */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_PORTALS, 0) == 0);
    int32_t pw = -1;
    for (int32_t i = 0; i < w->numwalls && pw < 0; ++i) if (w->walls[i].portal >= 0) pw = i;
    BN_CHECK(pw >= 0);
    if (pw >= 0) {
        w->portals[w->walls[pw].portal].dx += 1;
        w->portals[w->portals[w->walls[pw].portal].dst_wall >= 0 ? w->walls[w->portals[w->walls[pw].portal].dst_wall].portal : 0].dx -= 1;
        BN_CHECK(bn_map_validate(w, &r) > 0 && (count_code(&r, BN_VE_XPORTAL_GEOM) + count_code(&r, BN_VE_XPORTAL_PAIR)) >= 1);
    }
    /* одна запись пары потеряна */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_PORTALS, 0) == 0);
    w->sectors[ga].ceiling.portal = -1;
    BN_CHECK(bn_map_validate(w, &r) > 0 && count_code(&r, BN_VE_XPORTAL_PAIR) >= 1);
    bn_world_destroy(w);
}

static void test_bnmap(void)
{
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    bn_wbuf b;
    bn_wbuf_init(&b);
    BN_CHECK(bn_bnmap_write(g_w, &b) == BN_MAPIO_OK && !b.failed);
    bn_world *w2 = bn_world_create();
    bn_mapio_info info;
    BN_CHECK(w2 && bn_map_read_any(w2, b.data, b.size, &info) == BN_MAPIO_OK);
    if (w2) {
        BN_CHECK(bn_world_hash(BN_HASH_INIT, w2) == bn_world_hash(BN_HASH_INIT, g_w));
        BN_CHECK(w2->numportals == g_w->numportals && memcmp(w2->portals, g_w->portals, sizeof(bn_portal) * (size_t)g_w->numportals) == 0);
        bn_val_report r;
        BN_CHECK(bn_map_validate(w2, &r) == 0);
    }
    printf("portals map BNMAP: %u bytes, world hash 0x%016llx\n", (unsigned)b.size, (unsigned long long)bn_world_hash(BN_HASH_INIT, g_w));
    bn_world_destroy(w2);
    bn_wbuf_free(&b);
}

/* Golden-кадры M8: вложенные виды через порталы (эталоны native = wasm). Меняются только
 * намеренно и с записью в DEVLOG (CLAUDE.md, п. 7). */
typedef struct { const char *name; int32_t x, y, z, ang, horiz, views; uint64_t fnv; } pgolden;
static const pgolden k_golden[] = {
    { "booth: hall inside a small booth",    -2560,  3200, -10240, 1536,    0, 1, UINT64_C(0x4b719084cc89dd24) },
    { "hall: back through the vestibule",   -14336,   800, -10240, 1536,    0, 2, UINT64_C(0xe514363cd82fbca8) },
    { "loop J: east wall shows corridor C1",  -1400,  -256, -10240,    0,    0, 1, UINT64_C(0x6045437f010dd1ae) },
    { "loop C1: south end shows J",            1280, -2400, -10240,  512,    0, 1, UINT64_C(0x1a64550a9bc29ce5) },
    { "floor 3 looking down two floors",       1600,  2560, -43008,    0, -120, 2, UINT64_C(0x397f467aaed4f610) },
    { "floor 1 looking up the atrium",         2300,  2560, -10240,    0,  180, 2, UINT64_C(0xf863fd1aa5092fbb) },
    { "pool: water from above",               -2560,  5300,  -9000,  512, -110, 1, UINT64_C(0x44020e3510e586d4) },
    { "under water looking up",               -2560,  6000,   4000,  512,  120, 1, UINT64_C(0x03af53628e0ad6bc) },
};

static void test_golden(void)
{
    static bn_paldata pd;
    static bn_tileset ts;
    bn_pal_make_base(&pd);
    BN_CHECK(bn_tileset_make_test(&ts) == 0);
    bn_sw8_renderer *r = bn_sw8_renderer_create(&ts, &pd);
    bn_frame8 f;
    f.width = BN_SW8_CLASSIC_W;
    f.height = BN_SW8_CLASSIC_H;
    f.pitch = BN_SW8_CLASSIC_W;
    f.pixels = (uint8_t *)calloc((size_t)f.pitch * (size_t)f.height, 1);
    BN_CHECK(r != NULL && f.pixels != NULL && bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    if (!r || !f.pixels) return;
    for (size_t i = 0; i < sizeof k_golden / sizeof k_golden[0]; ++i) {
        const pgolden *gd = &k_golden[i];
        bn_camera c;
        c.x = gd->x; c.y = gd->y; c.z = gd->z;
        c.ang = bn_angle_from_build(gd->ang);
        c.horiz = gd->horiz;
        c.sector = bn_updatesector_z(g_w, c.x, c.y, c.z, -1);
        bn_sw8_stats st;
        bn_sw8_render_view(r, &f, g_w, &c, NULL, &st);
        uint64_t h = BN_HASH_INIT;
        int32_t marker = 0;
        for (int32_t y = 0; y < f.height; ++y) h = bn_hash_bytes(h, f.pixels + (size_t)y * (size_t)f.pitch, (size_t)f.width);
        for (int32_t k = 0; k < f.pitch * f.height; ++k) marker += f.pixels[k] == BN_PAL_TRANSPARENT;
        printf("portal golden %d (%s): sector %d, views %d (depth %d), open %d, FNV=0x%016llx\n", (int)i, gd->name, (int)c.sector,
               (int)st.mirrors, (int)st.mirror_depth, (int)st.open_columns, (unsigned long long)h);
        BN_CHECK(c.sector >= 0 && st.open_columns == 0 && marker == 0 && !st.overflow);
        BN_CHECK(st.mirrors >= gd->views);
        BN_CHECK_EQ_U64(h, gd->fnv);
    }
    /* шов: камера на прямой стены-портала и в 1–3 единицах перед ней — кадр без дыр (тело вот-вот
     * пройдёт портал, стена уходит за ближнюю плоскость) */
    /* x, y, угол, сдвиг точки-пробы сектора (тело — по эту сторону портала), нужен ли вложенный вид */
    static const int32_t seams[][6] = {
        { -2560, 1792, 1536, 0, 8, 1 }, { -2600, 1793, 1536, 0, 8, 1 }, { -2304, 1795, 1500, 0, 8, 1 }, { -2816, 1792, 1600, 0, 8, 1 },
        { 1280, -1024, 512, 0, -8, 1 }, { 1100, -1025, 520, 0, -8, 1 }, { 1500, -1026, 480, 0, -8, 1 }, { -1024, -300, 0, -8, 0, 1 },
    };
    int32_t bad = 0;
    for (size_t i = 0; i < sizeof seams / sizeof seams[0]; ++i) {
        bn_camera c;
        c.x = seams[i][0]; c.y = seams[i][1]; c.z = -10240;
        c.ang = bn_angle_from_build(seams[i][2]);
        c.horiz = 0;
        /* сектор тела — по точке рядом (на самой прямой стены точка принадлежит соседу) */
        c.sector = bn_updatesector_z(g_w, c.x + seams[i][3], c.y + seams[i][4], c.z, -1);
        if (c.sector < 0) { printf("  seam camera %d: no sector\n", (int)i); bad++; continue; }
        bn_sw8_stats st;
        bn_sw8_render_view(r, &f, g_w, &c, NULL, &st);
        int32_t marker = 0;
        for (int32_t k = 0; k < f.pitch * f.height; ++k) marker += f.pixels[k] == BN_PAL_TRANSPARENT;
        if (st.open_columns || marker || st.mirrors < seams[i][5]) {
            printf("  seam camera %d: open %d marker %d views %d\n", (int)i, (int)st.open_columns, (int)marker, (int)st.mirrors);
            bad++;
        }
    }
    BN_CHECK_EQ_I64(bad, 0);
    bn_sw8_renderer_destroy(r);
    bn_tileset_free(&ts);
    free(f.pixels);
}

/* ---- физика через порталы (M8.3) ---- */

static bn_sim_state g_sim;

static bn_player *P(void) { return &g_sim.players[0]; }

static void spawn(bn_coord x, bn_coord y, int32_t sector, int32_t ang_build)
{
    bn_sim_init(&g_sim, 1, 1);
    bn_sim_attach_world(&g_sim, g_w, NULL);
    bn_player_spawn(P(), g_w, &g_sim.tuning, x, y, sector, bn_angle_from_build(ang_build));
}

/* Тики с вводом; угол ввода — как у приложения: после перехода через портал берётся новый угол
 * игрока (look_ang = ang при смене teleports). */
static void ticks(int32_t n, int16_t fvel, uint32_t buttons)
{
    bn_input in[BN_MAX_PLAYERS];
    for (int32_t i = 0; i < n; ++i) {
        memset(in, 0, sizeof in);
        in[0].fvel = fvel;
        in[0].ang = (uint16_t)(P()->ang >> 16);
        in[0].buttons = buttons;
        bn_sim_tick(&g_sim, in);
    }
}

/* Идти к точке (в пространстве, где игрок сейчас), пока не дойдёт или не кончатся тики.
 * Возвращает число тиков (−1 — не дошёл). */
static int32_t walk_to(bn_coord x, bn_coord y, int32_t max_ticks, int32_t stop_sector)
{
    bn_input in[BN_MAX_PLAYERS];
    for (int32_t i = 0; i < max_ticks; ++i) {
        if (stop_sector >= 0 && P()->sector == stop_sector) return i;
        const int64_t dx = (int64_t)x * 256 - P()->x_q8, dy = (int64_t)y * 256 - P()->y_q8;
        if (stop_sector < 0 && dx * dx + dy * dy < (int64_t)48 * 48 * 65536) return i;
        memset(in, 0, sizeof in);
        in[0].fvel = 127;
        in[0].ang = (uint16_t)(bn_atan2(dy, dx) >> 16);
        bn_sim_tick(&g_sim, in);
    }
    return -1;
}

static void test_physics(void)
{
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    const int32_t h = sect(-2560, 3840, -100), v = sect(-14336, -1280, -100), l = sect(-14336, 0, -100);
    const int32_t j = sect(-1280, -256, -100), c1 = sect(1280, -2000, -100);
    const int32_t u = sect(1500, 2560, -16484), ga = sect(2560, 2560, -100);
    const int32_t pr = sect(-2560, 5300, -100), pa = sect(-2560, 6000, -100), pw = sect(-2560, 6000, 4000);

    /* будка: идём на север в грань — оказываемся в тамбуре зала, лицом на юг (поворот 180°) */
    spawn(-2560, 2600, h, 1536);
    const uint32_t tp0 = P()->teleports;
    int32_t n = walk_to(-2560, 1000, 200, v);
    printf("booth: entered sector %d after %d ticks at (%d,%d) ang %d\n", (int)P()->sector, (int)n, (int)(P()->x_q8 >> 8),
           (int)(P()->y_q8 >> 8), (int)bn_angle_to_build(P()->ang));
    BN_CHECK(n > 0 && P()->sector == v && P()->teleports == tp0 + 1);
    BN_CHECK(bn_abs32(bn_angle_to_build(P()->ang + (1u << 20)) - 512) <= 1 && (P()->y_q8 >> 8) > -1536 && (P()->y_q8 >> 8) < -1300);
    BN_CHECK(walk_to(-14336, 512, 200, -1) > 0 && P()->sector == l);                 /* в зал */
    /* и обратно: на север через тамбур — снова у будки в зале H, лицом на юг */
    n = walk_to(-14336, -1700, 300, h);
    BN_CHECK(n > 0 && P()->sector == h && bn_abs32(bn_angle_to_build(P()->ang + (1u << 20)) - 512) <= 1);
    BN_CHECK((P()->y_q8 >> 8) > 1792 && (P()->y_q8 >> 8) < 2000 && (P()->x_q8 >> 8) > -2816 && (P()->x_q8 >> 8) < -2304);

    /* петля: на юг по C1 — выходим в J, идём на запад (поворот 90°) */
    spawn(1280, -2000, c1, 512);
    n = walk_to(1280, -500, 200, j);
    BN_CHECK(n > 0 && P()->sector == j && bn_abs32(bn_angle_to_build(P()->ang + (1u << 20)) - 1024) <= 1);
    /* полный круг: J → север A1 → CA → восток B1 → CB → юг C1 → портал → снова J */
    int32_t n1 = walk_to(-1280, -2816, 300, -1);
    printf("loop leg 1: %d ticks, at (%d,%d) sector %d\n", (int)n1, (int)(P()->x_q8 >> 8), (int)(P()->y_q8 >> 8), (int)P()->sector);
    int32_t n2 = walk_to(1280, -2816, 400, -1);
    printf("loop leg 2: %d ticks, at (%d,%d) sector %d\n", (int)n2, (int)(P()->x_q8 >> 8), (int)(P()->y_q8 >> 8), (int)P()->sector);
    int32_t n3 = walk_to(1280, -2000, 300, -1);
    BN_CHECK(n1 > 0 && n2 > 0 && n3 > 0);
    n = walk_to(1280, -500, 200, j);
    BN_CHECK(n > 0 && P()->sector == j);

    /* атриум: со второго этажа шаг в дыру — падение на первый */
    spawn(1500, 2560, u, 0);
    BN_CHECK(P()->sector == u && (P()->z_q8 >> 8) == -16384);
    walk_to(2560, 2560, 60, -1);
    ticks(120, 0, 0);
    printf("atrium: fell to sector %d, feet z %d\n", (int)P()->sector, (int)(P()->z_q8 >> 8));
    BN_CHECK(P()->sector == ga && (P()->z_q8 >> 8) == 0 && (P()->flags & BN_PL_ON_GROUND));

    /* бассейн: по колено, нырнуть (присесть), всплыть (прыжок), выйти */
    spawn(-2560, 5300, pr, 512);
    walk_to(-2560, 6000, 200, -1);
    ticks(30, 0, 0);
    printf("pool: wading in sector %d, feet z %d\n", (int)P()->sector, (int)(P()->z_q8 >> 8));
    BN_CHECK(P()->sector == pa && (P()->z_q8 >> 8) == BN_CLIP_WADE && !(P()->flags & BN_PL_IN_WATER));
    ticks(90, 0, BN_BTN_CROUCH);
    ticks(1, 0, 0);
    printf("pool: dived to sector %d, feet z %d\n", (int)P()->sector, (int)(P()->z_q8 >> 8));
    BN_CHECK(P()->sector == pw && (P()->flags & BN_PL_IN_WATER));
    ticks(240, 0, BN_BTN_JUMP);
    printf("pool: surfaced in sector %d, feet z %d\n", (int)P()->sector, (int)(P()->z_q8 >> 8));
    BN_CHECK(P()->sector == pa);
    BN_CHECK(walk_to(-2560, 5300, 200, -1) > 0 && P()->sector == pr && (P()->z_q8 >> 8) == 0);

    /* лучи: из зала на север сквозь грань будки — в зале L (поворот 180°) */
    bn_rayhit hit;
    bn_hitscan(g_w, -2560, 2600, -10240, h, 0, -16384, 0, 0, 0, &hit);
    printf("ray through the booth: hit type %d sector %d at (%d,%d), xf q %d\n", (int)hit.type, (int)hit.sector, (int)hit.x, (int)hit.y, (int)hit.xf.q);
    BN_CHECK(hit.type == BN_HIT_WALL && hit.sector == l && hit.xf.q == 2 && hit.y == 1024);
    /* сквозь два пола-портала: из Ta виден пол Ga; из кольца T — нет (сплошное перекрытие) */
    const int32_t ta = sect(2560, 2560, -32868), t = sect(1600, 2560, -32868);
    BN_CHECK(bn_cansee(g_w, 2300, 2560, -40000, ta, 2600, 2560, -100, ga));
    BN_CHECK(!bn_cansee(g_w, 1600, 2560, -40000, t, 2600, 2560, -100, ga));
    /* луч вниз сквозь атриум попадает в пол первого этажа */
    bn_hitscan(g_w, 2560, 2560, -40000, ta, 0, 0, 16384, 0, 0, &hit);
    BN_CHECK(hit.type == BN_HIT_SECTOR && hit.sector == ga && hit.plane == BN_PLANE_FLOOR && hit.z == 0);
    /* петля: из J на восток — коридор C1 и его северный конец */
    bn_hitscan(g_w, -1280, -256, -8000, j, 16384, 0, 0, 0, 0, &hit);
    BN_CHECK(hit.type == BN_HIT_WALL && hit.xf.q == 3);
}

/* ИИ через портал: пехотинец в зале L видит игрока сквозь будку (видимое положение через
 * портал), просыпается, идёт к нему, проходит тамбур и стену-портал и стреляет уже в зале H. */
static void test_ai(void)
{
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    const int32_t l = sect(-14336, 0, -100), h = sect(-2560, 3840, -100);
    const int32_t i = bn_sprite_insert(g_w, l, 0);
    BN_CHECK(i >= 0);
    if (i < 0) return;
    bn_sprite *sp = &g_w->sprites[i];
    sp->x = -14336; sp->y = 400; sp->z = 0;
    sp->picnum = BN_PIC_TROOPER_WALK_A;
    sp->xrepeat = sp->yrepeat = 32;
    sp->clipdist = 16;
    sp->ang = bn_angle_from_build(1536);
    spawn(-2560, 2600, h, 1536);
    const int32_t hp0 = g_sim.game.pl[0].health;
    int32_t woke = -1, crossed = -1;
    for (int32_t t = 0; t < 1200; ++t) {
        ticks(1, 0, 0);
        const int32_t ai = g_sim.game.actor_of[i];
        if (ai < 0) break;
        if (woke < 0 && g_sim.game.actors[ai].state != BN_ES_SLEEP) woke = t;
        if (crossed < 0 && g_w->sprites[i].sectnum == h) crossed = t;
    }
    printf("ai through the booth: woke at tick %d, came into the hall at tick %d, player health %d -> %d\n", (int)woke,
           (int)crossed, (int)hp0, (int)g_sim.game.pl[0].health);
    BN_CHECK(woke >= 0 && woke < 120);
    BN_CHECK(crossed > woke);
    BN_CHECK(g_sim.game.pl[0].health < hp0);
}

/* ---- приёмка M8.5: экскурсия и боты ---- */

#define BN_TOUR_PORTALS_FNV   UINT64_C(0x5800bd2712cbea15)   /* свёртка хэшей симуляции по тикам */
#define BN_TOUR_FRAMES_FNV    UINT64_C(0xd4ba81dd8ba56e03)   /* свёртка кадров с камеры игрока */
#define BN_REPLAY_PORTALS_FNV UINT64_C(0x0101f27247d63519)   /* боты: 3 игрока, 3 минуты */
#define TOUR_MAX   (60u * 60u * 6u)
#define BOTS_TICKS (60u * 60u * 3u)

static bn_sim_state g_sim2;
static uint64_t g_th[TOUR_MAX], g_bh[BOTS_TICKS];

typedef struct {
    bn_sw8_renderer *r;
    bn_frame8 f;
    uint8_t  *prev;              /* прошлый кадр */
    int32_t   have_prev;
    uint32_t  tp;
    int32_t   sector;
    int32_t   wall_x, plane_x, other_x;    /* переходы: стена-портал, плоскость-портал, прочие скачки */
    int32_t   frames, bad, outside;
    int32_t   seam_diff_max, walk_diff_max; /* доля изменившихся пикселей, 1/1000 */
    int32_t   seam_worse;        /* швы, где кадр изменился сильнее, чем на соседних тиках */
    int32_t   last_permille, pending_seam;  /* изменение на прошлом тике; ждём тик после шва */
    int32_t   top_floor;         /* высший достигнутый этаж здания (1..3) */
    uint64_t  frame_fold;
    uint8_t   visited[(BN_MAXSECTORS + 7) / 8];
    int32_t   nvisited;
} tour_ctx;

/* Как перешёл игрок из сектора a в b: 0 — тот же или сосед по обычной стене, 1 — стена-портал,
 * 2 — плоскость-портал, 3 — иначе. */
static int32_t crossing_kind(const bn_world *w, int32_t a, int32_t b)
{
    if (a == b || a < 0 || b < 0) return 0;
    const bn_sector *sa = &w->sectors[a];
    for (int32_t i = sa->wallptr; i < sa->wallptr + sa->wallnum; ++i) {
        if (w->walls[i].nextsector == b) return 0;
        const bn_portal *p = bn_wall_xportal(w, i);
        if (p && p->dst_sector == b) return 1;
    }
    for (int fl = 0; fl < 2; ++fl) {
        const bn_portal *p = bn_plane_xportal(w, a, fl);
        if (p && p->dst_sector == b) return 2;
    }
    return 3;
}

/* Камера игрока — как в приложении (main_loop.c player_camera, без интерполяции): глаза,
 * над потолком-порталом (под полом-порталом) — этаж выше (ниже). */
static void tour_camera(const bn_sim_state *s, bn_camera *c)
{
    const bn_player *pl = &s->players[0];
    c->x = (bn_coord)(pl->x_q8 >> 8);
    c->y = (bn_coord)(pl->y_q8 >> 8);
    c->z = bn_player_eye_z(pl);
    c->ang = pl->ang;
    c->horiz = pl->horiz;
    int64_t ex = bn_shl64(c->x, 8), ey = bn_shl64(c->y, 8);
    int32_t ez = c->z;
    bn_xform acc;
    const int32_t hint = bn_portal_settle_z(s->world, pl->sector, &ex, &ey, &ez, &acc);
    if (!bn_xform_is_identity(&acc)) {
        c->x = (bn_coord)(ex >> 8);
        c->y = (bn_coord)(ey >> 8);
        c->z = ez;
        c->ang = bn_xform_angle(&acc, c->ang);
    }
    int32_t sc = bn_updatesector_z(s->world, c->x, c->y, c->z, hint);
    if (sc < 0) sc = bn_updatesector(s->world, c->x, c->y, hint);
    c->sector = sc >= 0 ? sc : hint;
}

static void tour_check(void *ctx, const bn_sim_state *s, uint32_t tick)
{
    tour_ctx *t = (tour_ctx *)ctx;
    bn_world *w = (bn_world *)s->world;               /* своё тело на время кадра — невидимо */
    const bn_player *pl = &s->players[0];
    const bn_coord x = (bn_coord)(pl->x_q8 >> 8), y = (bn_coord)(pl->y_q8 >> 8);
    if (pl->sector < 0 || !bn_inside(w, x, y, pl->sector)) { t->outside++; return; }
    if (!(t->visited[pl->sector >> 3] & (1u << (pl->sector & 7)))) {
        t->visited[pl->sector >> 3] |= (uint8_t)(1u << (pl->sector & 7));
        t->nvisited++;
    }
    const int32_t kind = crossing_kind(w, t->sector, pl->sector);
    if (kind == 1) t->wall_x++;
    else if (kind == 2) t->plane_x++;
    else if (kind == 3) { t->other_x++; printf("  tour: jump %d -> %d at tick %u\n", (int)t->sector, (int)pl->sector, tick); }
    t->sector = pl->sector;
    if (x >= 0 && x < 5120 && y >= 0 && y < 5120) {
        const int32_t feet = (int32_t)(pl->z_q8 >> 8);
        const int32_t fl = feet <= -32768 ? 3 : (feet <= -16384 ? 2 : 1);
        if (fl > t->top_floor) t->top_floor = fl;
    }
    const int seam = pl->teleports != t->tp;          /* этот тик — переход через стену-портал */
    t->tp = pl->teleports;

    bn_camera c;
    tour_camera(s, &c);
    const int32_t body = pl->body;
    uint16_t cs = 0;
    if (body >= 0) { cs = w->sprites[body].cstat; w->sprites[body].cstat |= BN_SPR_INVISIBLE; }
    bn_sw8_stats st;
    bn_sw8_render_view(t->r, &t->f, w, &c, NULL, &st);
    if (body >= 0) w->sprites[body].cstat = cs;
    const size_t n = (size_t)t->f.pitch * (size_t)t->f.height;
    int32_t marker = 0, diff = 0;
    for (size_t k = 0; k < n; ++k) {
        marker += t->f.pixels[k] == BN_PAL_TRANSPARENT;
        diff += t->have_prev && t->f.pixels[k] != t->prev[k];
    }
    const int32_t permille = (int32_t)((int64_t)diff * 1000 / (int64_t)n);
    /* шов: кадр на тике перехода меняется не сильнее, чем на соседних тиках (+5 %) */
    if (t->pending_seam > 0 && t->have_prev) {
        const int32_t around = t->last_permille > permille ? t->last_permille : permille;
        if (t->pending_seam > around + 50) t->seam_worse++;
        printf("  tour: wall portal, frame change %d/1000 (ticks around: up to %d/1000)\n", (int)t->pending_seam, (int)around);
        t->pending_seam = 0;
    }
    if (t->have_prev && tick > 0) {
        if (seam) {
            if (permille > t->seam_diff_max) t->seam_diff_max = permille;
            t->pending_seam = permille > 0 ? permille : 1;
            printf("  tour: wall portal at tick %u into sector %d\n", tick, (int)pl->sector);
        } else {
            if (permille > t->walk_diff_max) t->walk_diff_max = permille;
            t->last_permille = permille;
        }
    }
    if (c.sector < 0 || marker || st.open_columns || st.overflow) {
        if (t->bad < 5) printf("  tour: bad frame at tick %u: camera sector %d, marker %d, open %d\n", tick, (int)c.sector, (int)marker, (int)st.open_columns);
        t->bad++;
    }
    t->frames++;
    t->frame_fold = bn_hash_bytes(t->frame_fold, t->f.pixels, n);
    memcpy(t->prev, t->f.pixels, n);
    t->have_prev = 1;
}

static void test_tour(void)
{
    static bn_paldata pd;
    static bn_tileset ts;
    static tour_ctx t;
    memset(&t, 0, sizeof t);
    bn_pal_make_base(&pd);
    BN_CHECK(bn_tileset_make_test(&ts) == 0);
    t.r = bn_sw8_renderer_create(&ts, &pd);
    t.f.width = 320;                                    /* кадр на каждом тике: 320×200 хватает */
    t.f.height = 200;
    t.f.pitch = 320;
    t.f.pixels = (uint8_t *)calloc((size_t)t.f.pitch * (size_t)t.f.height, 1);
    t.prev = (uint8_t *)calloc((size_t)t.f.pitch * (size_t)t.f.height, 1);
    t.frame_fold = BN_HASH_INIT;
    t.sector = -1;
    t.top_floor = 1;
    BN_CHECK(t.r && t.f.pixels && t.prev && bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    if (!t.r || !t.f.pixels || !t.prev) return;

    int32_t n = 0;
    const bn_walk_step *route = bn_walk_route_portals(&n);
    bn_demo rec;
    bn_demo_init(&rec, 8, 1, bn_demo_map_hash(g_w));
    bn_walk_result res;
    const uint64_t fold = bn_walkthrough_route(&g_sim2, g_w, route, n, 8, TOUR_MAX, &rec, g_th, &res, tour_check, &t);
    printf("tour: %s at step %d of %d in %u ticks (%u s), health %d, fold FNV=0x%016llx\n",
           res.route_done ? "ROUTE DONE" : (res.failed ? "FAILED" : "NOT DONE"), (int)res.step, (int)n, res.ticks,
           res.ticks / 60, (int)res.health, (unsigned long long)fold);
    printf("tour: sectors %d of %d, top floor %d, crossings: wall portals %d, plane portals %d, other %d; outside %d\n",
           (int)t.nvisited, (int)g_w->numsectors, (int)t.top_floor, (int)t.wall_x, (int)t.plane_x, (int)t.other_x, (int)t.outside);
    printf("tour: %d frames, bad %d, frame change at wall portals up to %d/1000 (walking up to %d/1000), frames FNV=0x%016llx\n",
           (int)t.frames, (int)t.bad, (int)t.seam_diff_max, (int)t.walk_diff_max, (unsigned long long)t.frame_fold);
    BN_CHECK(res.route_done && !res.failed && !res.dead);
    BN_CHECK_EQ_I64(t.nvisited, g_w->numsectors);
    BN_CHECK_EQ_I64(t.top_floor, 3);
    BN_CHECK(t.wall_x >= 3);                            /* будка туда и обратно, петля */
    BN_CHECK(t.plane_x >= 4);                           /* атриум (два перекрытия), вода туда и обратно */
    BN_CHECK_EQ_I64(t.other_x, 0);
    BN_CHECK_EQ_I64(t.outside, 0);
    BN_CHECK_EQ_I64(t.bad, 0);
    BN_CHECK_EQ_I64(t.seam_worse, 0);
    BN_CHECK_EQ_U64(fold, BN_TOUR_PORTALS_FNV);
    BN_CHECK_EQ_U64(t.frame_fold, BN_TOUR_FRAMES_FNV);

    /* .bndemo → чтение → повтор на свежей копии карты: тот же хэш на каждом тике */
    bn_wbuf buf;
    bn_wbuf_init(&buf);
    bn_demo_write(&rec, &buf);
    bn_demo d2;
    BN_CHECK(!buf.failed && bn_demo_read(&d2, buf.data, buf.size) == 0);
    uint32_t mism = 0;
    const uint64_t fold2 = bn_replay_play(&g_sim2, g_w, &d2, g_th, &mism);
    printf("tour replay: %u ticks, first mismatch %u, demo %zu bytes\n", d2.ticks, mism, buf.size);
    BN_CHECK_EQ_I64(mism, d2.ticks);
    BN_CHECK_EQ_U64(fold2, fold);
    bn_demo_free(&d2);
    bn_demo_free(&rec);
    bn_wbuf_free(&buf);
    bn_sw8_renderer_destroy(t.r);
    bn_tileset_free(&ts);
    free(t.f.pixels);
    free(t.prev);
}

/* Боты на карте порталов: идут к центрам случайных секторов (по сырым координатам — то есть
 * часто сквозь порталы не туда), прыгают, приседают в воде, взлетают на джетпаке. */
typedef struct {
    int32_t outside, penetrate, below_floor, stuck, escapes;
    int32_t wall_x, plane_x;
    int32_t last[BN_MAX_PLAYERS];
    uint8_t visited[(BN_MAXSECTORS + 7) / 8];
    int32_t nvisited;
} bots_ctx;

static void bots_check(void *ctx, const bn_sim_state *s, uint32_t tick)
{
    bots_ctx *c = (bots_ctx *)ctx;
    const bn_world *w = s->world;
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        const bn_player *pl = &s->players[p];
        const bn_coord x = (bn_coord)(pl->x_q8 >> 8), y = (bn_coord)(pl->y_q8 >> 8);
        if (pl->sector < 0 || !bn_inside(w, x, y, pl->sector)) {
            if (c->outside < 3) printf("  bots: outside at tick %u player %u (%d,%d) sector %d\n", tick, p, (int)x, (int)y, (int)pl->sector);
            c->outside++;
            continue;
        }
        if (tick > 0) {
            const int32_t k = crossing_kind(w, c->last[p], pl->sector);
            c->wall_x += k == 1;
            c->plane_x += k == 2;
        }
        c->last[p] = pl->sector;
        if (!(c->visited[pl->sector >> 3] & (1u << (pl->sector & 7)))) {
            c->visited[pl->sector >> 3] |= (uint8_t)(1u << (pl->sector & 7));
            c->nvisited++;
        }
        const bn_sector *sec = &w->sectors[pl->sector];
        const int64_t lim = bn_shl64(s->tuning.radius, 8) - 4 * BN_CLIP_EPS_Q8;
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
            const bn_portal *pp = bn_wall_xportal(w, i);
            const int solid = w->walls[i].nextsector < 0 && (!pp || (pp->flags & BN_PORTAL_BLOCK));
            if (solid && bn_clip_dist2_to_wall(w, i, pl->x_q8, pl->y_q8) < lim * lim) { c->penetrate++; break; }
        }
        bn_body_pos bp = { pl->x_q8, pl->y_q8, (int32_t)(pl->z_q8 >> 8) - pl->height, (int32_t)(pl->z_q8 >> 8), pl->sector };
        bn_body b = { s->tuning.radius, s->tuning.step, BN_CLIP_BLOCK | BN_CLIP_SPRITES | BN_CLIP_DIVE, pl->body };
        bn_zrange zr;
        bn_getzrange(w, &bp, &b, &zr);
        if (bp.zbot > zr.florz + 1) {
            if (c->below_floor < 3)
                printf("  bots: below floor at tick %u player %u (%d,%d) feet %d floor %d sector %d\n", tick, p, (int)x, (int)y,
                       (int)bp.zbot, (int)zr.florz, (int)pl->sector);
            c->below_floor++;
        }
        if ((tick & 63) == 63) {
            int ok = 0;
            for (int k = 0; k < 16 && !ok; ++k) {
                bn_body_pos q = bp;
                bn_xform xf;
                const bn_angle d = (bn_angle)k << 28;
                bn_clipmove_xf(w, &q, (bn_cos_lerp(d) >> 14) / 32, (bn_sin_lerp(d) >> 14) / 32, &b, NULL, &xf);
                if (!bn_xform_is_identity(&xf)) { ok = 1; break; }
                const int64_t mx = q.x_q8 - bp.x_q8, my = q.y_q8 - bp.y_q8;
                ok = mx * mx + my * my >= 65536;
            }
            c->escapes++;
            if (!ok) {
                if (c->stuck < 3) printf("  bots: stuck at tick %u player %u (%d,%d) sector %d\n", tick, p, (int)x, (int)y, (int)pl->sector);
                c->stuck++;
            }
        }
    }
}

static void test_bots(void)
{
    static bots_ctx c;
    memset(&c, 0, sizeof c);
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    bn_demo rec;
    bn_demo_init(&rec, 0x4D38, 3, bn_demo_map_hash(g_w));
    const uint64_t fold = bn_replay_record_bots(&g_sim2, g_w, 0x4D38, 3, BOTS_TICKS, &rec, g_bh, bots_check, &c);
    printf("bots on portals: %u ticks x 3, fold FNV=0x%016llx\n", BOTS_TICKS, (unsigned long long)fold);
    printf("bots: outside %d, in walls %d, below floor %d, stuck %d of %d, sectors %d of %d, crossings: wall %d, plane %d\n",
           (int)c.outside, (int)c.penetrate, (int)c.below_floor, (int)c.stuck, (int)c.escapes, (int)c.nvisited,
           (int)g_w->numsectors, (int)c.wall_x, (int)c.plane_x);
    BN_CHECK_EQ_I64(c.outside, 0);
    BN_CHECK_EQ_I64(c.penetrate, 0);
    BN_CHECK_EQ_I64(c.below_floor, 0);
    BN_CHECK_EQ_I64(c.stuck, 0);
    BN_CHECK(c.wall_x >= 1);
    BN_CHECK_EQ_U64(fold, BN_REPLAY_PORTALS_FNV);
    uint32_t mism = 0;
    const uint64_t fold2 = bn_replay_play(&g_sim2, g_w, &rec, g_bh, &mism);
    BN_CHECK_EQ_I64(mism, BOTS_TICKS);
    BN_CHECK_EQ_U64(fold2, fold);
    bn_demo_free(&rec);
}

int main(void)
{
    g_w = bn_world_create();
    BN_CHECK(g_w != NULL);
    if (!g_w) BN_TEST_MAIN_END();
    BN_RUN(test_xform);
    BN_RUN(test_map);
    BN_RUN(test_settle_and_path);
    BN_RUN(test_validator_catches);
    BN_RUN(test_bnmap);
    BN_RUN(test_golden);
    BN_RUN(test_physics);
    BN_RUN(test_ai);
    BN_RUN(test_tour);
    BN_RUN(test_bots);
    bn_world_destroy(g_w);
    BN_TEST_MAIN_END();
}
