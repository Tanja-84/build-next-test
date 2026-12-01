/*
 * test_game.c — бой M5: предметы, три оружия, сон и пробуждение врагов, атаки, смерть и
 * перезапуск, взрывы (бочки, фонарь SE 3, подрыв SE 13), детерминизм боя, враги не уходят в
 * стены и за пределы карты.
 *
 * Арена: зал A 4096 × 4096 с колонной-островом, за южной стеной — комната B (проём 256).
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
#include "world/bn_pics.h"
#include "world/bn_testmaps.h"

#define Z16(u) ((u) * 16)
/* Эталон: 2 минуты боя бота на арене. Одинаков на native (gcc, clang) и wasm — ловит
 * платформенные расхождения (например, порядок вычисления аргументов с ГПСЧ). */
#define BN_BATTLE_FNV UINT64_C(0x0eca3f9b0b89c86a)

static bn_world *g_map, *g_w;
static bn_sim_state g_sim;
static int32_t g_snd[BN_SND_COUNT], g_msg[BN_MSG_COUNT];

static bn_player *pl(void) { return &g_sim.players[0]; }
static bn_pgame *pg(void) { return &g_sim.game.pl[0]; }
static int64_t px(void) { return pl()->x_q8 >> 8; }
static int64_t py(void) { return pl()->y_q8 >> 8; }

static int add_spr(bn_world *w, int32_t pic, bn_coord x, bn_coord y, uint16_t cstat, int32_t ang_build)
{
    const int32_t s = bn_updatesector(w, x, y, -1);
    if (s < 0) return -1;
    const int32_t i = bn_sprite_insert(w, s, 0);
    if (i < 0) return -1;
    bn_sprite *sp = &w->sprites[i];
    sp->x = x; sp->y = y; sp->z = w->sectors[s].floor.z;
    sp->picnum = pic;
    sp->cstat = cstat;
    sp->xrepeat = sp->yrepeat = 32;
    sp->clipdist = 16;
    sp->ang = bn_angle_from_build(ang_build);
    return i;
}

static int build_arena(bn_world *w)
{
    bn_world_clear(w);
    static const bn_point a[] = { {0,0},{4096,0},{4096,4096},{2176,4096},{1920,4096},{0,4096} };
    static const bn_point b[] = { {1920,4096},{2176,4096},{2176,4352},{3200,4352},{3200,5376},{0,5376},{0,4352},{1920,4352} };
    if (bn_mb_begin_sector(w, -16384, 0) < 0 || bn_mb_add_loop(w, a, 6) || bn_mb_add_rect(w, 1800, 1800, 2296, 2296)) return -1;
    if (bn_mb_begin_sector(w, -16384, 0) < 0 || bn_mb_add_loop(w, b, 8)) return -1;
    int32_t amb = 0;
    bn_mb_link_portals(w, &amb);
    if (amb || bn_world_rebuild_derived(w)) return -1;
    w->start.x = 512; w->start.y = 512; w->start.sector = 0; w->start.ang = 0;
    return 0;
}

static void reset_map(void) { BN_CHECK(bn_world_copy(g_w, g_map) == 0); }

static void start(bn_coord x, bn_coord y, int32_t ang_build)
{
    bn_sim_init(&g_sim, 11, 1);
    bn_sim_attach_world(&g_sim, g_w, NULL);
    bn_player_spawn(pl(), g_w, &g_sim.tuning, x, y, -1, bn_angle_from_build(ang_build));
    memset(g_snd, 0, sizeof g_snd);
    memset(g_msg, 0, sizeof g_msg);
}

static void tick(int16_t fvel, uint32_t buttons)
{
    bn_input in[BN_MAX_PLAYERS];
    memset(in, 0, sizeof in);
    in[0].fvel = fvel;
    in[0].ang = (uint16_t)(pl()->ang >> 16);
    in[0].buttons = buttons;
    bn_sim_tick(&g_sim, in);
    for (int32_t i = 0; i < g_sim.game.nevents; ++i) {
        const bn_event *e = &g_sim.game.events[i];
        if (e->type == BN_EV_SOUND && e->id < BN_SND_COUNT) g_snd[e->id]++;
        if (e->type == BN_EV_MESSAGE && e->id < BN_MSG_COUNT) g_msg[e->id]++;
    }
}
static void idle(int32_t n) { for (int32_t i = 0; i < n; ++i) tick(0, 0); }
static void face_point(int32_t x, int32_t y) { pl()->ang = bn_atan2((int64_t)y - py(), (int64_t)x - px()); }
static void shoot(int32_t n) { for (int32_t i = 0; i < n; ++i) tick(0, BN_BTN_FIRE); tick(0, 0); }

static const bn_actor *actor_of(int32_t sprite)
{
    const int32_t a = g_sim.game.actor_of[sprite];
    return a >= 0 ? &g_sim.game.actors[a] : NULL;
}

/* Все враги в своих секторах и не в глухих стенах. */
static int enemies_ok(void)
{
    const bn_game *g = &g_sim.game;
    for (int32_t i = 0; i < g->nactors_hi; ++i) {
        const bn_actor *a = &g->actors[i];
        if (!bn_game_is_enemy(a) || a->state == 4) continue;
        const bn_sprite *sp = &g_w->sprites[a->sprite];
        if (!bn_inside(g_w, sp->x, sp->y, sp->sectnum)) { printf("enemy %d outside sector\n", (int)a->sprite); return 0; }
        const bn_sector *s = &g_w->sectors[sp->sectnum];
        const int64_t lim = bn_shl64(sp->clipdist * 4 - 2, 8);
        for (int32_t k = s->wallptr; k < s->wallptr + s->wallnum; ++k)
            if (g_w->walls[k].nextsector < 0 && bn_clip_dist2_to_wall(g_w, k, a->x_q8, a->y_q8) < lim * lim) {
                printf("enemy %d in wall at %d,%d\n", (int)a->sprite, (int)sp->x, (int)sp->y);
                return 0;
            }
    }
    return 1;
}

static void test_items(void)
{
    reset_map();
    add_spr(g_w, BN_PIC_HEALTH, 1000, 512, 0, 0);
    add_spr(g_w, BN_PIC_ARMOR, 1300, 512, 0, 0);
    add_spr(g_w, BN_PIC_WEAPON_LAUNCHER, 1600, 512, 0, 0);
    add_spr(g_w, BN_PIC_KEY_RED, 1900, 512, 0, 0);
    add_spr(g_w, BN_PIC_AMMO_PISTOL, 2200, 512, 0, 0);
    start(512, 512, 0);
    BN_CHECK_EQ_I64(pg()->health, 100);
    for (int i = 0; i < 160; ++i) tick(BN_INPUT_MAX, 0);
    printf("items: x=%lld health %d armor %d weapons %u ammo %d/%d keys %u\n", (long long)px(), (int)pg()->health,
           (int)pg()->armor, pg()->weapons, (int)pg()->ammo[0], (int)pg()->ammo[1], pg()->keys);
    BN_CHECK_EQ_I64(g_w->head_stat[BN_STAT_ITEM] >= 0, 1);     /* аптечку не взял: здоровье полное */
    BN_CHECK_EQ_I64(pg()->armor, 50);
    BN_CHECK(pg()->weapons & (1u << BN_WPN_LAUNCHER));
    BN_CHECK_EQ_I64(pg()->weapon, BN_WPN_LAUNCHER);             /* новое оружие — в руки */
    BN_CHECK_EQ_I64(pg()->ammo[BN_WPN_LAUNCHER], 6);
    BN_CHECK(pg()->keys & BN_KEY_RED);
    BN_CHECK_EQ_I64(pg()->ammo[BN_WPN_PISTOL], 68);
    BN_CHECK(g_msg[BN_MSG_KEY_RED] == 1 && g_snd[BN_SND_PICKUP_WEAPON] == 1);
    /* ранен — аптечка берётся */
    pg()->health = 60;
    for (int i = 0; i < 160; ++i) { pl()->ang = bn_angle_from_build(1024); tick(BN_INPUT_MAX, 0); }
    BN_CHECK_EQ_I64(pg()->health, 85);
}

static void test_pistol_and_wake(void)
{
    reset_map();
    const int32_t t = add_spr(g_w, BN_PIC_TROOPER_WALK_A, 2048, 1024, 0, 1024);     /* видит игрока */
    const int32_t hidden = add_spr(g_w, BN_PIC_TROOPER_WALK_A, 600, 4900, 0, 0);    /* за стеной, в B */
    start(512, 1024, 0);
    BN_CHECK_EQ_I64(g_sim.game.kills_total, 2);
    BN_CHECK_EQ_I64(g_w->sprites[t].statnum, BN_STAT_SLEEP);
    idle(16);
    BN_CHECK_EQ_I64(g_w->sprites[t].statnum, BN_STAT_ACTOR);     /* увидел — проснулся */
    BN_CHECK(g_snd[BN_SND_TROOPER_ALERT] >= 1);
    BN_CHECK_EQ_I64(g_w->sprites[hidden].statnum, BN_STAT_SLEEP);
    /* выстрелы: автоприцел по высоте, враг гибнет, труп, счётчик */
    int shots = 0;
    while (actor_of(t) && actor_of(t)->state != 4 && shots < 20) { face_point(g_w->sprites[t].x, g_w->sprites[t].y); shoot(18); shots++; }
    printf("pistol: trooper died after %d shots, player health %d\n", shots, (int)pg()->health);
    BN_CHECK(shots >= 2 && shots <= 6);
    idle(40);
    BN_CHECK(actor_of(t) && actor_of(t)->kind == 12);           /* труп */
    BN_CHECK_EQ_I64(g_w->sprites[t].cstat & (BN_SPR_BLOCK | BN_SPR_HITSCAN), 0);
    BN_CHECK_EQ_I64(pg()->kills, 1);
    /* шум выстрела будит врага за стеной (ближе 3072) */
    start(900, 3900, 512);
    BN_CHECK_EQ_I64(g_w->sprites[hidden].statnum, BN_STAT_SLEEP);
    idle(30);
    BN_CHECK_EQ_I64(g_w->sprites[hidden].statnum, BN_STAT_SLEEP);   /* не видит */
    shoot(2);
    BN_CHECK_EQ_I64(g_w->sprites[hidden].statnum, BN_STAT_ACTOR);
}

static void test_enemy_attacks(void)
{
    reset_map();
    add_spr(g_w, BN_PIC_TROOPER_WALK_A, 3000, 1024, 0, 1024);
    add_spr(g_w, BN_PIC_DRONE, 3000, 400, 0, 1024);
    start(512, 1024, 0);
    int32_t min_hp = 100, plasma = 0, worst_wall = 1;
    for (int i = 0; i < 600; ++i) {
        idle(1);
        if (pg()->health < min_hp) min_hp = pg()->health;
        plasma += g_snd[BN_SND_DRONE_SHOT];
        g_snd[BN_SND_DRONE_SHOT] = 0;
        if (!enemies_ok()) worst_wall = 0;
    }
    printf("attacks: player health %d after 10 s, trooper shots %d, drone shots %d\n", (int)pg()->health,
           (int)g_snd[BN_SND_TROOPER_SHOT], (int)plasma);
    BN_CHECK(g_snd[BN_SND_TROOPER_SHOT] >= 3);
    BN_CHECK(plasma >= 2);
    BN_CHECK(pg()->health < 100);
    BN_CHECK(worst_wall);
}

static void test_death_restart(void)
{
    reset_map();
    add_spr(g_w, BN_PIC_TROOPER_WALK_A, 1500, 1024, 0, 1024);
    start(512, 1024, 0);
    pg()->health = 6;
    int i = 0;
    while (!pg()->dead && i++ < 1800) idle(1);
    BN_CHECK(pg()->dead);
    BN_CHECK_EQ_I64(g_msg[BN_MSG_DIED], 1);
    const int32_t body = pl()->body;
    BN_CHECK_EQ_I64(g_w->sprites[body].cstat & BN_SPR_HITSCAN, 0);
    tick(0, BN_BTN_USE);
    BN_CHECK_EQ_I64(g_sim.game.restart, 0);                     /* не сразу */
    idle(70);
    tick(0, BN_BTN_USE);
    BN_CHECK_EQ_I64(g_sim.game.restart, 1);
    BN_CHECK(pl()->eye < g_sim.tuning.stand_eye);                 /* камера у пола */
}

static void test_explosives(void)
{
    reset_map();
    const int32_t t = add_spr(g_w, BN_PIC_TROOPER_WALK_A, 2900, 700, 0, 1024);
    const int32_t b1 = add_spr(g_w, BN_PIC_BARREL, 2700, 1100, BN_SPR_HITSCAN, 0);
    const int32_t b2 = add_spr(g_w, BN_PIC_BARREL, 3100, 1100, BN_SPR_HITSCAN, 0);
    start(512, 1100, 0);
    face_point(2700, 1100);
    shoot(30);                                                    /* пистолетом в бочку */
    idle(20);
    printf("barrels: b1 %d b2 %d trooper state %d explosions %d\n", (int)g_w->sprites[b1].statnum, (int)g_w->sprites[b2].statnum,
           actor_of(t) ? actor_of(t)->state : -1, (int)g_snd[BN_SND_EXPLOSION]);
    BN_CHECK(g_snd[BN_SND_EXPLOSION] >= 2);                       /* цепочка: вторая бочка тоже */
    BN_CHECK(!actor_of(t) || actor_of(t)->state == 4 || actor_of(t)->kind == 12);
    /* ракета: прямо в стену рядом — ранит и самого стрелка */
    reset_map();
    start(3900, 2048, 0);
    pg()->weapons |= 1u << BN_WPN_LAUNCHER;
    pg()->ammo[BN_WPN_LAUNCHER] = 5;
    tick(0, BN_BTN_WEAPON2);
    idle(15);
    shoot(1);
    idle(10);
    printf("rocket at point blank: health %d\n", (int)pg()->health);
    BN_CHECK(pg()->health < 100 && pg()->health > 0);
    /* граната: летит, отскакивает, взрывается по таймеру */
    reset_map();
    const int32_t t2 = add_spr(g_w, BN_PIC_TROOPER_WALK_A, 1400, 1024, 0, 1024);
    start(512, 1024, 0);
    pg()->weapons |= 1u << BN_WPN_GRENADE;
    pg()->ammo[BN_WPN_GRENADE] = 3;
    tick(0, BN_BTN_WEAPON3);
    idle(15);
    face_point(1400, 1024);
    shoot(1);
    int bounces = 0, boom = 0;
    for (int i = 0; i < 150 && !boom; ++i) { idle(1); bounces += g_snd[BN_SND_BOUNCE]; g_snd[BN_SND_BOUNCE] = 0; boom = g_snd[BN_SND_EXPLOSION]; }
    printf("grenade: %d bounces, exploded %d, trooper state %d\n", bounces, boom, actor_of(t2) ? actor_of(t2)->state : -1);
    BN_CHECK(boom == 1);
    BN_CHECK(bounces >= 1);
}

static void test_zoo_lamp_and_demolish(void)
{
    bn_world_copy(g_w, g_map);
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_ZOO, 0) == 0);
    const bn_coord xq = BN_ZOO_XC(BN_ZOO_QUAKE), x0 = BN_ZOO_X0(BN_ZOO_QUAKE);
    start(x0 + 400, -1100, 0);
    const int32_t r = bn_updatesector(g_w, xq, -900, -1);
    const int8_t base = g_w->sectors[r].floor.shade;
    face_point(x0 + 128, -1408);
    pl()->horiz = 0;
    shoot(3);
    printf("lamp: shade %d -> %d, glass %d\n", (int)base, (int)g_w->sectors[r].floor.shade, (int)g_snd[BN_SND_GLASS]);
    BN_CHECK_EQ_I64(g_snd[BN_SND_GLASS], 1);
    BN_CHECK_EQ_I64(g_w->sectors[r].floor.shade, base + 18);
    /* ракета в трещину — подрыв без выключателя */
    pg()->weapons |= 1u << BN_WPN_LAUNCHER;
    pg()->ammo[BN_WPN_LAUNCHER] = 2;
    tick(0, BN_BTN_WEAPON2);
    idle(15);
    pl()->x_q8 = bn_shl64(xq, 8);
    pl()->y_q8 = bn_shl64(-1100, 8);
    face_point(xq, -1700);
    shoot(1);
    idle(30);
    const int32_t k = bn_updatesector(g_w, xq, -1664, -1);
    BN_CHECK_EQ_I64(g_w->sectors[k].ceiling.z, -16384);
    BN_CHECK(g_snd[BN_SND_DEMOLISH] == 1);
    bn_world_clear(g_w);
}

/* Бой с ботом-стрелком: 2 минуты, враги и снаряды; повтор даёт тот же хэш. */
static uint64_t battle(int32_t *kills)
{
    reset_map();
    static const int32_t pos[6][2] = { {3500,600},{3500,3500},{600,3500},{2600,4800},{900,4900},{3800,2000} };
    for (int k = 0; k < 6; ++k) add_spr(g_w, k & 1 ? BN_PIC_DRONE : BN_PIC_TROOPER_WALK_A, pos[k][0], pos[k][1], 0, 1024);
    add_spr(g_w, BN_PIC_WEAPON_LAUNCHER, 900, 900, 0, 0);
    add_spr(g_w, BN_PIC_WEAPON_GRENADES, 1200, 600, 0, 0);
    add_spr(g_w, BN_PIC_MEDKIT, 3000, 3000, 0, 0);
    start(512, 512, 0);
    uint64_t fold = BN_HASH_INIT;
    int ok = 1;
    for (int t = 0; t < 7200; ++t) {
        /* бот: к ближайшему бодрствующему врагу, стрелять, если видно; оружие по кругу */
        int32_t best = -1;
        int64_t bd = 0;
        for (int32_t j = g_w->head_stat[BN_STAT_ACTOR]; j >= 0; j = g_w->next_stat[j]) {
            if (!(g_w->sprites[j].cstat & BN_SPR_HITSCAN)) continue;
            const int64_t dx = g_w->sprites[j].x - px(), dy = g_w->sprites[j].y - py();
            if (best < 0 || dx * dx + dy * dy < bd) { best = j; bd = dx * dx + dy * dy; }
        }
        uint32_t b = (t % 600) == 0 ? BN_BTN_WEAPON_NEXT : 0;
        int16_t f = 0;
        if (best >= 0) { face_point(g_w->sprites[best].x, g_w->sprites[best].y); b |= BN_BTN_FIRE; f = bd > 1500 * 1500 ? BN_INPUT_MAX : 0; }
        else { face_point(2048 + (t / 300 % 2) * 1500, 1024 + (t / 600 % 2) * 2000); f = BN_INPUT_MAX / 2; }
        if (pg()->dead) b = 0;
        tick(f, b);
        fold = bn_hash_u64(fold, bn_sim_hash(&g_sim));
        if ((t & 31) == 0 && !enemies_ok()) ok = 0;
    }
    BN_CHECK(ok);
    *kills = pg()->kills;
    printf("battle: kills %d of %d, health %d, dead %d, overflow %u\n", (int)pg()->kills, (int)g_sim.game.kills_total,
           (int)pg()->health, (int)pg()->dead, g_sim.game.overflow);
    BN_CHECK_EQ_I64(g_sim.game.overflow, 0);
    return fold;
}

static void test_battle_determinism(void)
{
    int32_t k1 = 0, k2 = 0;
    const uint64_t a = battle(&k1), b = battle(&k2);
    printf("battle fold 0x%016llx\n", (unsigned long long)a);
    BN_CHECK_EQ_U64(a, b);
    BN_CHECK(k1 >= 3);
    BN_CHECK_EQ_U64(a, BN_BATTLE_FNV);
}

int main(void)
{
    g_map = bn_world_create();
    g_w = bn_world_create();
    BN_CHECK(g_map && g_w && build_arena(g_map) == 0);
    if (!g_map || !g_w) BN_TEST_MAIN_END();
    static bn_val_report r;
    BN_CHECK_EQ_I64(bn_map_validate(g_map, &r), 0);
    BN_RUN(test_items);
    BN_RUN(test_pistol_and_wake);
    BN_RUN(test_enemy_attacks);
    BN_RUN(test_death_restart);
    BN_RUN(test_explosives);
    BN_RUN(test_battle_determinism);
    BN_RUN(test_zoo_lamp_and_demolish);
    bn_world_destroy(g_w);
    bn_world_destroy(g_map);
    BN_TEST_MAIN_END();
}
