/*
 * test_replay.c — приёмка M4: 10 минут игры (36 000 тиков, 2 игрока-бота) на карте-ловушке.
 *   - на каждом тике: игрок в своём секторе, не в стене, ноги не ниже пола;
 *     раз в 64 тика — «выход»: хотя бы одно из 16 направлений сдвигает тело;
 *   - запись ввода → файл .bndemo → чтение → повтор: тот же хэш на КАЖДОМ тике;
 *   - свёртка хэшей — эталон BN_REPLAY_TRAPS_FNV: совпадает на native и wasm (и в браузере,
 *     tests/web/smoke.cjs);
 *   - изменение одного бита ввода расходится ровно с этого тика.
 */
#include "bn_test.h"
#include <stdlib.h>
#include <string.h>
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "sim/bn_demo.h"
#include "world/bn_clip.h"
#include "world/bn_geom.h"
#include "world/bn_testmaps.h"

#define TICKS   (60u * 60u * 10u)
#define PLAYERS 2u
#define SEED    UINT64_C(0x4D34)
#define BN_REPLAY_TRAPS_FNV UINT64_C(0x553d8a1b24a4db70)

static bn_sim_state g_sim, g_sim2;
static uint64_t g_hash[TICKS];

typedef struct {
    int32_t outside, penetrate, below_floor, stuck, escapes;
    uint8_t visited[(BN_MAXSECTORS + 7) / 8];
    int32_t nvisited;
} checks;

static void check_tick(void *ctx, const bn_sim_state *s, uint32_t tick)
{
    checks *c = (checks *)ctx;
    const bn_world *w = s->world;
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        const bn_player *pl = &s->players[p];
        const bn_coord x = (bn_coord)(pl->x_q8 >> 8), y = (bn_coord)(pl->y_q8 >> 8);
        if (pl->sector < 0 || !bn_inside(w, x, y, pl->sector)) { c->outside++; continue; }
        if (!(c->visited[pl->sector >> 3] & (1u << (pl->sector & 7)))) {
            c->visited[pl->sector >> 3] |= (uint8_t)(1u << (pl->sector & 7));
            c->nvisited++;
        }
        const bn_sector *sec = &w->sectors[pl->sector];
        const int64_t lim = bn_shl64(s->tuning.radius, 8) - 4 * BN_CLIP_EPS_Q8;
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
            if (w->walls[i].nextsector < 0 && bn_clip_dist2_to_wall(w, i, pl->x_q8, pl->y_q8) < lim * lim) { c->penetrate++; break; }
        bn_body_pos bp = { pl->x_q8, pl->y_q8, (int32_t)(pl->z_q8 >> 8) - pl->height, (int32_t)(pl->z_q8 >> 8), pl->sector };
        bn_body b = { s->tuning.radius, s->tuning.step, BN_CLIP_BLOCK | BN_CLIP_SPRITES, pl->body };   /* своё тело — не препятствие */
        /* провал: ноги ниже пола СВОЕГО сектора в точке центра (соседний пол выше в пределах
         * ступеньки — это ступенька, на которую тело поднимется на следующем тике) */
        bn_coord cz, fz;
        bn_getzsofslope(w, pl->sector, x, y, &cz, &fz);
        if ((pl->z_q8 >> 8) > fz + 1) {
            if (c->below_floor < 3)
                printf("below floor: tick %u player %u at %d,%d z=%lld floor=%d sector %d flags %u vz=%lld\n", tick, p,
                       (int)x, (int)y, (long long)(pl->z_q8 >> 8), (int)fz, (int)pl->sector, pl->flags, (long long)pl->vz_q8);
            c->below_floor++;
        }
        if ((tick & 63) == 63) {
            int ok = 0;
            for (int k = 0; k < 16 && !ok; ++k) {
                bn_body_pos q = bp;
                const bn_angle d = (bn_angle)k << 28;
                bn_clipmove(w, &q, (bn_cos_lerp(d) >> 14) / 32, (bn_sin_lerp(d) >> 14) / 32, &b, NULL);
                const int64_t mx = q.x_q8 - bp.x_q8, my = q.y_q8 - bp.y_q8;
                ok = mx * mx + my * my >= 65536;
            }
            c->escapes++;
            if (!ok) {
                if (c->stuck < 5) printf("stuck: tick %u player %u at %d,%d sector %d\n", tick, p, (int)x, (int)y, (int)pl->sector);
                c->stuck++;
            }
        }
    }
}

/* Идти к точке (вершине клина, стыку секторов) 12 с, затем 12 с назад к старту: тело не в
 * стене, не застряло и возвращается к старту. В клин тело заходит, пока его ширина больше
 * диаметра тела (192): для 14° — до ~770 единиц от вершины. */
static void push_into(bn_world *w, bn_coord sx, bn_coord sy, bn_coord tx, bn_coord ty, const char *what)
{
    static checks c;
    memset(&c, 0, sizeof c);
    bn_sim_init(&g_sim2, 1, 1);
    bn_sim_attach_world(&g_sim2, w, NULL);
    bn_player_spawn(&g_sim2.players[0], w, &g_sim2.tuning, sx, sy, -1, 0);
    bn_input in[BN_MAX_PLAYERS];
    for (uint32_t t = 0; t < 1440; ++t) {
        const bn_player *pl = &g_sim2.players[0];
        memset(in, 0, sizeof in);
        bn_angle a = bn_atan2((int64_t)ty - (pl->y_q8 >> 8), (int64_t)tx - (pl->x_q8 >> 8));
        if (t >= 720) a = bn_atan2((int64_t)sy - (pl->y_q8 >> 8), (int64_t)sx - (pl->x_q8 >> 8));
        in[0].ang = (uint16_t)(a >> 16);
        in[0].fvel = BN_INPUT_MAX;
        in[0].buttons = (t & 1) ? BN_BTN_RUN : 0u;          /* бег через тик: дёрганый ввод */
        bn_sim_tick(&g_sim2, in);
        check_tick(&c, &g_sim2, t | 63);                    /* тест выхода — на каждом тике */
        if (t == 719) {
            const int64_t dx = (g_sim2.players[0].x_q8 >> 8) - tx, dy = (g_sim2.players[0].y_q8 >> 8) - ty;
            printf("%s: closest %lld units from target\n", what, (long long)bn_isqrt64((uint64_t)(dx * dx + dy * dy)));
        }
    }
    const int64_t dx = (g_sim2.players[0].x_q8 >> 8) - sx, dy = (g_sim2.players[0].y_q8 >> 8) - sy;
    const int64_t back = (int64_t)bn_isqrt64((uint64_t)(dx * dx + dy * dy));
    printf("%s: outside %d, in walls %d, stuck %d; %lld units from start after coming back\n", what, (int)c.outside,
           (int)c.penetrate, (int)c.stuck, (long long)back);
    BN_CHECK_EQ_I64(c.outside, 0);
    BN_CHECK_EQ_I64(c.penetrate, 0);
    BN_CHECK_EQ_I64(c.stuck, 0);
    BN_CHECK(back < 400);
}

int main(void)
{
    bn_world *w = bn_world_create(), *w2 = bn_world_create();
    BN_CHECK(w && w2 && bn_testmap_build(w, BN_TESTMAP_TRAPS, 0) == 0 && bn_testmap_build(w2, BN_TESTMAP_TRAPS, 0) == 0);
    if (!w || !w2) BN_TEST_MAIN_END();

    /* запись: 10 минут игры ботов с проверками на каждом тике */
    static checks c;
    memset(&c, 0, sizeof c);
    bn_demo rec;
    bn_demo_init(&rec, SEED, PLAYERS, bn_demo_map_hash(w));
    const uint64_t fold = bn_replay_record_bots(&g_sim, w, SEED, PLAYERS, TICKS, &rec, g_hash, check_tick, &c);
    printf("record: %u ticks x %u players, fold FNV=0x%016llx\n", TICKS, PLAYERS, (unsigned long long)fold);
    printf("checks: outside %d, in walls %d, below floor %d, stuck %d of %d escape tests, sectors visited %d of %d\n",
           (int)c.outside, (int)c.penetrate, (int)c.below_floor, (int)c.stuck, (int)c.escapes, (int)c.nvisited,
           (int)w->numsectors);
    BN_CHECK_EQ_I64(c.outside, 0);
    BN_CHECK_EQ_I64(c.penetrate, 0);
    BN_CHECK_EQ_I64(c.below_floor, 0);
    BN_CHECK_EQ_I64(c.stuck, 0);
    BN_CHECK(c.nvisited >= 18);
    BN_CHECK_EQ_U64(fold, BN_REPLAY_TRAPS_FNV);

    /* файл .bndemo: запись → чтение */
    bn_wbuf buf;
    bn_wbuf_init(&buf);
    bn_demo_write(&rec, &buf);
    BN_CHECK(!buf.failed);
    printf("demo: %zu bytes\n", buf.size);
    bn_demo d2;
    BN_CHECK(bn_demo_read(&d2, buf.data, buf.size) == 0);
    BN_CHECK_EQ_I64(d2.ticks, TICKS);
    BN_CHECK_EQ_U64(d2.map_hash, bn_demo_map_hash(w2));
    BN_CHECK(memcmp(d2.inputs, rec.inputs, (size_t)TICKS * PLAYERS * sizeof(bn_input)) == 0);
    buf.data[3] ^= 1;
    bn_demo bad;
    BN_CHECK(bn_demo_read(&bad, buf.data, buf.size) != 0);
    BN_CHECK(bn_demo_read(&bad, buf.data, buf.size - 1) != 0);
    buf.data[3] ^= 1;

    /* повтор на другом экземпляре мира: тот же хэш на каждом тике */
    uint32_t mism = 0;
    const uint64_t fold2 = bn_replay_play(&g_sim2, w2, &d2, g_hash, &mism);
    BN_CHECK_EQ_I64(mism, TICKS);
    BN_CHECK_EQ_U64(fold2, fold);

    /* чувствительность: один бит ввода на тике 5000 — расхождение ровно с него */
    d2.inputs[5000u * PLAYERS].buttons ^= BN_BTN_JUMP;
    bn_replay_play(&g_sim2, w2, &d2, g_hash, &mism);
    printf("flip at 5000: first mismatch at %u\n", mism);
    BN_CHECK(mism >= 5000 && mism < 5000 + 120);
    d2.inputs[5000u * PLAYERS].buttons ^= BN_BTN_JUMP;
    d2.inputs[9000u * PLAYERS + 1].ang ^= 1u << 10;
    bn_replay_play(&g_sim2, w2, &d2, g_hash, &mism);
    BN_CHECK_EQ_I64(mism, 9000);

    /* острые углы, стык 8 секторов, тонкая стенка, узкий коридор */
    BN_CHECK(bn_testmap_build(w2, BN_TESTMAP_TRAPS, 0) == 0);
    push_into(w2, 512, 600, 512, -4096, "wedge 14 deg");
    push_into(w2, 1792, 600, 1792, -10000, "wedge 6 deg");
    push_into(w2, 10560, 600, 10560, -512, "fan vertex");
    push_into(w2, 3250, -300, 3250, -2000, "thin wall");
    push_into(w2, 4391, 600, 4391, -1500, "corridor 190");
    push_into(w2, 6500, 600, 6500, -1500, "4-unit strip");

    /* ещё карты и сиды без эталона: те же проверки, по 3 минуты игры */
    static const struct { bn_testmap_id map; uint64_t seed; } extra[] = {
        { BN_TESTMAP_TRAPS, 101 }, { BN_TESTMAP_TRAPS, 202 }, { BN_TESTMAP_TRAPS, 303 },
        { BN_TESTMAP_TESTBED, 404 }, { BN_TESTMAP_SHOWCASE, 505 }, { BN_TESTMAP_GRID, 606 },
    };
    for (size_t k = 0; k < sizeof extra / sizeof extra[0]; ++k) {
        BN_CHECK(bn_testmap_build(w2, extra[k].map, extra[k].map == BN_TESTMAP_GRID ? 12 : 0) == 0);
        memset(&c, 0, sizeof c);
        bn_replay_record_bots(&g_sim2, w2, extra[k].seed, 3, 60u * 60u * 3u, NULL, NULL, check_tick, &c);
        printf("bots map %d seed %llu: outside %d, in walls %d, below floor %d, stuck %d of %d, sectors %d of %d\n",
               (int)extra[k].map, (unsigned long long)extra[k].seed, (int)c.outside, (int)c.penetrate, (int)c.below_floor,
               (int)c.stuck, (int)c.escapes, (int)c.nvisited, (int)w2->numsectors);
        BN_CHECK_EQ_I64(c.outside, 0);
        BN_CHECK_EQ_I64(c.penetrate, 0);
        BN_CHECK_EQ_I64(c.below_floor, 0);
        BN_CHECK_EQ_I64(c.stuck, 0);
    }

    bn_demo_free(&bad);
    bn_demo_free(&d2);
    bn_demo_free(&rec);
    bn_wbuf_free(&buf);
    bn_world_destroy(w);
    bn_world_destroy(w2);
    BN_TEST_MAIN_END();
}
