/*
 * test_ray.c — bn_hitscan / bn_cansee / bn_neartag (M4).
 * Сцены с известным ответом и случайная проверка согласованности: точка попадания лежит в
 * своём секторе, на плоскости (с наклоном) или на стене.
 */
#include "bn_test.h"
#include <string.h>
#include "core/bn_fixed.h"
#include "core/bn_rng.h"
#include "world/bn_geom.h"
#include "world/bn_map_builder.h"
#include "world/bn_ray.h"
#include "world/bn_testmaps.h"
#include "world/bn_world.h"

/* A (пол 0) | B (пол на 32 выше) | C (на 256 выше); под A — D с низким потолком; в A колонна. */
static void build(bn_world *w)
{
    bn_world_clear(w);
    static const bn_point a[] = { {0,0},{1024,0},{1024,1024},{0,1024} };
    static const bn_point pillar[] = { {400,700},{500,700},{500,800},{400,800} };
    BN_CHECK(bn_mb_begin_sector(w, -16384, 0) == 0);
    BN_CHECK(bn_mb_add_loop(w, a, 4) == 0 && bn_mb_add_loop(w, pillar, 4) == 0);
    BN_CHECK(bn_mb_begin_sector(w, -16384, -512) == 1);
    BN_CHECK(bn_mb_add_rect(w, 1024, 0, 2048, 1024) == 0);
    BN_CHECK(bn_mb_begin_sector(w, -16384, -4096) == 2);
    BN_CHECK(bn_mb_add_rect(w, 2048, 0, 3072, 1024) == 0);
    BN_CHECK(bn_mb_begin_sector(w, -6000, 0) == 3);
    BN_CHECK(bn_mb_add_rect(w, 0, 1024, 1024, 2048) == 0);
    int32_t amb = 0;
    BN_CHECK_EQ_I64(bn_mb_link_portals(w, &amb), 3);
    BN_CHECK(bn_world_rebuild_derived(w) == 0);
}

static int32_t wall_at(const bn_world *w, int32_t s, bn_coord x1, bn_coord y1, bn_coord x2, bn_coord y2)
{
    const bn_sector *sec = &w->sectors[s];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        if ((p->x == x1 && p->y == y1 && q->x == x2 && q->y == y2) || (p->x == x2 && p->y == y2 && q->x == x1 && q->y == y1)) return i;
    }
    return -1;
}

static void test_hitscan(bn_world *w)
{
    build(w);
    bn_rayhit h;
    /* горизонтально влево — стена x = 0 */
    BN_CHECK_EQ_I64(bn_hitscan(w, 512, 300, -2000, 0, -16384, 0, 0, 0, 0, &h), BN_HIT_WALL);
    BN_CHECK_EQ_I64(h.wall, wall_at(w, 0, 0, 0, 0, 1024));
    BN_CHECK(h.x >= -1 && h.x <= 1 && h.y == 300 && h.z == -2000);
    /* вправо: через проём в B, ступенька C (выше луча) — стена B→C */
    BN_CHECK_EQ_I64(bn_hitscan(w, 512, 300, -2000, 0, 16384, 0, 0, 0, 0, &h), BN_HIT_WALL);
    BN_CHECK_EQ_I64(h.sector, 1);
    BN_CHECK_EQ_I64(h.wall, wall_at(w, 1, 2048, 0, 2048, 1024));
    BN_CHECK(h.x >= 2047 && h.x <= 2049);
    /* выше ступеньки — долетает до дальней стены C */
    BN_CHECK_EQ_I64(bn_hitscan(w, 512, 300, -8000, 0, 16384, 0, 0, 0, 0, &h), BN_HIT_WALL);
    BN_CHECK_EQ_I64(h.sector, 2);
    BN_CHECK(h.x >= 3071 && h.x <= 3073);
    /* в колонну */
    BN_CHECK_EQ_I64(bn_hitscan(w, 450, 300, -2000, 0, 0, 16384, 0, 0, 0, &h), BN_HIT_WALL);
    BN_CHECK(h.y >= 699 && h.y <= 701);
    /* вниз под 45° (z ×16): пол в 125 единицах впереди */
    BN_CHECK_EQ_I64(bn_hitscan(w, 200, 300, -2000, 0, 1024, 0, 16384, 0, 0, &h), BN_HIT_SECTOR);
    BN_CHECK_EQ_I64(h.plane, BN_PLANE_FLOOR);
    BN_CHECK(h.x >= 324 && h.x <= 326 && h.z >= -1 && h.z <= 1);
    /* вверх — потолок */
    BN_CHECK_EQ_I64(bn_hitscan(w, 200, 300, -2000, 0, 0, 0, -16384, 0, 0, &h), BN_HIT_SECTOR);
    BN_CHECK_EQ_I64(h.plane, BN_PLANE_CEIL);
    BN_CHECK_EQ_I64(h.z, -16384);
    BN_CHECK_EQ_I64(h.x, 200);
    /* предел дальности */
    BN_CHECK_EQ_I64(bn_hitscan(w, 512, 300, -2000, 0, -16384, 0, 0, 0, 100, &h), BN_HIT_NONE);
    BN_CHECK(h.x >= 411 && h.x <= 413);
    /* спрайт с HITSCAN (щит шириной 2·8·xrepeat) на пути */
    int32_t s = bn_sprite_insert(w, 0, 0);
    w->sprites[s].x = 800; w->sprites[s].y = 300; w->sprites[s].z = 0;
    w->sprites[s].cstat = BN_SPR_HITSCAN;
    w->sprites[s].xrepeat = w->sprites[s].yrepeat = 32;     /* полуширина 256, высота 8192 */
    BN_CHECK_EQ_I64(bn_hitscan(w, 200, 300, -2000, 0, 16384, 0, 0, BN_RAY_SPRITES, 0, &h), BN_HIT_SPRITE);
    BN_CHECK_EQ_I64(h.sprite, s);
    BN_CHECK(h.x >= 799 && h.x <= 801);
    /* над спрайтом — мимо; без BN_RAY_SPRITES — мимо */
    BN_CHECK_EQ_I64(bn_hitscan(w, 200, 300, -9000, 0, 16384, 0, 0, BN_RAY_SPRITES, 0, &h), BN_HIT_WALL);
    BN_CHECK_EQ_I64(bn_hitscan(w, 200, 300, -2000, 0, 16384, 0, 0, 0, 0, &h), BN_HIT_WALL);
    /* решётка (портал с HITSCAN): останавливает с BN_RAY_MASKED */
    int32_t g = wall_at(w, 0, 1024, 0, 1024, 1024);
    w->walls[g].cstat |= BN_WALL_HITSCAN;
    BN_CHECK_EQ_I64(bn_hitscan(w, 200, 100, -8000, 0, 16384, 0, 0, BN_RAY_MASKED, 0, &h), BN_HIT_WALL);
    BN_CHECK_EQ_I64(h.wall, g);
    BN_CHECK_EQ_I64(bn_hitscan(w, 200, 100, -8000, 0, 16384, 0, 0, 0, 0, &h), BN_HIT_WALL);
    BN_CHECK_EQ_I64(h.sector, 2);
}

static void test_cansee(bn_world *w)
{
    build(w);
    BN_CHECK(bn_cansee(w, 200, 300, -2000, 0, 1500, 300, -2000, 1));      /* A → B */
    /* к низкой точке в C: на x = 2048 луч ниже пола C (−3768 > −4096) — закрывает ступенька */
    BN_CHECK(!bn_cansee(w, 200, 300, -2000, 0, 2500, 300, -4200, 2));
    BN_CHECK(bn_cansee(w, 200, 300, -8000, 0, 2500, 300, -8000, 2));      /* поверх ступеньки */
    BN_CHECK(!bn_cansee(w, 450, 300, -2000, 0, 450, 900, -2000, 0));      /* колонна */
    BN_CHECK(bn_cansee(w, 300, 300, -2000, 0, 300, 1500, -2000, 3));      /* под низкий потолок D */
    /* с высоты −15000: в проёме y = 1024 луч на −7157, выше потолка D (−6000) — закрыто */
    BN_CHECK(!bn_cansee(w, 300, 300, -15000, 0, 300, 1500, -2000, 3));
    BN_CHECK(bn_cansee(w, 300, 300, -2000, 0, 300, 300, -2000, 0));       /* та же точка */
    BN_CHECK(bn_cansee(w, 300, 300, -2000, 0, 600, 300, 0, 0));           /* точка на полу видна */
    BN_CHECK(!bn_cansee(w, 300, 300, -2000, 0, 600, 300, 200, 0));        /* под полом — нет */
    /* симметрия на случайных парах точек в testbed */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0) == 0);
    bn_rng rng;
    bn_rng_seed(&rng, 9, 1);
    int32_t asym = 0, pairs = 0;
    for (int32_t i = 0; i < 2000; ++i) {
        bn_coord x1 = (bn_coord)bn_rng_range(&rng, 0, 7168), y1 = (bn_coord)bn_rng_range(&rng, 0, 4608);
        bn_coord x2 = (bn_coord)bn_rng_range(&rng, 0, 7168), y2 = (bn_coord)bn_rng_range(&rng, 0, 4608);
        int32_t s1 = bn_updatesector(w, x1, y1, -1), s2 = bn_updatesector(w, x2, y2, -1);
        if (s1 < 0 || s2 < 0) continue;
        bn_coord c1, f1, c2, f2;
        bn_getzsofslope(w, s1, x1, y1, &c1, &f1);
        bn_getzsofslope(w, s2, x2, y2, &c2, &f2);
        bn_coord z1 = (c1 + f1) / 2, z2 = (c2 + f2) / 2;
        ++pairs;
        asym += bn_cansee(w, x1, y1, z1, s1, x2, y2, z2, s2) != bn_cansee(w, x2, y2, z2, s2, x1, y1, z1, s1);
    }
    printf("cansee: %d pairs, %d asymmetric\n", (int)pairs, (int)asym);
    BN_CHECK(pairs > 400);
    BN_CHECK(asym * 100 <= pairs);        /* редкие расхождения допустимы только на касаниях углов */
}

static void test_neartag(bn_world *w)
{
    build(w);
    bn_neartag_result nt;
    /* стена с тегом впереди */
    int32_t wl = wall_at(w, 0, 0, 0, 0, 1024);
    w->walls[wl].lotag = 7;
    bn_neartag(w, 200, 300, -2000, 0, BN_ANG_180, 512, &nt);
    BN_CHECK_EQ_I64(nt.wall, wl);
    BN_CHECK(nt.wall_dist >= 199 && nt.wall_dist <= 201);
    bn_neartag(w, 200, 300, -2000, 0, BN_ANG_180, 100, &nt);     /* дальше руки */
    BN_CHECK_EQ_I64(nt.wall, -1);
    /* сектор с тегом за порталом (дверь): B */
    w->sectors[1].lotag = 20;
    bn_neartag(w, 900, 300, -2000, 0, 0, 512, &nt);
    BN_CHECK_EQ_I64(nt.sector, 1);
    bn_neartag(w, 100, 300, -2000, 0, 0, 512, &nt);              /* портал дальше руки */
    BN_CHECK_EQ_I64(nt.sector, -1);
    /* спрайт с тегом на луче */
    int32_t s = bn_sprite_insert(w, 0, 0);
    w->sprites[s].x = 600; w->sprites[s].y = 310; w->sprites[s].z = 0;
    w->sprites[s].hitag = 3;
    w->sprites[s].clipdist = 16;
    bn_neartag(w, 300, 300, -2000, 0, 0, 512, &nt);
    BN_CHECK_EQ_I64(nt.sprite, s);
    BN_CHECK(nt.sprite_dist >= 299 && nt.sprite_dist <= 301);
}

/* Согласованность: точка попадания в своём секторе и на поверхности. */
static void test_random_hits(bn_world *w, bn_testmap_id id)
{
    BN_CHECK(bn_testmap_build(w, id, 0) == 0);
    bn_rng rng;
    bn_rng_seed(&rng, 17 + (uint64_t)id, 2);
    int32_t bad_sector = 0, bad_plane = 0, bad_wall = 0, n = 0;
    const bn_bbox *bb = &w->map_bbox;
    for (int32_t i = 0; i < 3000; ++i) {
        bn_coord x = (bn_coord)bn_rng_range(&rng, bb->x0, bb->x1), y = (bn_coord)bn_rng_range(&rng, bb->y0, bb->y1);
        int32_t s = bn_updatesector(w, x, y, -1);
        if (s < 0) continue;
        bn_coord cz, fz;
        bn_getzsofslope(w, s, x, y, &cz, &fz);
        bn_coord z = (bn_coord)bn_rng_range(&rng, cz + 16, fz - 16);
        bn_angle a = bn_rng_u32(&rng);
        int32_t vz = bn_rng_range(&rng, -20000, 20000);
        bn_rayhit h;
        int32_t t = bn_hitscan(w, x, y, z, s, bn_cos_lerp(a) >> 16, bn_sin_lerp(a) >> 16, vz, 0, 0, &h);
        ++n;
        if (t == BN_HIT_SECTOR) {
            bn_coord hc, hf;
            bn_getzsofslope(w, h.sector, h.x, h.y, &hc, &hf);
            const bn_coord pz = h.plane == BN_PLANE_FLOOR ? hf : hc;
            if (h.z - pz > 32 || pz - h.z > 32) bad_plane++;
            /* точка на плоскости — в секторе луча (с допуском на край) */
            if (!bn_inside(w, h.x, h.y, h.sector) && bn_updatesector(w, h.x, h.y, h.sector) < 0) bad_sector++;
        } else if (t == BN_HIT_WALL) {
            const bn_wall *a0 = &w->walls[h.wall], *b0 = &w->walls[a0->point2];
            const int64_t ex = (int64_t)b0->x - a0->x, ey = (int64_t)b0->y - a0->y;
            const int64_t cr = ex * ((int64_t)h.y - a0->y) - ey * ((int64_t)h.x - a0->x);
            const int64_t len = (int64_t)bn_isqrt64((uint64_t)(ex * ex + ey * ey));
            if (cr > 2 * len || cr < -2 * len) bad_wall++;                  /* дальше 2 единиц от прямой */
        }
    }
    printf("random hitscan map %d: %d rays, plane %d, sector %d, wall %d\n", (int)id, (int)n, (int)bad_plane,
           (int)bad_sector, (int)bad_wall);
    BN_CHECK(n > 1000);
    BN_CHECK_EQ_I64(bad_plane, 0);
    BN_CHECK_EQ_I64(bad_sector, 0);
    BN_CHECK_EQ_I64(bad_wall, 0);
}

int main(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) BN_TEST_MAIN_END();
    test_hitscan(w);
    test_cansee(w);
    test_neartag(w);
    test_random_hits(w, BN_TESTMAP_TESTBED);
    test_random_hits(w, BN_TESTMAP_SHOWCASE);
    bn_world_destroy(w);
    BN_TEST_MAIN_END();
}
