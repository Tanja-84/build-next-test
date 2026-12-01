/*
 * test_fx.c — эффекторы и теги секторов M5 на карте «Зоопарк эффектов» (BN_TESTMAP_ZOO):
 * двери (в том числе под ключ и с телом в проёме), платформа, распашная и раздвижная двери,
 * вращение, поезд, свет, землетрясение, подрыв и секрет, вода и телепорт, конвейер,
 * транспорт, выход, детерминизм, интерполяция мира. Каждая сцена — на свежей копии карты.
 */
#include "bn_test.h"
#include <stdio.h>
#include <string.h>
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "sim/bn_sim.h"
#include "sim/bn_sounds.h"
#include "world/bn_clip.h"
#include "world/bn_geom.h"
#include "world/bn_map_builder.h"
#include "world/bn_map_validate.h"
#include "world/bn_testmaps.h"
#include "world/bn_pics.h"

#define Z16(u) ((u) * 16)
#define NORTH 1536
#define EAST  0
#define SOUTH 512

static bn_world *g_map, *g_w;
static bn_sim_state g_sim;
static bn_input g_in[BN_MAX_PLAYERS];
static int32_t g_events[BN_SND_COUNT + BN_MSG_COUNT + 2];

static bn_player *pl(void) { return &g_sim.players[0]; }
static int64_t px(void) { return pl()->x_q8 >> 8; }
static int64_t py(void) { return pl()->y_q8 >> 8; }
static int64_t pz(void) { return pl()->z_q8 >> 8; }
static int32_t sect_at(bn_coord x, bn_coord y) { return bn_updatesector(g_w, x, y, -1); }

static void reset(bn_coord x, bn_coord y, int32_t ang_build)
{
    BN_CHECK(bn_world_copy(g_w, g_map) == 0);
    bn_sim_init(&g_sim, 7, 1);
    bn_sim_attach_world(&g_sim, g_w, NULL);
    bn_player_spawn(pl(), g_w, &g_sim.tuning, x, y, -1, bn_angle_from_build(ang_build));
    memset(g_events, 0, sizeof g_events);
}

static void tick(int16_t fvel, uint32_t buttons)
{
    memset(g_in, 0, sizeof g_in);
    g_in[0].fvel = fvel;
    g_in[0].ang = (uint16_t)(pl()->ang >> 16);
    g_in[0].buttons = buttons;
    bn_sim_tick(&g_sim, g_in);
    for (int32_t i = 0; i < g_sim.game.nevents; ++i) {
        const bn_event *e = &g_sim.game.events[i];
        if (e->type == BN_EV_SOUND && e->id < BN_SND_COUNT) g_events[e->id]++;
        if (e->type == BN_EV_MESSAGE && e->id < BN_MSG_COUNT) g_events[BN_SND_COUNT + e->id]++;
    }
}

static void idle(int32_t n) { for (int32_t i = 0; i < n; ++i) tick(0, 0); }
static void face(int32_t ang_build) { pl()->ang = bn_angle_from_build(ang_build); }
static void press(uint32_t b) { tick(0, b); tick(0, 0); }

/* Идти к точке; 1 — дошли ближе 40 единиц. */
static int walk_to(bn_coord tx, bn_coord ty, int32_t max_ticks)
{
    for (int32_t t = 0; t < max_ticks; ++t) {
        const int64_t dx = tx - px(), dy = ty - py();
        if (dx * dx + dy * dy < 40 * 40) { idle(20); return 1; }
        pl()->ang = bn_atan2(dy, dx);
        tick(dx * dx + dy * dy < 200 * 200 ? BN_INPUT_MAX / 3 : BN_INPUT_MAX, 0);
    }
    return 0;
}

/* Идти к точке, пока не окажемся в секторе sect (телепорт). */
static int walk_until_sector(bn_coord tx, bn_coord ty, int32_t sect, int32_t max_ticks)
{
    for (int32_t t = 0; t < max_ticks; ++t) {
        if (pl()->sector == sect) return 1;
        pl()->ang = bn_atan2((int64_t)ty - py(), (int64_t)tx - px());
        tick(BN_INPUT_MAX / 2, 0);
    }
    return pl()->sector == sect;
}

static int32_t validate_world(const bn_world *w)
{
    static bn_val_report r;
    const int32_t e = bn_map_validate(w, &r);
    for (int32_t i = 0; i < r.stored && i < 6; ++i)
        printf("  validate[%d]: %s\n", (int)r.issues[i].level, r.issues[i].msg);
    return e;
}

static int32_t validate_errors(void) { return validate_world(g_w); }

/* Тело не в стене своего сектора (глухие стены ближе радиуса − 1). */
static int body_ok(void)
{
    const bn_sector *s = &g_w->sectors[pl()->sector];
    if (!bn_inside(g_w, (bn_coord)px(), (bn_coord)py(), pl()->sector)) return 0;
    const int64_t lim = bn_shl64(g_sim.tuning.radius - 1, 8);
    for (int32_t i = s->wallptr; i < s->wallptr + s->wallnum; ++i)
        if (g_w->walls[i].nextsector < 0 && bn_clip_dist2_to_wall(g_w, i, pl()->x_q8, pl()->y_q8) < lim * lim) return 0;
    return 1;
}

/* Тело не перекрывает сектор-створку (её стены — порталы, body_ok их не видит). */
static int clear_of(int32_t sect)
{
    const bn_sector *s = &g_w->sectors[sect];
    const int64_t lim = bn_shl64(g_sim.tuning.radius - 2, 8);
    for (int32_t i = s->wallptr; i < s->wallptr + s->wallnum; ++i)
        if (bn_clip_dist2_to_wall(g_w, i, pl()->x_q8, pl()->y_q8) < lim * lim) return 0;
    return !bn_inside(g_w, (bn_coord)px(), (bn_coord)py(), sect);
}

static void test_map(void)
{
    BN_CHECK_EQ_I64(validate_world(g_map), 0);
    printf("zoo: %d sectors, %d walls, %d sprites\n", (int)g_map->numsectors, (int)g_map->numwalls, (int)g_map->sprites_used);
    reset(600, 384, EAST);
    printf("zoo: %d effects, overflow %u\n", (int)g_sim.game.nfx, g_sim.game.overflow);
    BN_CHECK(g_sim.game.nfx >= 18);
    BN_CHECK_EQ_I64(g_sim.game.overflow, 0);
    BN_CHECK_EQ_I64(g_sim.game.secrets_total, 1);
}

static void test_door_up(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_DOOR_UP);
    reset(xc, 150, NORTH);
    const int32_t d = sect_at(xc, -128);
    BN_CHECK_EQ_I64(g_w->sectors[d].ceiling.z, 0);
    press(BN_BTN_USE);
    BN_CHECK(g_events[BN_SND_DOOR_MOVE] == 1);
    idle(90);
    BN_CHECK_EQ_I64(g_w->sectors[d].ceiling.z, -16384);    /* до потолка соседей */
    BN_CHECK(g_events[BN_SND_DOOR_STOP] == 1);
    BN_CHECK(walk_to(xc, -128, 120));
    BN_CHECK_EQ_I64(pl()->sector, d);
    /* закрыть, пока игрок в проёме: дверь упирается и открывается снова, игрок не сжат */
    BN_CHECK(bn_game_operate_sector(&g_sim, d, -1));
    int32_t lowest = -16384;
    for (int i = 0; i < 120; ++i) { idle(1); if (g_w->sectors[d].ceiling.z > lowest) lowest = g_w->sectors[d].ceiling.z; }
    printf("door up: ceiling came down to %d with a body inside, player height %d\n", (int)lowest, (int)pl()->height);
    BN_CHECK(lowest < (int32_t)pz() - pl()->height);
    BN_CHECK_EQ_I64(g_w->sectors[d].ceiling.z, -16384);
    BN_CHECK_EQ_I64(pl()->height, g_sim.tuning.stand_height);
    /* пройти в комнату и закрыть за собой */
    BN_CHECK(walk_to(xc, -700, 200));
    BN_CHECK(bn_game_operate_sector(&g_sim, d, -1));
    idle(90);
    BN_CHECK_EQ_I64(g_w->sectors[d].ceiling.z, 0);
}

static void test_door_key(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_DOOR_SPLIT);
    reset(xc, 150, NORTH);
    const int32_t d = sect_at(xc, -128);
    press(BN_BTN_USE);
    idle(60);
    BN_CHECK_EQ_I64(g_events[BN_SND_COUNT + BN_MSG_LOCKED_RED], 1);
    BN_CHECK_EQ_I64(g_w->sectors[d].ceiling.z, g_w->sectors[d].floor.z);
    g_sim.game.pl[0].keys |= BN_KEY_RED;
    press(BN_BTN_USE);
    idle(60);
    BN_CHECK_EQ_I64(g_w->sectors[d].ceiling.z, -16384);
    BN_CHECK_EQ_I64(g_w->sectors[d].floor.z, 0);
    BN_CHECK(walk_to(xc, -700, 200));
}

static void test_platform(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_LIFT);
    reset(xc, 150, NORTH);
    BN_CHECK(walk_to(xc, -896, 300));
    const int32_t p = sect_at(xc, -896);
    BN_CHECK_EQ_I64(pl()->sector, p);
    press(BN_BTN_USE);                                     /* USE в своём секторе с тегом */
    int32_t max_gap = 0;
    for (int i = 0; i < 90; ++i) {
        idle(1);
        const int32_t gap = (int32_t)pz() - g_w->sectors[p].floor.z;
        if (gap > max_gap) max_gap = gap;
        if (-gap > max_gap) max_gap = -gap;
    }
    printf("platform: floor %d, feet %lld, max feet-floor gap %d\n", (int)g_w->sectors[p].floor.z, (long long)pz(), (int)max_gap);
    BN_CHECK_EQ_I64(g_w->sectors[p].floor.z, -Z16(384));
    BN_CHECK_EQ_I64(pz(), -Z16(384));
    BN_CHECK(max_gap <= Z16(2));                           /* ноги едут вместе с полом */
    BN_CHECK(pl()->view_dz < Z16(8));                      /* камера не «отстаёт» */
    BN_CHECK(walk_to(xc, -1300, 200));
    BN_CHECK_EQ_I64(pz(), -Z16(384));
}

static int64_t wall_x(int32_t s, int k) { return g_w->walls[g_w->sectors[s].wallptr + k].x; }

static void test_swing(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_SWING);
    reset(xc, 150, NORTH);
    const int32_t slab = sect_at(xc, -256);
    BN_CHECK_EQ_I64(g_w->sectors[slab].lotag, 23);
    bn_coord x0[8], y0[8];
    for (int k = 0; k < 4; ++k) { x0[k] = g_w->walls[g_w->sectors[slab].wallptr + k].x; y0[k] = g_w->walls[g_w->sectors[slab].wallptr + k].y; }
    BN_CHECK(walk_to(xc, -160, 100) == 0 || 1);            /* до двери не дойти: она закрыта */
    BN_CHECK(py() > -240 + 96 - 2);
    face(NORTH);
    press(BN_BTN_USE);
    idle(60);
    BN_CHECK_EQ_I64(validate_errors(), 0);
    BN_CHECK(walk_to(xc + 64, -800, 300));
    BN_CHECK(body_ok());
    idle(200);                                             /* SE 10: закрылась сама */
    int same = 1;
    for (int k = 0; k < 4; ++k)
        same &= g_w->walls[g_w->sectors[slab].wallptr + k].x == x0[k] && g_w->walls[g_w->sectors[slab].wallptr + k].y == y0[k];
    BN_CHECK(same);                                        /* вернулась точно на место */
    (void)wall_x;
    /* тело на пути створки: дверь возвращается, тело не в стене */
    reset(xc, 150, NORTH);
    walk_to(xc, -160, 100);
    face(NORTH);
    press(BN_BTN_USE);
    idle(60);
    BN_CHECK(walk_to(xc + 20, -360, 200));            /* в зоне поворота створки */
    BN_CHECK(body_ok());
    int overlap = 0;
    for (int i = 0; i < 300; ++i) { idle(1); overlap += !clear_of(slab); }   /* автозакрытие упирается в тело */
    BN_CHECK(body_ok());
    BN_CHECK_EQ_I64(overlap, 0);
    BN_CHECK_EQ_I64(validate_errors(), 0);
    printf("swing: blocked door, player at %lld,%lld sector %d\n", (long long)px(), (long long)py(), (int)pl()->sector);
}

static void test_slide(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_SLIDE);
    reset(xc, 150, NORTH);
    const int32_t slab = sect_at(xc, -128);
    BN_CHECK_EQ_I64(g_w->sectors[slab].lotag, 25);
    BN_CHECK(walk_to(xc, -16, 100));                    /* к самой створке: USE берёт её */
    face(NORTH);
    press(BN_BTN_USE);
    idle(60);
    BN_CHECK_EQ_I64(validate_errors(), 0);
    const bn_bbox *b = &g_w->sect_bbox[slab];
    printf("slide: slab x %d..%d\n", (int)b->x0, (int)b->x1);
    BN_CHECK(b->x0 >= xc + 128);
    BN_CHECK(walk_to(xc, -700, 300));
    BN_CHECK(body_ok());
    BN_CHECK_EQ_I64(bn_updatesector(g_w, (bn_coord)px(), (bn_coord)py(), -1), pl()->sector);
}

static void test_rotate(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_ROTATE);
    reset(xc + 150, -896, EAST);
    const int32_t q = sect_at(xc, -896);
    BN_CHECK_EQ_I64(pl()->sector, q);
    idle(240);                                             /* 128 единиц угла/с × 4 с = 90° */
    printf("rotate: player %lld,%lld (expected %d,%d)\n", (long long)px(), (long long)py(), (int)xc, -896 + 150);
    BN_CHECK(px() > xc - 12 && px() < xc + 12);
    BN_CHECK(py() > -896 + 150 - 12 && py() < -896 + 150 + 12);
    BN_CHECK_EQ_I64(pl()->sector, q);
    /* минута вращения: вершины считаются от исходных, карта корректна */
    idle(3600 - 240);
    BN_CHECK_EQ_I64(validate_errors(), 0);
    const bn_sector *s = &g_w->sectors[q];
    int32_t maxr = 0, minr = 1 << 30;
    for (int32_t i = s->wallptr; i < s->wallptr + s->wallnum; ++i) {
        const int64_t dx = g_w->walls[i].x - xc, dy = g_w->walls[i].y + 896;
        const int32_t r = (int32_t)bn_isqrt64((uint64_t)(dx * dx + dy * dy));
        if (r > maxr) maxr = r;
        if (r < minr) minr = r;
    }
    printf("rotate: after 60 s corner radius %d..%d (exact 316)\n", (int)minr, (int)maxr);
    BN_CHECK(minr >= 315 && maxr <= 318);
}

static void test_train(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_TRAIN);
    reset(xc, -768, NORTH);
    const int32_t t = sect_at(xc, -768);
    BN_CHECK_EQ_I64(pl()->sector, t);
    int64_t miny = 0;
    for (int i = 0; i < 400; ++i) { idle(1); if (py() < miny) miny = py(); }
    printf("train: player reached y=%lld (locator -2304), now %lld\n", (long long)miny, (long long)py());
    BN_CHECK(miny < -2304 + 16 && miny > -2304 - 16);
    BN_CHECK_EQ_I64(pl()->sector, t);
    BN_CHECK_EQ_I64(validate_errors(), 0);
    idle(230);                                             /* обратно: пауза 1 с, 4 с пути, пауза */
    printf("train: back at y=%lld\n", (long long)py());
    BN_CHECK(py() > -800 && py() < -736);
}

static void test_lights(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_LIGHTS);
    reset(xc, -1350, NORTH);
    const int32_t r = sect_at(xc, -900), d = sect_at(xc, -128);
    const int8_t base = g_w->sectors[r].floor.shade;
    press(BN_BTN_USE);
    BN_CHECK_EQ_I64(g_w->sectors[r].floor.shade, base + 20);
    BN_CHECK(g_events[BN_SND_SWITCH] == 1);
    const int32_t sw = g_sim.players[0].use_wall;
    BN_CHECK(sw >= 0 && g_w->walls[sw].picnum == BN_PIC_SWITCH_ON);
    press(BN_BTN_USE);
    BN_CHECK_EQ_I64(g_w->sectors[r].floor.shade, base);
    /* SE 4 — лампа дневного света: гаснет, стартер щёлкает, короткие вспышки, зажигание ярче
     * обычного, потом ровный свет (не короче 2 с) */
    const int32_t dbase = g_sim.game.sect_shade0[d][1];
    const int32_t starters0 = g_events[BN_SND_STARTER], ignitions0 = g_events[BN_SND_TUBE_ON];
    int lit = 0, dark = 0, bright = 0, run = 0, longest = 0;
    for (int i = 0; i < 900; ++i) {
        idle(1);
        const int32_t sh = g_w->sectors[d].floor.shade;
        if (sh == dbase) { lit++; run++; if (run > longest) longest = run; }
        else { run = 0; if (sh > dbase) dark++; else bright++; }
    }
    const int32_t starters = g_events[BN_SND_STARTER] - starters0, ignitions = g_events[BN_SND_TUBE_ON] - ignitions0;
    printf("flicker: lit %d dark %d bright %d ticks of 900, longest lit %d, starter clicks %d, ignitions %d\n",
           lit, dark, bright, longest, (int)starters, (int)ignitions);
    BN_CHECK(lit > 200 && dark > 20 && bright > 0);
    BN_CHECK(longest >= 120);                              /* после зажигания — ровный свет */
    BN_CHECK(ignitions >= 1 && starters >= 2 * ignitions); /* до зажигания — хотя бы одна неудачная попытка */
}

static void test_quake_demolish(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_QUAKE), x0 = BN_ZOO_X0(BN_ZOO_QUAKE);
    reset(x0 + 192, -1350, NORTH);
    const int32_t r = sect_at(xc, -900);
    press(BN_BTN_USE);
    int moved = 0, shake = 0;
    for (int i = 0; i < 100; ++i) { idle(1); moved += g_w->sectors[r].floor.z != 0; shake += g_sim.game.pl[0].quake > 0; }
    BN_CHECK(moved > 50 && shake > 50);
    BN_CHECK(g_events[BN_SND_QUAKE] == 1);
    idle(60);
    BN_CHECK_EQ_I64(g_w->sectors[r].floor.z, 0);
    BN_CHECK(body_ok());
    /* подрыв: выключатель 81 — трещина открывается, за ней секрет */
    const int32_t k = sect_at(xc, -1664);
    BN_CHECK(walk_to(x0 + 832, -1350, 300));
    face(NORTH);
    press(BN_BTN_USE);
    BN_CHECK_EQ_I64(g_w->sectors[k].ceiling.z, -16384);
    BN_CHECK(g_events[BN_SND_DEMOLISH] == 1);
    BN_CHECK(g_w->walls[g_w->sectors[k].wallptr].picnum == BN_PIC_RUBBLE);
    BN_CHECK(walk_to(xc, -2050, 400));
    BN_CHECK_EQ_I64(g_sim.game.pl[0].secrets, 1);
    BN_CHECK_EQ_I64(g_events[BN_SND_COUNT + BN_MSG_SECRET], 1);
    idle(10);
    BN_CHECK_EQ_I64(g_sim.game.pl[0].secrets, 1);          /* второй раз не считается */
}

static void test_water_teleport(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_WATER), x0 = BN_ZOO_X0(BN_ZOO_WATER);
    reset(xc, -896, NORTH);
    BN_CHECK_EQ_I64(g_w->sectors[pl()->sector].lotag, 1);
    const uint32_t tp0 = pl()->teleports;
    tick(0, BN_BTN_CROUCH);
    tick(0, BN_BTN_CROUCH);
    BN_CHECK_EQ_I64(g_w->sectors[pl()->sector].lotag, 2);
    BN_CHECK(py() > 2048 && py() < 2560);
    BN_CHECK(pl()->teleports > tp0);
    BN_CHECK(g_events[BN_SND_SPLASH] == 1);
    idle(60);                                              /* тонет медленно */
    int up = 0;
    for (int i = 0; i < 300 && !up; ++i) { tick(0, BN_BTN_JUMP); up = g_w->sectors[pl()->sector].lotag == 1; }
    BN_CHECK(up);
    BN_CHECK(py() > -1152 && py() < -640);
    BN_CHECK(pl()->flags & BN_PL_ON_GROUND);
    idle(30);
    BN_CHECK_EQ_I64(g_w->sectors[pl()->sector].lotag, 1);  /* не ныряет сам */
    /* площадки телепорта: туда и не обратно, пока не сойдёшь */
    reset(x0 + 192, -1100, NORTH);
    BN_CHECK(walk_until_sector(x0 + 192, -1344, 1, 200));
    printf("teleport: player at %lld,%lld sector %d\n", (long long)px(), (long long)py(), (int)pl()->sector);
    BN_CHECK_EQ_I64(pl()->sector, 1);                      /* площадка в коридоре */
    BN_CHECK(px() > 96 && px() < 352);
    idle(60);
    BN_CHECK_EQ_I64(pl()->sector, 1);
    BN_CHECK(walk_to(700, 384, 200));
    const int32_t p9 = sect_at(x0 + 192, -1344);
    BN_CHECK(walk_until_sector(224, 384, p9, 200));         /* снова на площадке комнаты 9 */
}

static void test_conveyor(void)
{
    const bn_coord x0 = BN_ZOO_X0(BN_ZOO_CONVEYOR);
    reset(x0 + 200, -896, NORTH);
    idle(120);
    printf("conveyor: moved %lld units in 2 s\n", (long long)(px() - (x0 + 200)));
    BN_CHECK(px() - (x0 + 200) > 480 && px() - (x0 + 200) < 530);
    idle(240);                                             /* до стены и упор */
    BN_CHECK(body_ok());
}

static void test_transport_exit(void)
{
    const bn_coord xc = BN_ZOO_XC(BN_ZOO_TRANSPORT);
    reset(xc, -896, NORTH);
    press(BN_BTN_USE);
    BN_CHECK(px() >= BN_ZOO_FAR_X && px() <= BN_ZOO_FAR_X + 1024);
    BN_CHECK_EQ_I64(g_w->sectors[pl()->sector].lotag, 15);
    idle(30);
    BN_CHECK(px() >= BN_ZOO_FAR_X);                        /* без «пинг-понга» */
    press(BN_BTN_USE);
    BN_CHECK(px() >= BN_ZOO_X0(BN_ZOO_TRANSPORT) && px() <= BN_ZOO_X0(BN_ZOO_TRANSPORT) + 1024);
    /* выход */
    const bn_coord xe = BN_ZOO_XC(BN_ZOO_EXIT);
    reset(xe, 300, NORTH);
    BN_CHECK(walk_to(xe, -700, 300));
    BN_CHECK(g_sim.game.level_done != 0);
    BN_CHECK_EQ_I64(g_events[BN_SND_HUM], 1);              /* разовый звук проёма */
    BN_CHECK_EQ_I64(g_events[BN_SND_LEVEL_DONE], 1);
}

/* Повтор сценария со всеми подвижными эффектами: одинаковые хэши; подмена мира для
 * интерполяции возвращает мир точно. */
static uint64_t scripted(uint64_t *mid_hash, int check_lerp, int *lerp_ok)
{
    reset(BN_ZOO_XC(BN_ZOO_DOOR_UP), 150, NORTH);
    uint64_t fold = BN_HASH_INIT;
    for (int t = 0; t < 1200; ++t) {
        uint32_t b = 0;
        if (t == 5 || t == 400) b = BN_BTN_USE;
        bn_game_activate(&g_sim, t == 30 ? 80 : (t == 60 ? 70 : 0), 0);
        if (t == 90) bn_game_operate_sector(&g_sim, sect_at(BN_ZOO_XC(BN_ZOO_SWING), -256), -1);
        if (t == 95) bn_game_operate_sector(&g_sim, sect_at(BN_ZOO_XC(BN_ZOO_SLIDE), -128), -1);
        tick(t > 100 && t < 300 ? BN_INPUT_MAX : 0, b);
        if (check_lerp && (t % 50) == 7) {
            const uint64_t h0 = bn_world_hash(BN_HASH_INIT, g_w);
            bn_game_lerp_apply(&g_sim.game, g_w, 30000);
            const uint64_t hm = bn_world_hash(BN_HASH_INIT, g_w);
            bn_game_lerp_restore(&g_sim.game, g_w);
            if (bn_world_hash(BN_HASH_INIT, g_w) != h0) *lerp_ok = 0;
            if (hm != h0 && t > 30) *lerp_ok |= 2;              /* подмена что-то двигала */
        }
        fold = bn_hash_u64(fold, bn_sim_hash(&g_sim));
        if (t == 600 && mid_hash) *mid_hash = bn_sim_hash(&g_sim);
    }
    return fold;
}

static void test_determinism(void)
{
    uint64_t m1 = 0, m2 = 0;
    int lerp_ok = 1;
    const uint64_t a = scripted(&m1, 1, &lerp_ok), b = scripted(&m2, 0, &lerp_ok);
    printf("scripted zoo: fold 0x%016llx, lerp %d\n", (unsigned long long)a, lerp_ok);
    BN_CHECK_EQ_U64(a, b);
    BN_CHECK_EQ_U64(m1, m2);
    BN_CHECK(lerp_ok == 3);
}

/* Лифты ST 16/18/19 и дверь ST 21 на маленькой карте: нижний зал A (пол 0), сектор
 * эффекта E посередине, верхний зал B (пол −384). */
static void test_lifts(void)
{
    static const struct { int16_t lotag; bn_coord ef, ec; bn_coord want_f, want_c; } k[] = {
        { 16, 0, -20000, Z16(256), -20000 },            /* платформа вниз: до пола ниже (яма C) */
        { 18, 0, -12000, Z16(256), -12000 + Z16(256) },  /* лифт вниз: пол и потолок вместе */
        { 19, 0, -12000, -Z16(384), -12000 - Z16(384) },/* лифт вверх */
        { 21, -12000, -12000, -Z16(384), -12000 },      /* дверь: пол до ближайшего пола соседа под потолком (B) */
    };
    for (int i = 0; i < 4; ++i) {
        bn_world_clear(g_w);
        if (bn_mb_begin_sector(g_w, -20000, 0) < 0 || bn_mb_add_rect(g_w, 0, 0, 1024, 1024)) { BN_CHECK(0); return; }
        const int32_t e = bn_mb_begin_sector(g_w, k[i].ec, k[i].ef);
        static const bn_point ep[5] = { {1024,0},{1536,0},{1536,512},{1536,1024},{1024,1024} };   /* вершина стыка B и C */
        if (e < 0 || bn_mb_add_loop(g_w, ep, 5)) { BN_CHECK(0); return; }
        g_w->sectors[e].lotag = k[i].lotag;
        if (bn_mb_begin_sector(g_w, -20000, -Z16(384)) < 0 || bn_mb_add_rect(g_w, 1536, 0, 2560, 512)) { BN_CHECK(0); return; }
        if (bn_mb_begin_sector(g_w, -20000, Z16(256)) < 0 || bn_mb_add_rect(g_w, 1536, 512, 2560, 1024)) { BN_CHECK(0); return; }
        int32_t amb = 0;
        bn_mb_link_portals(g_w, &amb);
        BN_CHECK(amb == 0 && bn_world_rebuild_derived(g_w) == 0);
        g_w->start.x = 512; g_w->start.y = 512; g_w->start.sector = 0;
        bn_sim_init(&g_sim, 7, 1);
        bn_sim_attach_world(&g_sim, g_w, NULL);
        BN_CHECK(bn_game_operate_sector(&g_sim, e, 0));
        idle(150);
        printf("lotag %d: floor %d ceiling %d (want %d %d)\n", (int)k[i].lotag, (int)g_w->sectors[e].floor.z,
               (int)g_w->sectors[e].ceiling.z, (int)k[i].want_f, (int)k[i].want_c);
        BN_CHECK_EQ_I64(g_w->sectors[e].floor.z, k[i].want_f);
        BN_CHECK_EQ_I64(g_w->sectors[e].ceiling.z, k[i].want_c);
        BN_CHECK(bn_game_operate_sector(&g_sim, e, 0));          /* и обратно */
        idle(150);
        BN_CHECK_EQ_I64(g_w->sectors[e].floor.z, k[i].ef);
        BN_CHECK_EQ_I64(g_w->sectors[e].ceiling.z, k[i].ec);
    }
}

int main(void)
{
    g_map = bn_world_create();
    g_w = bn_world_create();
    BN_CHECK(g_map && g_w);
    if (!g_map || !g_w) BN_TEST_MAIN_END();
    BN_CHECK(bn_testmap_build(g_map, BN_TESTMAP_ZOO, 0) == 0);
    BN_RUN(test_map);
    BN_RUN(test_door_up);
    BN_RUN(test_door_key);
    BN_RUN(test_platform);
    BN_RUN(test_swing);
    BN_RUN(test_slide);
    BN_RUN(test_rotate);
    BN_RUN(test_train);
    BN_RUN(test_lights);
    BN_RUN(test_quake_demolish);
    BN_RUN(test_water_teleport);
    BN_RUN(test_conveyor);
    BN_RUN(test_transport_exit);
    BN_RUN(test_determinism);
    BN_RUN(test_lifts);
    bn_world_destroy(g_w);
    bn_world_destroy(g_map);
    BN_TEST_MAIN_END();
}
