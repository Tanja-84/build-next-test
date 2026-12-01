/*
 * test_slice.c — приёмка M5 (spec v2 §7 M5): «уровень проходится от старта до выхода».
 *
 * Бот-проходчик (src/sim/bn_walk.c) проходит «вертикальный срез» (BN_TESTMAP_SLICE): двери,
 * платформа, рычаг и ворота, нырок и подводный тоннель, ключ, телепорт, красная дверь,
 * конвейер, выход — и бой со всеми встреченными врагами. Ввод записывается в демо и
 * проигрывается заново: хэш на каждом тике тот же. Свёртка хэшей — эталон, одинаковый на
 * native и wasm (и в браузере: tests/web/smoke.cjs).
 *
 * M6: враги, оружие и предметы — сценарии Lua (ADR-0008). Повтор ещё раз проверяет на каждом
 * тике, что окружение сценариев не изменилось (сценарии не хранят своего состояния) и что
 * хуки не дали ни одной ошибки.
 */
#include "bn_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim/bn_walk.h"
#include "sim/bn_demo.h"
#include "sim/bn_scripts.h"
#include "world/bn_map_validate.h"
#include "world/bn_testmaps.h"

#define MAX_TICKS (60u * 60u * 6u)        /* 6 минут */
#define BN_SLICE_FNV UINT64_C(0x7c515728a8aac23a)

static bn_sim_state g_sim;
static uint64_t g_hash[MAX_TICKS];

int main(void)
{
    bn_world *map = bn_world_create();
    BN_CHECK(map && bn_testmap_build(map, BN_TESTMAP_SLICE, 0) == 0);
    if (!map) BN_TEST_MAIN_END();
    static bn_val_report r;
    BN_CHECK_EQ_I64(bn_map_validate(map, &r), 0);
    BN_CHECK_EQ_I64(r.warnings, 0);

    bn_demo rec;
    bn_demo_init(&rec, 5, 1, bn_demo_map_hash(map));
    bn_walk_result res;
    const uint64_t fold = bn_walkthrough_run(&g_sim, map, 5, MAX_TICKS, &rec, g_hash, &res);
    printf("walkthrough: %s in %u ticks (%u:%02u), step %d, kills %d/%d, health %d, failed %d, fold FNV=0x%016llx\n",
           res.level_done ? "LEVEL DONE" : (res.dead ? "DIED" : "STOPPED"), res.ticks, res.ticks / 3600u, res.ticks / 60u % 60u,
           (int)res.step, (int)res.kills, (int)res.kills_total, (int)res.health, (int)res.failed, (unsigned long long)fold);
    if (!res.level_done) {
        const bn_player *pl = &g_sim.players[0];
        printf("  player at %lld,%lld sector %d\n", (long long)(pl->x_q8 >> 8), (long long)(pl->y_q8 >> 8), (int)pl->sector);
    }
    BN_CHECK(res.level_done);
    BN_CHECK(!res.dead);
    BN_CHECK(res.kills >= res.kills_total / 2);
    BN_CHECK_EQ_I64(g_sim.game.overflow, 0);

    /* повтор записи: тот же хэш на каждом тике */
    uint32_t mism = 0;
    const uint64_t fold2 = bn_replay_play(&g_sim, map, &rec, g_hash, &mism);
    printf("replay: %u ticks, first mismatch %u, fold FNV=0x%016llx\n", rec.ticks, mism, (unsigned long long)fold2);
    BN_CHECK_EQ_I64(mism, rec.ticks);
    BN_CHECK_EQ_U64(fold2, fold);
    BN_CHECK(g_sim.game.level_done != 0);

    /* через файл .bndemo */
    bn_wbuf b;
    bn_wbuf_init(&b);
    bn_demo_write(&rec, &b);
    bn_demo d2;
    BN_CHECK(bn_demo_read(&d2, b.data, b.size) == 0);
    BN_CHECK_EQ_U64(bn_replay_play(&g_sim, map, &d2, NULL, NULL), fold);
    bn_demo_free(&d2);
    bn_wbuf_free(&b);

    /* сценарии без состояния: окружение Lua не меняется ни на одном тике (ADR-0008, п. 3) */
    {
        bn_world *w = bn_demo_work_world(map);
        bn_sim_init(&g_sim, rec.seed, rec.nplayers);
        bn_sim_attach_world(&g_sim, w, NULL);
        const uint32_t errors0 = bn_scripts_errors(g_sim.scripts);
        uint32_t changed = 0;
        bn_input in[BN_MAX_PLAYERS];
        for (uint32_t t = 0; t < rec.ticks; ++t) {
            memset(in, 0, sizeof in);
            memcpy(in, rec.inputs + (size_t)t * rec.nplayers, (size_t)rec.nplayers * sizeof(bn_input));
            bn_sim_tick(&g_sim, in);
            if (bn_scripts_check(g_sim.scripts) != 0 && !changed) changed = t + 1;
        }
        printf("scripts: environment checked on %u ticks, changed at %u, hook errors %u\n", rec.ticks, changed,
               bn_scripts_errors(g_sim.scripts) - errors0);
        BN_CHECK_EQ_I64(changed, 0);
        BN_CHECK_EQ_I64(bn_scripts_errors(g_sim.scripts), 0);
        BN_CHECK(g_sim.game.level_done != 0);
    }

    BN_CHECK_EQ_U64(fold, BN_SLICE_FNV);
    bn_demo_free(&rec);
    bn_world_destroy(map);
    BN_TEST_MAIN_END();
}
