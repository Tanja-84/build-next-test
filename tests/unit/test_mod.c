/*
 * test_mod.c — сценарии как содержимое (M6, ADR-0008, spec v2 §7 M6):
 *   - новый враг (турель) добавляется отдельным файлом Lua к встроенным сценариям — без
 *     пересборки движка: появляется на карте по тайлу, просыпается, стреляет, гибнет, роняет
 *     аптечку; бой детерминирован, эталон BN_MOD_FNV одинаков на native и wasm;
 *   - ошибки сценариста ловятся при загрузке (с именем файла и строкой) или во время игры
 *     (хук прерывается, игра идёт дальше, ошибки считаются);
 *   - сценарий, который пытается хранить своё состояние, замечает bn_scripts_check;
 *   - настоящий мод mods/strider (сценарий читается с диска, как в игре): шагоход ходит
 *     боком, бьёт очередями, гибнет; эталон BN_STRIDER_FNV одинаков на native и wasm.
 */
#include "bn_test.h"
#include <stdio.h>
#include <string.h>
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "sim/bn_scripts.h"
#include "sim/bn_sim.h"
#include "sim/bn_sounds.h"
#include "world/bn_geom.h"
#include "world/bn_map_builder.h"
#include "world/bn_pics.h"

/* Эталоны: бой с турелью и с шагоходом из мода mods/strider. Меняются только намеренно
 * (запись в DEVLOG); шагоход меняется и при правке mods/strider/strider.lua. */
#define BN_MOD_FNV UINT64_C(0xe6ef1966ebbb491e)
#define BN_STRIDER_FNV UINT64_C(0xa970b2e4b61af0cf)

static bn_world *g_w;
static bn_sim_state g_sim;
static char g_log[512];
static int32_t g_logged;

static void capture(void *ud, const char *msg)
{
    (void)ud;
    if (!g_log[0]) snprintf(g_log, sizeof g_log, "%s", msg);   /* первое сообщение набора */
    g_logged++;
}

/* турель: новый враг одним файлом — описание и «мозг» */
static const char k_turret[] =
    "-- turret.lua: неподвижная турель (тайл «часового»), стреляет плазмой\n"
    "bn.actor {\n"
    "  name = 'turret', pic = bn.pic.SENTRY, health = 40, radius = 96, height = 512 * 16, rep = 40,\n"
    "  frames = { die = bn.pic.DEBRIS, die_count = 2 }, sounds = { die = bn.snd.GLASS },\n"
    "  wake = function(a) a.cooldown = 30; bn.sound(a, bn.snd.DRONE_ALERT) end,\n"
    "  think = function(a)\n"
    "    local p = bn.target(a)\n"
    "    if p < 0 then return end\n"
    "    local x, y, z, eye = bn.player(p)\n"
    "    a.ang = bn.atan2(y - a.y, x - a.x)\n"
    "    if a.cooldown > 0 then a.cooldown = a.cooldown - 1; return end\n"
    "    if not bn.sees(a, p) then return end\n"
    "    local dx, dy = x - a.x, y - a.y\n"
    "    local dist = bn.isqrt(dx * dx + dy * dy) + 1\n"
    "    local v = 4000\n"
    "    bn.projectile(a, bn.proj.PLASMA, bn.muldiv(dx, v, dist), bn.muldiv(dy, v, dist), bn.muldiv(eye - bn.eye(a), v, dist))\n"
    "    a.timer2 = a.timer2 + 1                 -- выстрелов сделано (память — в поле актёра)\n"
    "    a.cooldown = bn.rand(40, 60)\n"
    "  end,\n"
    "  die = function(a) bn.drop(a, bn.pic.MEDKIT) end,\n"
    "}\n";

static bn_scripts *load_with(const char *name, const char *src, int with_builtin, char *err, size_t errlen)
{
    bn_script_src all[16];
    int32_t n = 0;
    if (with_builtin) {
        int32_t nb = 0;
        const bn_script_src *b = bn_scripts_builtin_sources(&nb);
        for (int32_t i = 0; i < nb && n < 15; ++i) all[n++] = b[i];
    }
    all[n].name = name;
    all[n].src = src;
    all[n].len = strlen(src);
    return bn_scripts_load(all, n + 1, err, errlen);
}

static int build_room(bn_world *w)
{
    bn_world_clear(w);
    if (bn_mb_begin_sector(w, -16384, 0) < 0 || bn_mb_add_rect(w, 0, 0, 4096, 4096)) return -1;
    int32_t amb = 0;
    bn_mb_link_portals(w, &amb);
    if (amb || bn_world_rebuild_derived(w)) return -1;
    w->start.x = 800; w->start.y = 2048; w->start.sector = 0; w->start.ang = 0;
    return 0;
}

static int32_t add_spr(int32_t pic, bn_coord x, bn_coord y)
{
    const int32_t i = bn_sprite_insert(g_w, 0, 0);
    if (i < 0) return -1;
    bn_sprite *sp = &g_w->sprites[i];
    sp->x = x; sp->y = y; sp->z = 0;
    sp->picnum = pic;
    sp->xrepeat = sp->yrepeat = 32;
    sp->clipdist = 16;
    return i;
}

static void start(bn_scripts *sc)
{
    BN_CHECK(build_room(g_w) == 0);
    bn_sim_init(&g_sim, 21, 1);
    g_sim.scripts = sc;                 /* набор для этой симуляции (иначе — bn_scripts_active) */
}

static void tick(uint32_t buttons)
{
    bn_input in[BN_MAX_PLAYERS];
    memset(in, 0, sizeof in);
    in[0].ang = (uint16_t)(g_sim.players[0].ang >> 16);
    in[0].buttons = buttons;
    bn_sim_tick(&g_sim, in);
}

static int32_t count_stat(int16_t stat)
{
    int32_t n = 0;
    for (int32_t j = g_w->head_stat[stat]; j >= 0; j = g_w->next_stat[j]) ++n;
    return n;
}

/* ---- новый враг из мода ---- */

static uint64_t turret_fight(bn_scripts *sc, int verbose)
{
    start(sc);
    const int32_t t = add_spr(BN_PIC_SENTRY, 3000, 2048);
    bn_sim_attach_world(&g_sim, g_w, NULL);
    const bn_game *g = &g_sim.game;
    const bn_actor *a = &g->actors[g->actor_of[t]];
    BN_CHECK(bn_game_is_enemy(a));
    BN_CHECK_EQ_I64(g->kills_total, 1);
    BN_CHECK_EQ_I64(g_w->sprites[t].statnum, BN_STAT_SLEEP);
    BN_CHECK_EQ_I64(g_w->sprites[t].clipdist, 96 / 4);          /* размеры — из описания */
    uint64_t fold = BN_HASH_INIT;
    int32_t woke = -1, hurt = -1, dead = -1, items0 = count_stat(BN_STAT_ITEM), projs = 0;
    for (int32_t k = 0; k < 1200 && dead < 0; ++k) {
        /* первые 3 секунды терпим огонь, потом отвечаем из пистолета */
        g_sim.players[0].ang = bn_atan2((int64_t)g_w->sprites[t].y - (g_sim.players[0].y_q8 >> 8),
                                        (int64_t)g_w->sprites[t].x - (g_sim.players[0].x_q8 >> 8));
        tick(k >= 180 ? BN_BTN_FIRE : 0);
        fold = bn_hash_u64(fold, bn_sim_hash(&g_sim));
        if (woke < 0 && a->state != BN_ES_SLEEP) woke = k;
        if (hurt < 0 && g->pl[0].health < 100) hurt = k;
        if (dead < 0 && a->state == BN_ES_DYING) dead = k;
        projs += count_stat(BN_STAT_PROJ) > 0;
    }
    for (int32_t k = 0; k < 60; ++k) { tick(0); fold = bn_hash_u64(fold, bn_sim_hash(&g_sim)); }
    if (verbose)
        printf("turret: woke at %d, player hurt at %d (health %d), shots %d, dead at %d, kills %d, items %d -> %d\n",
               (int)woke, (int)hurt, (int)g->pl[0].health, (int)a->timer2, (int)dead, (int)g->pl[0].kills,
               (int)items0, (int)count_stat(BN_STAT_ITEM));
    BN_CHECK(woke >= 0 && woke < 16);                        /* спящий проверяет раз в 8 тиков */
    BN_CHECK(hurt > 0);
    BN_CHECK(projs > 0);
    BN_CHECK(dead > 180);
    BN_CHECK_EQ_I64(g->pl[0].kills, 1);
    BN_CHECK_EQ_I64(a->kind, 12);                           /* труп (BN_ACT_CORPSE) */
    BN_CHECK_EQ_I64(g_w->sprites[t].picnum, BN_PIC_DEBRIS + 1);
    BN_CHECK_EQ_I64(count_stat(BN_STAT_ITEM), items0 + 1);  /* die: уронила аптечку */
    BN_CHECK_EQ_I64(bn_scripts_check(sc), 0);
    BN_CHECK_EQ_I64(bn_scripts_errors(sc), 0);
    return fold;
}

static void test_new_enemy(void)
{
    char err[384];
    bn_scripts *sc = load_with("turret.lua", k_turret, 1, err, sizeof err);
    if (!sc) printf("  load failed: %s\n", err);
    BN_CHECK(sc != NULL);
    if (!sc) return;
    BN_CHECK_EQ_I64(bn_scripts_enemy_count(sc), 3);         /* пехотинец, дрон + турель */
    BN_CHECK_EQ_I64(bn_scripts_enemy_by_pic(sc, BN_PIC_SENTRY), 2);
    BN_CHECK(strcmp(bn_scripts_enemy(sc, 2)->name, "turret") == 0);
    BN_CHECK_EQ_I64(bn_scripts_weapon_count(sc), 3);
    BN_CHECK(bn_scripts_hash(sc) != bn_scripts_hash(bn_scripts_builtin()));
    const uint64_t a = turret_fight(sc, 1), b = turret_fight(sc, 0);
    printf("turret fight fold 0x%016llx\n", (unsigned long long)a);
    BN_CHECK_EQ_U64(a, b);
    BN_CHECK_EQ_U64(a, BN_MOD_FNV);
    /* встроенный набор турели не знает: тот же спрайт — просто декорация */
    start(bn_scripts_builtin());
    const int32_t t = add_spr(BN_PIC_SENTRY, 3000, 2048);
    bn_sim_attach_world(&g_sim, g_w, NULL);
    BN_CHECK(g_sim.game.actor_of[t] < 0);
    BN_CHECK_EQ_I64(g_sim.game.kills_total, 0);
    bn_scripts_free(sc);
}

/* ---- мод mods/strider: сценарий с диска ---- */

#ifndef BN_SOURCE_DIR
#define BN_SOURCE_DIR "."
#endif

static char *read_text(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static char buf[1 << 16];
    *len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[*len] = 0;
    return buf;
}

static uint64_t strider_fight(bn_scripts *sc, int verbose)
{
    start(sc);
    const int32_t t = add_spr(1000, 3400, 2048);
    bn_sim_attach_world(&g_sim, g_w, NULL);
    const bn_game *g = &g_sim.game;
    const bn_actor *a = &g->actors[g->actor_of[t]];
    BN_CHECK_EQ_I64(bn_game_enemy_def(a), 2);
    BN_CHECK_EQ_I64(g_w->sprites[t].xrepeat, 48);
    uint64_t fold = BN_HASH_INIT;
    int32_t pics = 0, moved = 0, projs = 0, dead = -1, hurt = -1;
    const bn_coord x0 = g_w->sprites[t].x, y0 = g_w->sprites[t].y;
    for (int32_t k = 0; k < 2400 && dead < 0; ++k) {
        g_sim.players[0].ang = bn_atan2((int64_t)g_w->sprites[t].y - (g_sim.players[0].y_q8 >> 8),
                                        (int64_t)g_w->sprites[t].x - (g_sim.players[0].x_q8 >> 8));
        tick(k >= 120 && !g->pl[0].dead ? BN_BTN_FIRE : 0);
        fold = bn_hash_u64(fold, bn_sim_hash(&g_sim));
        const int32_t pic = g_w->sprites[t].picnum;
        pics |= pic == 1000 ? 1 : pic == 1008 ? 2 : pic == 1016 ? 4 : pic == 1024 ? 8 : 0;
        if (g_w->sprites[t].y != y0 || g_w->sprites[t].x != x0) moved = 1;
        projs += count_stat(BN_STAT_PROJ);
        if (hurt < 0 && g->pl[0].health < 100) hurt = k;
        if (dead < 0 && a->state == BN_ES_DYING) dead = k;
    }
    for (int32_t k = 0; k < 60; ++k) { tick(0); fold = bn_hash_u64(fold, bn_sim_hash(&g_sim)); }
    if (verbose)
        printf("strider: moved %d, frames mask %d, projectile-ticks %d, player hurt at %d (health %d, dead %d), "
               "strider dead at %d, kills %d\n", (int)moved, (int)pics, (int)projs, (int)hurt, (int)g->pl[0].health,
               (int)g->pl[0].dead, (int)dead, (int)g->pl[0].kills);
    BN_CHECK(moved);
    BN_CHECK((pics & 7) == 7);                  /* шаг A, шаг B, выстрел — тайлы из пакета мода */
    BN_CHECK(projs > 0 && hurt > 0);
    BN_CHECK(dead > 120);
    BN_CHECK_EQ_I64(g->pl[0].kills, 1);
    BN_CHECK_EQ_I64(g_w->sprites[t].picnum, 1027);          /* последний кадр падения */
    BN_CHECK_EQ_I64(bn_scripts_check(sc), 0);
    BN_CHECK_EQ_I64(bn_scripts_errors(sc), 0);
    return fold;
}

static void test_strider_mod(void)
{
    char path[512], err[384];
    size_t len = 0;
    snprintf(path, sizeof path, "%s/mods/strider/strider.lua", BN_SOURCE_DIR);
    const char *src = read_text(path, &len);
    BN_CHECK(src != NULL);
    if (!src) { printf("  cannot read %s\n", path); return; }
    bn_scripts *sc = load_with("strider.lua", src, 1, err, sizeof err);
    if (!sc) printf("  load failed: %s\n", err);
    BN_CHECK(sc != NULL);
    if (!sc) return;
    BN_CHECK_EQ_I64(bn_scripts_enemy_by_pic(sc, 1000), 2);
    const uint64_t a = strider_fight(sc, 1), b = strider_fight(sc, 0);
    printf("strider fight fold 0x%016llx\n", (unsigned long long)a);
    BN_CHECK_EQ_U64(a, b);
    BN_CHECK_EQ_U64(a, BN_STRIDER_FNV);
    bn_scripts_free(sc);
}

/* ---- ошибки при загрузке ---- */

static void load_fails(const char *src, const char *needle)
{
    char err[384];
    bn_scripts *sc = load_with("bad.lua", src, 0, err, sizeof err);
    const int ok = sc == NULL && strstr(err, needle) != NULL && strstr(err, "bad.lua:") != NULL;
    if (!ok) printf("  expected load error '%s', got %s '%s'\n", needle, sc ? "success" : "error", err);
    BN_CHECK(ok);
    bn_scripts_free(sc);
}

#define ACTOR_OK "name = 'x', pic = 16, health = 10, radius = 64, height = 4096, frames = { die = 81 }"

static void test_load_errors(void)
{
    load_fails("local r = bn.rand(1, 2)", "only inside hooks");
    load_fails("bn.actor { " ACTOR_OK " }", "hook 'think' is required");
    load_fails("bn.actor { " ACTOR_OK ", think = 5 }", "must be a function");
    load_fails("bn.actor { name = 'x', pic = 16, health = '10', radius = 64, height = 4096, frames = { die = 81 }, think = print }",
               "must be an integer");
    load_fails("bn.actor { name = 'x', pic = 16, health = 10, radius = 64, height = 4096, think = print }", "'frames' is required");
    load_fails("bn.actor { name = 'x', pic = 16, health = 10, radius = 5000, height = 4096, frames = { die = 81 }, think = print }",
               "out of range");
    load_fails("bn.actor { " ACTOR_OK ", think = print }\nbn.actor { name = 'y', pic = 16, health = 10, radius = 64, height = 4096, frames = { die = 81 }, think = print }",
               "already spawns");
    load_fails("bn.actor { name = '\xd0\xb2\xd1\x80\xd0\xb0\xd0\xb3', pic = 16, health = 10, radius = 64, height = 4096, frames = { die = 81 }, think = print }",
               "printable ASCII");
    load_fails("bn.item { pic = 16 }", "hook 'pickup' is required");
    load_fails("local speed = 1.5", "float numerals are not allowed");
    load_fails("bn.weapon { name = 'w', interval = 10, max_ammo = 5, start = 9, view = 92, fire = print }", "out of range");
}

/* ---- ошибки во время игры ---- */

/* Враг с заданным «мозгом»; возвращает число ошибок за 60 тиков рядом с игроком. */
static uint32_t run_brain(const char *think_body, const char *needle, int expect_state_change)
{
    char src[1024], err[384];
    snprintf(src, sizeof src,
             "local memory = {}\n"
             "bn.actor { name = 'bug', pic = bn.pic.SENTRY, health = 30, radius = 64, height = 512 * 16,\n"
             "  frames = { die = bn.pic.DEBRIS },\n"
             "  think = function(a)\n%s\n  end }\n", think_body);
    bn_scripts *sc = load_with("bug.lua", src, 0, err, sizeof err);
    if (!sc) printf("  load failed: %s\n", err);
    BN_CHECK(sc != NULL);
    if (!sc) return 0;
    bn_scripts_set_log(sc, capture, NULL);
    g_log[0] = '\0';
    start(sc);
    add_spr(BN_PIC_SENTRY, 1600, 2048);
    bn_sim_attach_world(&g_sim, g_w, NULL);
    for (int32_t k = 0; k < 60; ++k) tick(0);
    const uint32_t errors = bn_scripts_errors(sc);
    if (needle) {
        const int ok = errors > 0 && strstr(bn_scripts_last_error(sc), needle) && strstr(g_log, needle);
        if (!ok) printf("  expected runtime error '%s', got %u errors, last '%s'\n", needle, errors, bn_scripts_last_error(sc));
        BN_CHECK(ok);
        BN_CHECK(strstr(bn_scripts_last_error(sc), "bug.think: bug.lua:") != NULL);   /* кто, хук, файл и строка */
    }
    BN_CHECK_EQ_I64(bn_scripts_check(sc), expect_state_change ? -1 : 0);
    BN_CHECK_EQ_I64(g_sim.tick, 60);                        /* игра идёт дальше */
    bn_scripts_free(sc);
    return errors;
}

static void test_runtime_errors(void)
{
    g_logged = 0;
    BN_CHECK_EQ_I64(run_brain("    a.timer = a.timer + 1", NULL, 0), 0);
    BN_CHECK(run_brain("    a.timer = a.helth", "actor has no field 'helth'", 0) >= 40);   /* каждый тик после пробуждения */
    run_brain("    a.x = 5", "actor field 'x' is read-only", 0);
    run_brain("    a.pic = 'big'", "field 'pic' takes an integer", 0);
    run_brain("    a.state = bn.state.DYING", "out of range", 0);
    run_brain("    a.target = 7", "out of range", 0);
    run_brain("    while true do end", "instruction limit", 0);
    run_brain("    bn.actor { name = 'z' }", "only while scripts load", 0);
    run_brain("    leak = a.id", "assignment to global 'leak' after load", 0);
    run_brain("    bn.sound(a, 999)", "out of range", 0);
    run_brain("    bn.shoot(a, 0, 0, 5, 1)\n    bn.projectile(a, 77, 0, 0, 0)", "expected bn.proj", 0);
    /* «память» в замыкании — запрещённое состояние: ошибки нет, но окружение изменилось */
    BN_CHECK_EQ_I64(run_brain("    memory[#memory + 1] = a.id", NULL, 1), 0);
    BN_CHECK(g_logged >= 16 && g_logged <= 17 * 11);        /* журнал: не больше 16 ошибок на набор + отметка */
}

/* ---- стабильность встроенного набора ---- */

static void test_builtin(void)
{
    bn_scripts *b = bn_scripts_builtin();
    BN_CHECK(b != NULL);
    BN_CHECK_EQ_I64(bn_scripts_enemy_count(b), 2);
    BN_CHECK_EQ_I64(bn_scripts_weapon_count(b), 3);
    BN_CHECK(bn_scripts_item_by_pic(b, BN_PIC_HEALTH) >= 0 && bn_scripts_item_by_pic(b, BN_PIC_KEY_BLUE) >= 0);
    BN_CHECK_EQ_I64(bn_scripts_item_by_pic(b, BN_PIC_BARREL), -1);
    BN_CHECK(strcmp(bn_scripts_weapon(b, BN_WPN_GRENADE)->name, "GRENADES") == 0);
    BN_CHECK(bn_scripts_active() == b);
    printf("built-in scripts: %d enemies, %d weapons, hash 0x%016llx\n", (int)bn_scripts_enemy_count(b),
           (int)bn_scripts_weapon_count(b), (unsigned long long)bn_scripts_hash(b));
}

int main(void)
{
    g_w = bn_world_create();
    BN_CHECK(g_w != NULL);
    if (!g_w) BN_TEST_MAIN_END();
    BN_RUN(test_builtin);
    BN_RUN(test_new_enemy);
    BN_RUN(test_strider_mod);
    BN_RUN(test_load_errors);
    BN_RUN(test_runtime_errors);
    bn_world_destroy(g_w);
    BN_TEST_MAIN_END();
}
