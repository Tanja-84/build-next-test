/* test_world.c — списки спрайтов по секторам и статусам (аналог insertsprite/deletesprite Build). */
#include "bn_test.h"
#include "world/bn_world.h"
#include "world/bn_geom.h"
#include "world/bn_testmaps.h"
#include "core/bn_rng.h"

static int32_t count_sect(const bn_world *w, int32_t s)
{
    int32_t n = 0;
    for (int32_t i = w->head_sect[s]; i >= 0; i = w->next_sect[i]) n++;
    return n;
}

static int32_t count_stat(const bn_world *w, int32_t st)
{
    int32_t n = 0;
    for (int32_t i = w->head_stat[st]; i >= 0; i = w->next_stat[i]) n++;
    return n;
}

static void test_insert_delete_order(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_GRID, 4), 0);
    int32_t before = w->sprites_used;
    BN_CHECK_EQ_I64(before, 0);
    int32_t a = bn_sprite_insert(w, 3, 1);
    int32_t b = bn_sprite_insert(w, 3, 1);
    int32_t c = bn_sprite_insert(w, 5, 2);
    /* наименьшие свободные индексы по возрастанию */
    BN_CHECK_EQ_I64(a, 0);
    BN_CHECK_EQ_I64(b, 1);
    BN_CHECK_EQ_I64(c, 2);
    /* вставка в голову: обход сектора 3 даёт b, затем a */
    BN_CHECK_EQ_I64(w->head_sect[3], b);
    BN_CHECK_EQ_I64(w->next_sect[b], a);
    BN_CHECK_EQ_I64(count_sect(w, 3), 2);
    BN_CHECK_EQ_I64(count_stat(w, 1), 2);
    BN_CHECK_EQ_I64(count_stat(w, 2), 1);
    BN_CHECK_EQ_I64(bn_world_check_lists(w), 0);
    /* удаление кладёт слот в голову свободного списка: следующая вставка получит его же (LIFO) */
    BN_CHECK_EQ_I64(bn_sprite_delete(w, a), 0);
    BN_CHECK_EQ_I64(bn_sprite_delete(w, a), -1);           /* повторно нельзя */
    BN_CHECK_EQ_I64(bn_sprite_insert(w, 7, 0), a);
    BN_CHECK_EQ_I64(bn_world_check_lists(w), 0);
    /* смена сектора и статуса */
    BN_CHECK_EQ_I64(bn_sprite_change_sect(w, b, 9), 0);
    BN_CHECK_EQ_I64(bn_sprite_change_stat(w, b, 4), 0);
    BN_CHECK_EQ_I64(w->sprites[b].sectnum, 9);
    BN_CHECK_EQ_I64(w->sprites[b].statnum, 4);
    BN_CHECK_EQ_I64(count_sect(w, 3), 0);
    BN_CHECK_EQ_I64(bn_world_check_lists(w), 0);
    /* неверные аргументы */
    BN_CHECK_EQ_I64(bn_sprite_insert(w, -1, 0), -1);
    BN_CHECK_EQ_I64(bn_sprite_insert(w, w->numsectors, 0), -1);
    BN_CHECK_EQ_I64(bn_sprite_insert(w, 0, BN_MAXSTATUS), -1);
    BN_CHECK_EQ_I64(bn_sprite_change_sect(w, 60000, 0), -1);
}

static void test_random_ops_keep_invariants(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_GRID, 8), 0);
    bn_rng r;
    bn_rng_seed(&r, 99u, 3u);
    int32_t live[512];
    int32_t nlive = 0, bad = 0;
    for (int step = 0; step < 20000; ++step) {
        uint32_t op = bn_rng_below(&r, 4);
        if (op == 0 && nlive < 512) {
            int32_t i = bn_sprite_insert(w, (int32_t)bn_rng_below(&r, (uint32_t)w->numsectors), (int16_t)bn_rng_below(&r, 16));
            if (i >= 0) live[nlive++] = i;
        } else if (op == 1 && nlive > 0) {
            uint32_t k = bn_rng_below(&r, (uint32_t)nlive);
            bad += bn_sprite_delete(w, live[k]) != 0;
            live[k] = live[--nlive];
        } else if (op == 2 && nlive > 0) {
            bad += bn_sprite_change_sect(w, live[bn_rng_below(&r, (uint32_t)nlive)], (int32_t)bn_rng_below(&r, (uint32_t)w->numsectors)) != 0;
        } else if (nlive > 0) {
            bad += bn_sprite_change_stat(w, live[bn_rng_below(&r, (uint32_t)nlive)], (int16_t)bn_rng_below(&r, 16)) != 0;
        }
        if ((step % 1000) == 0) bad += bn_world_check_lists(w) != 0;
    }
    BN_CHECK_EQ_I64(bad, 0);
    BN_CHECK_EQ_I64(w->sprites_used, nlive);
    BN_CHECK_EQ_I64(bn_world_check_lists(w), 0);
}

static void test_exhaustion(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_GRID, 2), 0);
    int32_t ok = 0;
    for (int32_t i = 0; i < BN_MAXSPRITES; ++i) ok += bn_sprite_insert(w, 0, 0) >= 0;
    BN_CHECK_EQ_I64(ok, BN_MAXSPRITES);
    BN_CHECK_EQ_I64(bn_sprite_insert(w, 0, 0), -1);          /* мест нет */
    BN_CHECK_EQ_I64(bn_world_check_lists(w), 0);
    BN_CHECK_EQ_I64(bn_sprite_delete(w, 12345), 0);
    BN_CHECK_EQ_I64(bn_sprite_insert(w, 1, 0), 12345);
}

static void test_set_pos_updates_sector(bn_world *w)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    int32_t i = bn_sprite_insert(w, 0, 0);
    BN_CHECK(i >= 0);
    BN_CHECK_EQ_I64(bn_sprite_set_pos(w, i, 3584, 3584, 4096), 0);       /* комната D */
    BN_CHECK_EQ_I64(w->sprites[i].sectnum, bn_updatesector(w, 3584, 3584, -1));
    BN_CHECK_EQ_I64(bn_sprite_set_pos(w, i, 999999, 0, 0), -1);         /* вне карты — не двигается */
    BN_CHECK_EQ_I64(w->sprites[i].x, 3584);
    BN_CHECK_EQ_I64(bn_world_check_lists(w), 0);
}

int main(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) BN_TEST_MAIN_END();
    test_insert_delete_order(w);
    test_random_ops_keep_invariants(w);
    test_exhaustion(w);
    test_set_pos_updates_sector(w);
    bn_world_destroy(w);
    BN_TEST_MAIN_END();
}
