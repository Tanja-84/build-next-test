/*
 * test_player.c — игрок M4: скорости «в секунду», прыжок, приседание, ступеньки, низкий
 * потолок, вода, джетпак, плавная камера на ступеньке.
 */
#include "bn_test.h"
#include <string.h>
#include "core/bn_fixed.h"
#include "sim/bn_sim.h"
#include "core/bn_interp.h"
#include "world/bn_geom.h"
#include "world/bn_map_builder.h"
#include "world/bn_world.h"

#define Z16(u) ((u) * 16)

/* Полигон: комната S0 (0..1024 × 0..512), лестница S1..S4 по 48 единиц, площадка S5,
 * уступ S6 на 128 выше площадки, бассейн S7 (lotag 2) к югу от S0, низкий проход S8 к
 * северу (потолок 500 единиц над полом). */
static int build_range(bn_world *w)
{
    bn_world_clear(w);
    int32_t s;
    if ((s = bn_mb_begin_sector(w, -20000, 0)) < 0 || bn_mb_add_rect(w, 0, 0, 1024, 512)) return -1;
    for (int i = 0; i < 4; ++i)
        if (bn_mb_begin_sector(w, -20000, -Z16(48) * (i + 1)) < 0 || bn_mb_add_rect(w, 1024 + 128 * i, 0, 1152 + 128 * i, 512)) return -1;
    if (bn_mb_begin_sector(w, -20000, -Z16(192)) < 0 || bn_mb_add_rect(w, 1536, 0, 2048, 512)) return -1;
    if (bn_mb_begin_sector(w, -20000, -Z16(320)) < 0 || bn_mb_add_rect(w, 2048, 0, 2560, 512)) return -1;
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_rect(w, 0, 512, 1024, 1536)) return -1;
    w->sectors[s].lotag = BN_LOTAG_WATER;
    if (bn_mb_begin_sector(w, -Z16(500), 0) < 0 || bn_mb_add_rect(w, 0, -1024, 1024, 0)) return -1;
    int32_t amb = 0;
    if (bn_mb_link_portals(w, &amb) != 8 || amb) return -1;
    if (bn_world_rebuild_derived(w)) return -1;
    w->start.x = 200; w->start.y = 256; w->start.z = 0;
    w->start.ang = 0;
    w->start.sector = 0;
    return 0;
}

static bn_sim_state g_sim;

static void reset(bn_world *w, bn_coord x, bn_coord y, uint32_t ang_build)
{
    bn_sim_init(&g_sim, 1, 1);
    bn_sim_attach_world(&g_sim, w, NULL);
    bn_player_spawn(&g_sim.players[0], w, &g_sim.tuning, x, y, -1, bn_angle_from_build((int32_t)ang_build));
}

static void run(int32_t ticks, int16_t fvel, int16_t svel, uint32_t buttons)
{
    bn_input in[BN_MAX_PLAYERS];
    memset(in, 0, sizeof in);
    in[0].fvel = fvel;
    in[0].svel = svel;
    in[0].ang = (uint16_t)(g_sim.players[0].ang >> 16);
    in[0].buttons = buttons;
    for (int32_t i = 0; i < ticks; ++i) bn_sim_tick(&g_sim, in);
}

static int64_t px(void) { return g_sim.players[0].x_q8 >> 8; }
static int64_t py(void) { return g_sim.players[0].y_q8 >> 8; }
static int64_t pz(void) { return g_sim.players[0].z_q8 >> 8; }

static void test_walk_run(bn_world *w)
{
    /* ходьба 1 с: 768 единиц минус разгон (~0,06 с) */
    reset(w, 100, 256, 0);
    run(60, BN_INPUT_MAX, 0, 0);
    int64_t d = px() - 100;
    printf("walk 1 s: %lld units\n", (long long)d);
    BN_CHECK(d >= 720 && d <= 768);
    BN_CHECK_EQ_I64(py(), 256);
    /* бег вдвое быстрее: разгон до 1536 — ~0,13 с, за 0,5 с ≈ 1536·(0,5 − 0,064) = 670 */
    reset(w, 100, 256, 0);
    run(30, BN_INPUT_MAX, 0, BN_BTN_RUN);
    d = px() - 100;
    printf("run 0.5 s: %lld units\n", (long long)d);
    BN_CHECK(d >= 650 && d <= 700);
    /* стрейф и диагональ не быстрее прямого хода */
    reset(w, 500, 256, 0);
    run(20, BN_INPUT_MAX, BN_INPUT_MAX, 0);
    const int64_t dx = px() - 500, dy = py() - 256;
    BN_CHECK(dx * dx + dy * dy <= 270 * 270 && dx > 150 && dy > 150);
    /* торможение: отпустили — остановка за доли секунды */
    reset(w, 100, 256, 0);
    run(30, BN_INPUT_MAX, 0, 0);
    run(10, 0, 0, 0);
    const int64_t stop = px();
    run(30, 0, 0, 0);
    BN_CHECK_EQ_I64(px(), stop);
    BN_CHECK_EQ_I64(g_sim.players[0].vx_q8, 0);
}

static void test_jump_crouch(bn_world *w)
{
    reset(w, 300, 256, 0);
    BN_CHECK(g_sim.players[0].flags & BN_PL_ON_GROUND);
    run(1, 0, 0, BN_BTN_JUMP);
    int64_t top = 0;
    int32_t air = 0;
    for (int i = 0; i < 120; ++i) {
        run(1, 0, 0, 0);
        if (-pz() > top) top = -pz();
        if (!(g_sim.players[0].flags & BN_PL_ON_GROUND)) ++air;
    }
    printf("jump: apex %lld Z (%lld units), %d ticks in air\n", (long long)top, (long long)top / 16, (int)air);
    /* √(2gh) даёт 96; дискретный шаг добавляет ≈ v·dt/2 ≈ 6 */
    BN_CHECK(top >= Z16(94) && top <= Z16(104));
    BN_CHECK(air >= 30 && air <= 36);                   /* 2·v/g ≈ 0,52 с */
    BN_CHECK(g_sim.players[0].flags & BN_PL_ON_GROUND);
    BN_CHECK_EQ_I64(pz(), 0);
    /* удержание прыжка не даёт «прыгать на месте»: только по нажатию */
    run(60, 0, 0, BN_BTN_JUMP);
    BN_CHECK_EQ_I64(pz(), 0);
    /* приседание и подъём */
    run(20, 0, 0, BN_BTN_CROUCH);
    BN_CHECK_EQ_I64(g_sim.players[0].height, g_sim.tuning.crouch_height);
    BN_CHECK(g_sim.players[0].flags & BN_PL_CROUCH);
    run(20, 0, 0, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].height, g_sim.tuning.stand_height);
    BN_CHECK_EQ_I64(g_sim.players[0].eye, g_sim.tuning.stand_eye);
}

static void test_low_ceiling(bn_world *w)
{
    /* стоя (720) под потолок 500 не пройти; сидя (400) — проходим; встать там нельзя */
    reset(w, 500, 300, 1536);                           /* взгляд на север (−Y) */
    run(60, BN_INPUT_MAX, 0, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].sector, 0);
    BN_CHECK(py() >= 96 - 1 && py() <= 97);
    run(20, 0, 0, BN_BTN_CROUCH);
    run(60, BN_INPUT_MAX, 0, BN_BTN_CROUCH);
    BN_CHECK_EQ_I64(g_sim.players[0].sector, 8);
    run(30, 0, 0, 0);                                    /* отпустили приседание */
    BN_CHECK(g_sim.players[0].height <= Z16(500) - 16);
    BN_CHECK(g_sim.players[0].flags & BN_PL_CROUCH);
    /* вышли обратно — встаём (круг радиуса 96 должен целиком выйти из-под низкого потолка) */
    reset(w, 500, -300, 512);
    run(90, BN_INPUT_MAX, 0, BN_BTN_CROUCH);
    run(30, 0, 0, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].sector, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].height, g_sim.tuning.stand_height);
}

static void test_stairs(bn_world *w)
{
    /* лестница 4 × 48 до площадки 192, дальше уступ 128 — упор */
    reset(w, 800, 256, 0);
    int32_t max_view = 0;
    for (int i = 0; i < 180; ++i) {
        run(1, BN_INPUT_MAX, 0, 0);
        if (g_sim.players[0].view_dz > max_view) max_view = g_sim.players[0].view_dz;
    }
    printf("stairs: x=%lld z=%lld sector=%d view_dz max %d\n", (long long)px(), (long long)pz(),
           (int)g_sim.players[0].sector, (int)max_view);
    BN_CHECK_EQ_I64(g_sim.players[0].sector, 5);
    BN_CHECK_EQ_I64(pz(), -Z16(192));
    BN_CHECK(px() >= 2048 - 97 && px() <= 2048 - 95);
    BN_CHECK(max_view > 0);                              /* камера поднималась плавно */
    run(60, 0, 0, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].view_dz, 0);
    /* с разбега прыжком на уступ 128 (выше ступеньки, ниже прыжка 96 + ступенька 64) */
    reset(w, 1700, 256, 0);
    run(5, BN_INPUT_MAX, 0, 0);
    run(1, BN_INPUT_MAX, 0, BN_BTN_JUMP);
    run(60, BN_INPUT_MAX, 0, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].sector, 6);
    BN_CHECK_EQ_I64(pz(), -Z16(320));
    /* спуск: лестница вниз без «подпрыгиваний» — всё время на земле */
    reset(w, 1800, 256, 1024);
    int32_t airborne = 0;
    for (int i = 0; i < 120; ++i) {
        run(1, BN_INPUT_MAX, 0, 0);
        airborne += !(g_sim.players[0].flags & BN_PL_ON_GROUND);
    }
    BN_CHECK_EQ_I64(g_sim.players[0].sector, 0);
    BN_CHECK_EQ_I64(pz(), 0);
    BN_CHECK(airborne == 0);
}

static void test_water_jetpack(bn_world *w)
{
    /* вода: гравитация слабая, прыжок — всплытие */
    reset(w, 500, 1000, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].sector, 7);
    run(1, 0, 0, 0);
    BN_CHECK(g_sim.players[0].flags & BN_PL_IN_WATER);
    run(60, 0, 0, BN_BTN_JUMP);
    const int64_t up = -pz();
    printf("swim up 1 s: %lld Z\n", (long long)up);
    BN_CHECK(up > Z16(250) && up < Z16(400));
    run(60, 0, 0, 0);
    BN_CHECK(-pz() < up);                                 /* медленно тонет */
    /* джетпак: включить, подняться, выключить — падение на пол */
    reset(w, 300, 256, 0);
    run(1, 0, 0, BN_BTN_JETPACK);
    BN_CHECK(g_sim.players[0].flags & BN_PL_JETPACK);
    run(60, 0, 0, BN_BTN_JUMP);
    BN_CHECK(-pz() > Z16(500));
    run(30, 0, 0, 0);                                     /* зависание */
    const int64_t hover = pz();
    run(30, 0, 0, 0);
    BN_CHECK(pz() == hover);
    run(1, 0, 0, BN_BTN_JETPACK);
    BN_CHECK(!(g_sim.players[0].flags & BN_PL_JETPACK));
    run(120, 0, 0, 0);
    BN_CHECK_EQ_I64(pz(), 0);
    BN_CHECK(g_sim.players[0].flags & BN_PL_ON_GROUND);
}

static void test_teleport_and_use(bn_world *w)
{
    reset(w, 300, 256, 0);
    const uint32_t t0 = g_sim.players[0].teleports;
    bn_player_spawn(&g_sim.players[0], w, &g_sim.tuning, 700, 300, -1, 0);
    BN_CHECK_EQ_I64(g_sim.players[0].teleports, t0 + 1);
    /* USE перед стеной с тегом */
    w->walls[w->sectors[0].wallptr + 1].lotag = 5;          /* стена x = 1024 или y — какая попадётся */
    reset(w, 300, 256, 1536);
    run(1, 0, 0, BN_BTN_USE);
    const int32_t uw = g_sim.players[0].use_wall;
    BN_CHECK(uw == -1 || w->walls[uw].lotag == 5);
    w->walls[w->sectors[0].wallptr + 1].lotag = 0;
}

static bn_interp g_ip;

static void test_interp(bn_world *w)
{
    reset(w, 100, 256, 0);
    bn_interp_clear(&g_ip);
    const int32_t ix = bn_interp_add64(&g_ip, &g_sim.players[0].x_q8);
    const int32_t iz = bn_interp_add32(&g_ip, &g_sim.players[0].height);
    BN_CHECK(ix == 0 && iz == 1);
    bn_input in[BN_MAX_PLAYERS];
    memset(in, 0, sizeof in);
    in[0].fvel = BN_INPUT_MAX;
    for (int i = 0; i < 20; ++i) { bn_interp_before_tick(&g_ip); bn_sim_tick(&g_sim, in); bn_interp_after_tick(&g_ip); }
    const int64_t a = g_ip.e[ix].prev, b = g_ip.e[ix].cur;
    BN_CHECK(b > a);
    BN_CHECK_EQ_I64(bn_interp_value(&g_ip, ix, 0), a);
    BN_CHECK_EQ_I64(bn_interp_value(&g_ip, ix, 65536), b);
    const int64_t mid = bn_interp_value(&g_ip, ix, 32768);
    BN_CHECK(mid - (a + b) / 2 <= 1 && (a + b) / 2 - mid <= 1);
    /* телепорт: скачок без «пролёта» */
    bn_interp_before_tick(&g_ip);
    bn_player_spawn(&g_sim.players[0], w, &g_sim.tuning, 900, 300, -1, 0);
    bn_interp_after_tick(&g_ip);
    bn_interp_reset(&g_ip, ix);
    BN_CHECK_EQ_I64(bn_interp_value(&g_ip, ix, 16384), bn_shl64(900, 8));
    /* большие значения без переполнения */
    int64_t big = INT64_C(1) << 50;
    bn_interp_clear(&g_ip);
    const int32_t ib = bn_interp_add64(&g_ip, &big);
    big += INT64_C(1) << 40;
    bn_interp_after_tick(&g_ip);
    BN_CHECK_EQ_I64(bn_interp_value(&g_ip, ib, 32768), (INT64_C(1) << 50) + (INT64_C(1) << 39));
}

int main(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w && build_range(w) == 0);
    if (!w) BN_TEST_MAIN_END();
    test_walk_run(w);
    test_jump_crouch(w);
    test_low_ceiling(w);
    test_stairs(w);
    test_water_jetpack(w);
    test_teleport_and_use(w);
    test_interp(w);
    bn_world_destroy(w);
    BN_TEST_MAIN_END();
}
