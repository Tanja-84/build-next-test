/*
 * test_clip.c — bn_clipmove / bn_pushmove / bn_getzrange (M4, spec v2 §3.5).
 * Простые сцены с известным ответом и случайное свойство на тестовых картах:
 * тело не входит в стены, не выходит из своего сектора и всегда может отойти.
 */
#include "bn_test.h"
#include <string.h>
#include "core/bn_fixed.h"
#include "core/bn_rng.h"
#include "world/bn_clip.h"
#include "world/bn_geom.h"
#include "world/bn_map_builder.h"
#include "world/bn_testmaps.h"
#include "world/bn_world.h"

#define R        64                     /* радиус тела */
#define TALL     8192                   /* рост, Z (512 единиц) */
#define STEP     1024                   /* ступенька 64 единицы */
#define EPS_TOL  (BN_CLIP_EPS_Q8 * 4)   /* допуск проверок, Q8 */

static bn_body body(void)
{
    bn_body b;
    b.radius = R;
    b.step = STEP;
    b.mask = BN_CLIP_BLOCK | BN_CLIP_SPRITES;
    b.ignore_sprite = -1;
    return b;
}

static bn_body_pos at(const bn_world *w, int32_t x, int32_t y, int32_t zbot)
{
    bn_body_pos p;
    p.x_q8 = bn_shl64(x, 8);
    p.y_q8 = bn_shl64(y, 8);
    p.zbot = zbot;
    p.ztop = zbot - TALL;
    p.sector = bn_updatesector(w, x, y, -1);
    return p;
}

static int64_t ux(const bn_body_pos *p) { return p->x_q8 >> 8; }
static int64_t uy(const bn_body_pos *p) { return p->y_q8 >> 8; }

/* Три комнаты подряд: A (пол 0), B (пол на 32 выше), C (на 256 выше), плюс низкий проём. */
static void build_rooms(bn_world *w)
{
    bn_world_clear(w);
    BN_CHECK(bn_mb_begin_sector(w, -16384, 0) == 0);            /* A: 0..1024 */
    BN_CHECK(bn_mb_add_rect(w, 0, 0, 1024, 1024) == 0);
    BN_CHECK(bn_mb_begin_sector(w, -16384, -512) == 1);         /* B: ступенька 32 */
    BN_CHECK(bn_mb_add_rect(w, 1024, 0, 2048, 1024) == 0);
    BN_CHECK(bn_mb_begin_sector(w, -16384, -4096) == 2);        /* C: ступенька 256 */
    BN_CHECK(bn_mb_add_rect(w, 2048, 0, 3072, 1024) == 0);
    BN_CHECK(bn_mb_begin_sector(w, -6000, 0) == 3);             /* D: низкий потолок, под A */
    BN_CHECK(bn_mb_add_rect(w, 0, 1024, 1024, 2048) == 0);
    int32_t amb = 0;
    BN_CHECK_EQ_I64(bn_mb_link_portals(w, &amb), 3);
    BN_CHECK(bn_world_rebuild_derived(w) == 0);
}

static void test_wall_stop_and_slide(bn_world *w)
{
    build_rooms(w);
    bn_body b = body();
    /* упор в глухую стену x = 0: остановка на R + ε */
    bn_body_pos p = at(w, 512, 512, 0);
    bn_cliphit hit;
    BN_CHECK_EQ_I64(bn_clipmove(w, &p, -bn_shl64(2000, 8), 0, &b, &hit), BN_HIT_WALL);
    BN_CHECK(p.x_q8 >= bn_shl64(R, 8) && p.x_q8 <= bn_shl64(R, 8) + EPS_TOL);
    BN_CHECK_EQ_I64(uy(&p), 512);
    BN_CHECK_EQ_I64(p.sector, 0);
    /* по диагонали в угол (0, 0): скользит вдоль обеих стен и встаёт в угол */
    p = at(w, 500, 400, 0);
    bn_clipmove(w, &p, -bn_shl64(900, 8), -bn_shl64(700, 8), &b, &hit);
    BN_CHECK(ux(&p) >= R && ux(&p) <= R + 1);
    BN_CHECK(uy(&p) >= R && uy(&p) <= R + 1);
    /* скольжение вдоль стены y = 0: X продолжает расти */
    p = at(w, 200, 200, 0);
    bn_clipmove(w, &p, bn_shl64(300, 8), -bn_shl64(600, 8), &b, &hit);
    BN_CHECK(ux(&p) >= 480 && uy(&p) <= R + 1);
}

static void test_steps_and_ceilings(bn_world *w)
{
    build_rooms(w);
    bn_body b = body();
    bn_cliphit hit;
    /* A → B (ступенька 32 < 64): проходим; B → C (256): упираемся */
    bn_body_pos p = at(w, 512, 512, 0);
    bn_clipmove(w, &p, bn_shl64(1200, 8), 0, &b, &hit);
    BN_CHECK_EQ_I64(p.sector, 1);
    p.zbot = -512; p.ztop = p.zbot - TALL;                      /* встали на пол B */
    bn_clipmove(w, &p, bn_shl64(2000, 8), 0, &b, &hit);
    BN_CHECK_EQ_I64(hit.type, BN_HIT_WALL);
    BN_CHECK_EQ_I64(p.sector, 1);
    BN_CHECK(ux(&p) <= 2048 - R && ux(&p) >= 2048 - R - 1);
    /* с высокого C вниз в B — можно (портал блокирует только снизу) */
    p = at(w, 2500, 512, -4096);
    bn_clipmove(w, &p, -bn_shl64(800, 8), 0, &b, &hit);
    BN_CHECK_EQ_I64(p.sector, 1);
    /* низкий потолок D (−6000): стоя (голова −8192) нельзя, пригнувшись (голова −5000) — можно */
    p = at(w, 512, 512, 0);
    bn_clipmove(w, &p, 0, bn_shl64(1000, 8), &b, &hit);
    BN_CHECK_EQ_I64(p.sector, 0);
    BN_CHECK(uy(&p) <= 1024 - R);
    p = at(w, 512, 512, 0);
    p.ztop = -5000;
    bn_clipmove(w, &p, 0, bn_shl64(1000, 8), &b, &hit);
    BN_CHECK_EQ_I64(p.sector, 3);
}

static void test_thin_pillar_and_sprite(bn_world *w)
{
    bn_world_clear(w);
    static const bn_point room[] = { {0,0},{2048,0},{2048,1024},{0,1024} };
    static const bn_point pillar[] = { {1000,400},{1004,400},{1004,624},{1000,624} };   /* 4 единицы толщиной */
    BN_CHECK(bn_mb_begin_sector(w, -16384, 0) == 0);
    BN_CHECK(bn_mb_add_loop(w, room, 4) == 0 && bn_mb_add_loop(w, pillar, 4) == 0);
    BN_CHECK(bn_world_rebuild_derived(w) == 0);
    bn_body b = body();
    bn_cliphit hit;
    /* один длинный ход сквозь тонкую колонну: не проскакивает */
    bn_body_pos p = at(w, 300, 512, 0);
    bn_clipmove(w, &p, bn_shl64(1500, 8), 0, &b, &hit);
    BN_CHECK_EQ_I64(hit.type, BN_HIT_WALL);
    BN_CHECK(ux(&p) < 1000 - R + 1 && ux(&p) >= 1000 - R - 1);
    /* круглый спрайт с BLOCK: остановка на сумме радиусов */
    int32_t s = bn_sprite_insert(w, 0, 0);
    BN_CHECK(s >= 0);
    w->sprites[s].x = 600; w->sprites[s].y = 200; w->sprites[s].z = 0;
    w->sprites[s].cstat = BN_SPR_BLOCK;
    w->sprites[s].clipdist = 16;                                /* радиус 64 */
    p = at(w, 200, 200, 0);
    bn_clipmove(w, &p, bn_shl64(800, 8), 0, &b, &hit);
    BN_CHECK_EQ_I64(hit.type, BN_HIT_SPRITE);
    BN_CHECK_EQ_I64(hit.index, s);
    BN_CHECK(ux(&p) <= 600 - 128 && ux(&p) >= 600 - 129);
    /* без BN_CLIP_SPRITES спрайт не мешает */
    bn_body nb = b;
    nb.mask = BN_CLIP_BLOCK;
    p = at(w, 200, 200, 0);
    bn_clipmove(w, &p, bn_shl64(800, 8), 0, &nb, &hit);
    BN_CHECK_EQ_I64(ux(&p), 1000);
}

static void test_pushmove_and_zrange(bn_world *w)
{
    build_rooms(w);
    bn_body b = body();
    /* тело наполовину в стене x = 0 — выталкивание */
    bn_body_pos p = at(w, 10, 500, 0);
    BN_CHECK_EQ_I64(bn_pushmove(w, &p, &b), 0);
    BN_CHECK(p.x_q8 >= bn_shl64(R, 8));
    /* в углу */
    p = at(w, 5, 5, 0);
    BN_CHECK_EQ_I64(bn_pushmove(w, &p, &b), 0);
    BN_CHECK(ux(&p) >= R && uy(&p) >= R);
    /* getzrange: у края ступеньки B пол — пол B (выше), подальше — свой */
    bn_zrange z;
    p = at(w, 1024 - 30, 500, 0);
    bn_getzrange(w, &p, &b, &z);
    BN_CHECK_EQ_I64(z.florz, -512);
    BN_CHECK_EQ_I64(z.florhit.type, BN_HIT_SECTOR);
    BN_CHECK_EQ_I64(z.florhit.index, 1);
    p = at(w, 500, 500, 0);
    bn_getzrange(w, &p, &b, &z);
    BN_CHECK_EQ_I64(z.florz, 0);
    BN_CHECK_EQ_I64(z.ceilz, -16384);
    /* у высокой стены C (256 > ступеньки) её пол не считается полом */
    p = at(w, 2048 - 30, 500, -512);
    bn_getzrange(w, &p, &b, &z);
    BN_CHECK_EQ_I64(z.florz, -512);
    /* у низкого потолка D потолок D — над головой пригнувшегося */
    p = at(w, 500, 1024 - 30, 0);
    p.ztop = -5000;
    bn_getzrange(w, &p, &b, &z);
    BN_CHECK_EQ_I64(z.ceilz, -6000);
    /* мост: FLOOR-спрайт с BLOCK на высоте −2000 под телом */
    int32_t s = bn_sprite_insert(w, 0, 0);
    w->sprites[s].x = 500; w->sprites[s].y = 500; w->sprites[s].z = -2000;
    w->sprites[s].cstat = BN_SPR_BLOCK | BN_SPR_TYPE_FLOOR;
    w->sprites[s].xrepeat = w->sprites[s].yrepeat = 32;
    p = at(w, 520, 480, -2100);
    bn_getzrange(w, &p, &b, &z);
    BN_CHECK_EQ_I64(z.florz, -2000);
    BN_CHECK_EQ_I64(z.florhit.type, BN_HIT_SPRITE);
    p = at(w, 520, 480, 0);                                    /* под мостом: это потолок */
    p.ztop = -1000;
    bn_getzrange(w, &p, &b, &z);
    BN_CHECK_EQ_I64(z.ceilz, -2000);
}

/* Нарушение «в стене»: расстояние до непроходимой со стороны тела стены меньше R − допуск. */
static int penetrates(const bn_world *w, const bn_body_pos *p)
{
    const bn_sector *sec = &w->sectors[p->sector];
    const int64_t lim = bn_shl64(R, 8) - EPS_TOL;
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
        if (w->walls[i].nextsector < 0 && bn_clip_dist2_to_wall(w, i, p->x_q8, p->y_q8) < lim * lim) return 1;
    return 0;
}

static void random_walk(bn_world *w, bn_testmap_id id, int32_t param, int32_t steps, uint64_t seed)
{
    BN_CHECK(bn_testmap_build(w, id, param) == 0);
    bn_body b = body();
    bn_rng rng;
    bn_rng_seed(&rng, seed, 5);
    bn_body_pos p = at(w, w->start.x, w->start.y, 0);
    bn_zrange z;
    bn_getzrange(w, &p, &b, &z);
    p.zbot = z.florz; p.ztop = p.zbot - TALL;
    BN_CHECK(bn_pushmove(w, &p, &b) == 0);
    int32_t bad_inside = 0, bad_pen = 0, stuck = 0, moved_total = 0;
    for (int32_t i = 0; i < steps; ++i) {
        const bn_angle a = bn_rng_u32(&rng);
        const int64_t len = bn_shl64(bn_rng_range(&rng, 1, 400), 8);
        const int64_t dx = (len * (bn_cos_lerp(a) >> 14)) >> 16, dy = (len * (bn_sin_lerp(a) >> 14)) >> 16;
        const int64_t ox = p.x_q8, oy = p.y_q8;
        bn_clipmove(w, &p, dx, dy, &b, NULL);
        bn_getzrange(w, &p, &b, &z);
        p.zbot = z.florz; p.ztop = p.zbot - TALL;              /* ноги на полу */
        if (p.x_q8 != ox || p.y_q8 != oy) moved_total++;
        if (!bn_inside(w, (bn_coord)ux(&p), (bn_coord)uy(&p), p.sector)) bad_inside++;
        if (penetrates(w, &p)) bad_pen++;
        if ((i & 63) == 63) {
            /* выход: хотя бы одно из 16 направлений сдвигает тело на ≥ 1 единицу */
            int ok = 0;
            for (int k = 0; k < 16 && !ok; ++k) {
                bn_body_pos q = p;
                const bn_angle d = (bn_angle)k << 28;
                bn_clipmove(w, &q, (bn_cos_lerp(d) >> 14) / 32, (bn_sin_lerp(d) >> 14) / 32, &b, NULL);   /* 8 единиц */
                const int64_t mx = q.x_q8 - p.x_q8, my = q.y_q8 - p.y_q8;
                ok = mx * mx + my * my >= 65536;
            }
            if (!ok) stuck++;
        }
    }
    printf("random walk map %d: %d steps, moved %d, outside %d, penetrations %d, stuck %d\n", (int)id, (int)steps,
           (int)moved_total, (int)bad_inside, (int)bad_pen, (int)stuck);
    BN_CHECK_EQ_I64(bad_inside, 0);
    BN_CHECK_EQ_I64(bad_pen, 0);
    BN_CHECK_EQ_I64(stuck, 0);
    BN_CHECK(moved_total > steps / 2);
}

int main(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) BN_TEST_MAIN_END();
    test_wall_stop_and_slide(w);
    test_steps_and_ceilings(w);
    test_thin_pillar_and_sprite(w);
    test_pushmove_and_zrange(w);
    random_walk(w, BN_TESTMAP_TESTBED, 0, 4000, 1);
    random_walk(w, BN_TESTMAP_SHOWCASE, 0, 4000, 2);
    random_walk(w, BN_TESTMAP_GRID, 12, 4000, 3);
    bn_world_destroy(w);
    BN_TEST_MAIN_END();
}
