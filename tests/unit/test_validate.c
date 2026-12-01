/* test_validate.c — валидатор ловит каждый класс нарушений на «испорченной» тестовой карте. */
#include "bn_test.h"
#include "world/bn_world.h"
#include "world/bn_geom.h"
#include "world/bn_map_validate.h"
#include "world/bn_testmaps.h"

static int has_code(const bn_val_report *r, int code)
{
    for (int32_t i = 0; i < r->stored; ++i) if (r->issues[i].code == code) return 1;
    return 0;
}

/* Построить testbed, испортить (последний аргумент — код порчи, может содержать запятые), проверить код. */
#define EXPECT(w, code, level, ...) do { \
    BN_CHECK_EQ_I64(bn_testmap_build((w), BN_TESTMAP_TESTBED, 0), 0); \
    { __VA_ARGS__; } \
    bn_val_report r_; \
    bn_map_validate((w), &r_); \
    BN_CHECK(has_code(&r_, (code))); \
    if ((level) == BN_VAL_ERROR) BN_CHECK(r_.errors > 0); else BN_CHECK(r_.errors == 0 && r_.warnings > 0); \
} while (0)

int main(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) BN_TEST_MAIN_END();

    /* эталон: тестовые карты без ошибок и предупреждений */
    bn_val_report r;
    for (int id = 0; id < 4; ++id) {      /* testbed, overlap, grid:10, showcase */
        BN_CHECK_EQ_I64(bn_testmap_build(w, (bn_testmap_id)id, 10), 0);
        BN_CHECK_EQ_I64(bn_map_validate(w, &r), 0);
        BN_CHECK_EQ_I64(r.warnings, 0);
    }

    EXPECT(w, BN_VE_COUNTS, BN_VAL_ERROR, w->numsectors = 0);
    EXPECT(w, BN_VE_WALL_RANGE, BN_VAL_ERROR, w->sectors[1].wallptr += 1);
    EXPECT(w, BN_VE_POINT2, BN_VAL_ERROR, w->walls[2].point2 = 4);
    /* вывернутый сектор: обход внешнего контура A (стены 0..5) в обратную сторону;
     * остров тоже отрицательный → внешних контуров 0 → ошибка ориентации */
    EXPECT(w, BN_VE_ORIENTATION, BN_VAL_ERROR, {
        bn_coord xs[6], ys[6];
        for (int k = 0; k < 6; ++k) { xs[k] = w->walls[k].x; ys[k] = w->walls[k].y; }
        for (int k = 0; k < 6; ++k) { w->walls[k].x = xs[(6 - k) % 6]; w->walls[k].y = ys[(6 - k) % 6]; }
    });
    EXPECT(w, BN_VE_DEGENERATE, BN_VAL_ERROR, { w->walls[1].x = w->walls[2].x; w->walls[1].y = w->walls[2].y; });
    EXPECT(w, BN_VE_COORD_RANGE, BN_VAL_ERROR, w->walls[0].x = BN_COORD_HARD_LIMIT + 5);
    EXPECT(w, BN_VE_PORTAL_PAIR, BN_VAL_ERROR, { int32_t i = 0; while (w->walls[i].nextwall < 0) ++i; w->walls[i].nextsector = -1; });
    EXPECT(w, BN_VE_PORTAL_PAIR, BN_VAL_ERROR, { int32_t i = 0; while (w->walls[i].nextwall < 0) ++i; w->walls[w->walls[i].nextwall].nextwall = -1;
                w->walls[w->walls[i].nextwall].nextsector = -1; });
    EXPECT(w, BN_VE_PORTAL_GEOM, BN_VAL_ERROR, { int32_t i = 0; while (w->walls[i].nextwall < 0) ++i; w->walls[w->walls[i].point2].x += 1; });
    EXPECT(w, BN_VE_SPRITE_SECT, BN_VAL_ERROR, w->sprites[0].sectnum = 99);
    EXPECT(w, BN_VE_PLANE_PORTAL, BN_VAL_ERROR, w->sectors[0].floor.portal = 3);
    EXPECT(w, BN_VE_START, BN_VAL_ERROR, w->start.sector = -1);
    EXPECT(w, BN_VE_LISTS, BN_VAL_ERROR, w->next_sect[w->head_sect[0]] = 77);

    EXPECT(w, BN_VW_SPRITE_OUTSIDE, BN_VAL_WARN, w->sprites[0].x = 3000);
    EXPECT(w, BN_VW_CEIL_BELOW_FLOOR, BN_VAL_WARN, w->sectors[0].ceiling.z = 100);
    EXPECT(w, BN_VW_START_OUTSIDE, BN_VAL_WARN, w->start.x = 1024);       /* (1024,1024) — в колонне */

    /* починка: односторонний портал разрывается, валидатор снова чист */
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    int32_t i = 0;
    while (w->walls[i].nextwall < 0) ++i;
    int32_t partner = w->walls[i].nextwall;
    w->walls[partner].nextwall = -1;
    w->walls[partner].nextsector = -1;
    BN_CHECK(bn_map_validate(w, &r) > 0);
    BN_CHECK_EQ_I64(bn_map_repair_portals(w), 1);
    BN_CHECK_EQ_I64(bn_map_validate(w, &r), 0);
    BN_CHECK_EQ_I64(w->walls[i].nextwall, -1);

    bn_world_destroy(w);
    BN_TEST_MAIN_END();
}
