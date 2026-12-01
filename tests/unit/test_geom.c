/* test_geom.c — inside / updatesector / наклоны: свойства и точные значения. */
#include "bn_test.h"
#include "world/bn_world.h"
#include "world/bn_geom.h"
#include "world/bn_testmaps.h"
#include "world/bn_map_builder.h"
#include "core/bn_rng.h"

static int32_t sector_at(const bn_world *w, bn_coord x, bn_coord y) { return bn_updatesector(w, x, y, -1); }

static void test_testbed_points(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    /* порядок секторов: 0 A, 1 проём AB, 2 B, 3 проём BC, 4 C, 5 проём BD, 6 D */
    BN_CHECK_EQ_I64(sector_at(w, 100, 100), 0);
    BN_CHECK_EQ_I64(sector_at(w, 1024, 1024), -1);        /* внутри колонны-острова */
    BN_CHECK_EQ_I64(bn_inside(w, 1024, 1024, 0), 0);
    BN_CHECK_EQ_I64(sector_at(w, 2300, 1000), 1);
    BN_CHECK_EQ_I64(sector_at(w, 2300, 500), -1);         /* стена между комнатами */
    BN_CHECK_EQ_I64(sector_at(w, 3000, 1000), 2);
    BN_CHECK_EQ_I64(sector_at(w, 6000, 1000), 4);
    BN_CHECK_EQ_I64(sector_at(w, 3600, 2300), 5);
    BN_CHECK_EQ_I64(sector_at(w, 4000, 4000), 6);
    BN_CHECK_EQ_I64(sector_at(w, -5, 100), -1);
    BN_CHECK_EQ_I64(sector_at(w, 2000000, 0), -1);
    /* подсказка-сосед: из коридора AB в комнату B за один шаг */
    BN_CHECK_EQ_I64(bn_updatesector(w, 3000, 1000, 1), 2);
    /* точка на общей стене A|проём (x=2048) принадлежит ровно одному из двух */
    int in_a = bn_inside(w, 2048, 1000, 0), in_d = bn_inside(w, 2048, 1000, 1);
    BN_CHECK_EQ_I64(in_a + in_d, 1);
}

static void test_partition_property(bn_world *w)
{
    /* Смежные квадраты без зазоров: любая точка внутри сетки — ровно в одном секторе,
     * в том числе точки на общих рёбрах и в вершинах (полуоткрытое правило). */
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_GRID, 12), 0);
    bn_rng r;
    bn_rng_seed(&r, 5u, 5u);
    int32_t bad = 0, misses = 0;
    bn_coord lo = w->map_bbox.x0, hi = w->map_bbox.x1;
    for (int k = 0; k < 3000; ++k) {
        bn_coord x = lo + 1 + (bn_coord)bn_rng_below(&r, (uint32_t)(hi - lo - 1));
        bn_coord y = lo + 1 + (bn_coord)bn_rng_below(&r, (uint32_t)(hi - lo - 1));
        if (k % 3 == 0) x = lo + 1024 * (bn_coord)bn_rng_range(&r, 1, 11);   /* ровно на ребре */
        if (k % 5 == 0) y = lo + 1024 * (bn_coord)bn_rng_range(&r, 1, 11);
        int32_t hits = 0;
        for (int32_t s = 0; s < w->numsectors; ++s) hits += bn_inside(w, x, y, s);
        bad += hits != 1;
        int32_t found = sector_at(w, x, y);
        misses += found < 0 || !bn_inside(w, x, y, found);
    }
    BN_CHECK_EQ_I64(bad, 0);
    BN_CHECK_EQ_I64(misses, 0);
}

static void test_updatesector_matches_bruteforce(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    bn_rng r;
    bn_rng_seed(&r, 11u, 1u);
    int32_t bad = 0;
    for (int k = 0; k < 5000; ++k) {
        bn_coord x = (bn_coord)bn_rng_range(&r, -500, 7700);
        bn_coord y = (bn_coord)bn_rng_range(&r, -500, 5100);
        int32_t brute = -1;
        for (int32_t s = 0; s < w->numsectors && brute < 0; ++s) if (bn_inside(w, x, y, s)) brute = s;
        int32_t hint = (int32_t)bn_rng_range(&r, -1, w->numsectors - 1);
        bad += bn_updatesector(w, x, y, hint) != brute;
    }
    BN_CHECK_EQ_I64(bad, 0);
}

static void test_overlap_z(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_OVERLAP, 0), 0);
    /* оба «этажа» содержат (512,512); по XY побеждает меньший индекс */
    BN_CHECK_EQ_I64(bn_inside(w, 512, 512, 0) + bn_inside(w, 512, 512, 1), 2);
    BN_CHECK_EQ_I64(bn_updatesector(w, 512, 512, -1), 0);
    BN_CHECK_EQ_I64(bn_updatesector(w, 512, 512, 1), 1);                 /* подсказка выигрывает */
    BN_CHECK_EQ_I64(bn_updatesector_z(w, 512, 512, -4096, -1), 0);       /* между 0 и -8192 */
    BN_CHECK_EQ_I64(bn_updatesector_z(w, 512, 512, -20000, -1), 1);      /* между -16384 и -24576 */
    BN_CHECK_EQ_I64(bn_updatesector_z(w, 512, 512, -12000, -1), -1);     /* между этажами */
    BN_CHECK_EQ_I64(bn_updatesector_z(w, 1500, 512, -4096, 0), 2);       /* сосед через портал */
}

static void test_slopes(bn_world *w)
{
    bn_world_clear(w);
    /* квадрат 2048, первая стена вдоль +X */
    BN_CHECK(bn_mb_begin_sector(w, -16384, 0) == 0);
    BN_CHECK_EQ_I64(bn_mb_add_rect(w, 0, 0, 2048, 2048), 0);
    BN_CHECK_EQ_I64(bn_world_rebuild_derived(w), 0);
    bn_sector *s = &w->sectors[0];
    bn_coord cz, fz;
    bn_getzsofslope(w, 0, 1000, 1000, &cz, &fz);
    BN_CHECK_EQ_I64(cz, -16384);
    BN_CHECK_EQ_I64(fz, 0);
    /* heinum без флага наклона игнорируется (как в Build) */
    s->floor.heinum = 4096;
    BN_CHECK_EQ_I64(bn_plane_z_at(w, 0, &s->floor, 1000, 1000), 0);
    s->floor.stat |= BN_PLANE_SLOPED;
    /* 4096 = 45°: на 1 единицу по перпендикуляру — 16 единиц Z */
    BN_CHECK_EQ_I64(bn_plane_z_at(w, 0, &s->floor, 1000, 0), 0);
    BN_CHECK_EQ_I64(bn_plane_z_at(w, 0, &s->floor, 1000, 1), 16);
    BN_CHECK_EQ_I64(bn_plane_z_at(w, 0, &s->floor, 1000, 1024), 16384);
    BN_CHECK_EQ_I64(bn_plane_z_at(w, 0, &s->floor, 0, 2048), 32768);
    s->floor.heinum = -2048;                                              /* в обратную сторону, 26,6° */
    BN_CHECK_EQ_I64(bn_plane_z_at(w, 0, &s->floor, 7, 1024), -8192);
    /* точка за пределами сектора — экстраполяция плоскости (как в Build) */
    BN_CHECK_EQ_I64(bn_plane_z_at(w, 0, &s->floor, 0, -1024), 8192);
}

static void test_wall_sector_and_bbox(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    int32_t bad = 0;
    for (int32_t s = 0; s < w->numsectors; ++s)
        for (int32_t i = w->sectors[s].wallptr; i < w->sectors[s].wallptr + w->sectors[s].wallnum; ++i)
            bad += bn_wall_sector(w, i) != s;
    BN_CHECK_EQ_I64(bad, 0);
    BN_CHECK_EQ_I64(bn_wall_sector(w, -1), -1);
    BN_CHECK_EQ_I64(w->map_bbox.x0, 0);
    BN_CHECK_EQ_I64(w->map_bbox.y0, 0);
    BN_CHECK_EQ_I64(w->map_bbox.x1, 7168);
    BN_CHECK_EQ_I64(w->map_bbox.y1, 4608);
    /* колонна-остров: внешний контур A > 0, остров < 0 */
    int32_t len = 0;
    BN_CHECK(bn_loop_area2(w, 0, &len) > 0);
    BN_CHECK_EQ_I64(len, 6);
    BN_CHECK(bn_loop_area2(w, 6, &len) < 0);
    BN_CHECK_EQ_I64(len, 4);
}

int main(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) BN_TEST_MAIN_END();
    test_testbed_points(w);
    test_partition_property(w);
    test_updatesector_matches_bruteforce(w);
    test_overlap_z(w);
    test_slopes(w);
    test_wall_sector_and_bbox(w);
    bn_world_destroy(w);
    BN_TEST_MAIN_END();
}
