/*
 * actors.c — актёры: игровое состояние спрайтов (тела игроков, враги, снаряды, эффекты,
 * предметы, фонари, бочки). Слоты bn_game.actors, связь со спрайтом — bn_game.actor_of.
 *
 * Враги (spec v2 §3.5, как statnum 1/2 в Duke3D — BUILD-REFERENCE §7.2): спящий враг лежит
 * в списке BN_STAT_SLEEP и раз в 8 тиков проверяет, видит ли игрока (cansee, ближе 8192),
 * или его будит шум (выстрел рядом) и урон. Бодрствующего ведёт сценарий (M6, ADR-0008):
 * описание врага (bn.actor в game/scripts/enemies.lua) задаёт размеры, здоровье, кадры, а хук
 * think решает, куда идти и когда стрелять; движок даёт ему службы — движение с отсечением
 * (bn_act_move), тяжесть и полёт (bn_act_fall, bn_act_hover), видимость, выстрелы. Урон,
 * пробуждение, гибель и её анимация — здесь, с хуками wake, pain, die.
 *
 * Снаряды за тик проверяют свой путь лучом (bn_hitscan_ex без стрелка): ракета и сгусток
 * взрываются при попадании, граната отскакивает и взрывается по таймеру. Взрыв ранит тела в
 * радиусе, если между ними прямая видимость (bn_cansee), и подрывает SE 13.
 *
 * Код и числа свои (ADR-0001); всё целочисленно, случайность — ГПСЧ симуляции.
 */
#include "world/bn_portal.h"
#include "game_internal.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "world/bn_clip.h"
#include "world/bn_geom.h"
#include "world/bn_ray.h"
#include <string.h>

#define Z16(u)        ((u) * 16)
#define PER_TICK(u)   ((int64_t)(u) * 256 / 60)          /* единиц в секунду → Q8 за тик */
#define GRAVITY_Q8    (Z16(2400) * 256 / 3600)           /* Z Q8 за тик² */
#define WAKE_DIST     8192
#define SLEEP_AFTER   900                                /* тиков без цели → снова спать */

int bn_act_is_enemy(uint8_t kind) { return kind >= BN_ACT_ENEMY0 && kind < BN_ACT_ENEMY0 + BN_MAX_ENEMY_DEFS; }

const bn_enemy_def *bn_act_def(const bn_sim_state *s, const bn_actor *a)
{
    return bn_act_is_enemy(a->kind) ? bn_scripts_enemy(s->scripts, a->kind - BN_ACT_ENEMY0) : NULL;
}

static const bn_enemy_def *edef(const bn_sim_state *s, const bn_actor *a) { return bn_act_def(s, a); }

static int64_t isq(int64_t v) { return v <= 0 ? 0 : (int64_t)bn_isqrt64((uint64_t)v); }

int32_t bn_act_alloc(bn_game *g, int32_t sprite, uint8_t kind)
{
    for (int32_t i = 0; i < BN_GAME_MAX_ACTORS; ++i) {
        bn_actor *a = &g->actors[i];
        if (a->sprite >= 0) continue;
        memset(a, 0, sizeof *a);
        a->sprite = sprite;
        a->kind = kind;
        a->owner = -1;
        a->target = -1;
        a->born = g->tick;
        g->actor_of[sprite] = (int16_t)i;
        if (i + 1 > g->nactors_hi) g->nactors_hi = i + 1;
        return i;
    }
    g->overflow++;
    return -1;
}

void bn_act_free_sprite(bn_sim_state *s, int32_t sprite)
{
    bn_game *g = G(s);
    const int32_t a = g->actor_of[sprite];
    if (a >= 0) { g->actors[a].sprite = -1; g->actor_of[sprite] = -1; }
    bn_g_lerp_forget_sprite(g, sprite);
    bn_sprite_delete(s->world, sprite);
}

int bn_act_is_body(uint8_t kind)
{
    return kind == BN_ACT_PLAYER || bn_act_is_enemy(kind);
}

int32_t bn_act_player_of_sprite(const bn_sim_state *s, int32_t sprite)
{
    for (uint32_t p = 0; p < s->nplayers; ++p) if (s->players[p].body == sprite) return (int32_t)p;
    return -1;
}

/* Новый спрайт с актёром. −1 — нет места. */
static int32_t spawn(bn_sim_state *s, int32_t sector, int16_t stat, uint8_t kind, int32_t picnum,
                     int32_t x, int32_t y, int32_t z)
{
    bn_world *w = s->world;
    if (sector < 0) return -1;
    const int32_t j = bn_sprite_insert(w, sector, stat);
    if (j < 0) { G(s)->overflow++; return -1; }
    bn_sprite *sp = &w->sprites[j];
    sp->x = x; sp->y = y; sp->z = z;
    sp->picnum = picnum;
    sp->xrepeat = sp->yrepeat = 32;
    sp->clipdist = 16;
    sp->owner = -1;
    const int32_t a = bn_act_alloc(G(s), j, kind);
    if (a < 0) { bn_sprite_delete(w, j); return -1; }
    G(s)->actors[a].x_q8 = bn_shl64(x, 8);
    G(s)->actors[a].y_q8 = bn_shl64(y, 8);
    G(s)->actors[a].z_q8 = bn_shl64(z, 8);
    return j;
}

/* M8: актёр прошёл портал (стену или плоскость) — скорость, угол спрайта, цель и обход едут с
 * ним; интерполяция спрайта на этом тике не нужна (иначе «размазало» бы между пространствами). */
static void actor_through(bn_sim_state *s, bn_actor *a, const bn_xform *xf)
{
    if (bn_xform_is_identity(xf)) return;
    bn_sprite *sp = &s->world->sprites[a->sprite];
    bn_xform_rotate(xf->q, a->vx_q8, a->vy_q8, &a->vx_q8, &a->vy_q8);
    sp->ang = bn_xform_angle(xf, sp->ang);
    a->wander_ang = (int32_t)bn_xform_angle(xf, (bn_angle)a->wander_ang);
    bn_xform_xy(xf, a->gx, a->gy, &a->gx, &a->gy);
    bn_g_lerp_forget_sprite(G(s), a->sprite);
}

/* M8: центр актёра (высоты z — ноги, h — рост) ушёл за плоскость-портал — перенести. Сектор. */
static int32_t actor_settle_z(bn_sim_state *s, bn_actor *a, int32_t sector, int32_t h)
{
    int64_t x = a->x_q8, y = a->y_q8;
    int32_t zc = (int32_t)(a->z_q8 >> 8) - h / 2;
    bn_xform acc;
    const int32_t ns = bn_portal_settle_z(s->world, sector, &x, &y, &zc, &acc);
    if (ns == sector || ns < 0) return sector;
    if (!bn_xform_is_identity(&acc)) {
        a->x_q8 = x;
        a->y_q8 = y;
        a->z_q8 += bn_shl64(acc.dz, 8);
        actor_through(s, a, &acc);
    }
    return ns;
}

static void place(bn_sim_state *s, bn_actor *a, int32_t sector)
{
    bn_sprite *sp = &s->world->sprites[a->sprite];
    if (sector >= 0 && sector != sp->sectnum) bn_sprite_change_sect(s->world, a->sprite, sector);
    sp->x = (bn_coord)(a->x_q8 >> 8);
    sp->y = (bn_coord)(a->y_q8 >> 8);
    sp->z = (bn_coord)(a->z_q8 >> 8);
}

/* ---- разбор карты ---- */

static void enemy_setup(bn_sim_state *s, int32_t j, int32_t def)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    const bn_enemy_def *d = bn_scripts_enemy(s->scripts, def);
    bn_sprite *sp = &w->sprites[j];
    bn_sprite_change_stat(w, j, BN_STAT_SLEEP);
    sp->cstat = BN_SPR_BLOCK | BN_SPR_HITSCAN;
    sp->clipdist = (uint8_t)(d->radius / 4);
    sp->xrepeat = sp->yrepeat = (uint8_t)d->repeat;
    const int32_t ai = bn_act_alloc(g, j, (uint8_t)(BN_ACT_ENEMY0 + def));
    if (ai < 0) return;
    bn_actor *a = &g->actors[ai];
    a->health = sp->extra > 0 ? sp->extra : d->health;
    a->state = BN_ES_SLEEP;
    a->x_q8 = bn_shl64(sp->x, 8);
    a->y_q8 = bn_shl64(sp->y, 8);
    if (d->lift && sp->z >= w->sectors[sp->sectnum].floor.z) sp->z -= d->lift;   /* летающий висит над полом */
    a->z_q8 = bn_shl64(sp->z, 8);
    a->gx = sp->x;
    a->gy = sp->y;
    g->kills_total++;
}

void bn_act_init(bn_sim_state *s)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    /* тела игроков с прошлого подключения к этому миру (тесты подключают мир повторно) */
    while (w->head_stat[BN_STAT_PLAYER] >= 0) bn_sprite_delete(w, w->head_stat[BN_STAT_PLAYER]);
    /* враги, предметы, фонари, бочки — по номеру тайла */
    const int32_t hi = w->sprite_hiwater;
    for (int32_t j = 0; j < hi; ++j) {
        bn_sprite *sp = &w->sprites[j];
        if (sp->statnum == BN_STAT_FREE || g->actor_of[j] >= 0) continue;
        const int32_t def = bn_scripts_enemy_by_pic(s->scripts, sp->picnum);
        if (def >= 0) enemy_setup(s, j, def);
        else if (bn_scripts_item_by_pic(s->scripts, sp->picnum) >= 0) {
            bn_sprite_change_stat(w, j, BN_STAT_ITEM);
            sp->cstat = (uint16_t)(sp->cstat & BN_SPR_TYPE_MASK);     /* M9.6: тип спрайта (воксель) остаётся */
            if (sp->xrepeat == 0) sp->xrepeat = sp->yrepeat = 24;
            bn_act_alloc(g, j, BN_ACT_ITEM);
        } else if (sp->picnum == BN_PIC_LAMP && (sp->cstat & BN_SPR_HITSCAN)) {
            const int32_t ai = bn_act_alloc(g, j, BN_ACT_LAMP);
            if (ai >= 0) g->actors[ai].health = 1;
        } else if (sp->picnum == BN_PIC_BARREL && (sp->cstat & BN_SPR_HITSCAN)) {
            const int32_t ai = bn_act_alloc(g, j, BN_ACT_BARREL);
            if (ai >= 0) { g->actors[ai].health = 12; sp->cstat |= BN_SPR_BLOCK; if (!sp->clipdist) sp->clipdist = 16; }
        }
    }
    /* тела игроков: блокируют и принимают попадания (враги стреляют по ним) */
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        bn_player *pl = &s->players[p];
        const int32_t j = spawn(s, pl->sector, BN_STAT_PLAYER, BN_ACT_PLAYER, BN_PIC_SENTRY,
                                (int32_t)(pl->x_q8 >> 8), (int32_t)(pl->y_q8 >> 8), (int32_t)(pl->z_q8 >> 8));
        if (j < 0) { pl->body = -1; continue; }
        bn_sprite *sp = &w->sprites[j];
        sp->cstat = BN_SPR_BLOCK | BN_SPR_HITSCAN;
        sp->clipdist = (uint8_t)(s->tuning.radius / 4);
        sp->xrepeat = (uint8_t)(s->tuning.radius / 8);
        sp->yrepeat = (uint8_t)(s->tuning.stand_height / 256);
        sp->ang = pl->ang;
        g->actors[g->actor_of[j]].target = (int32_t)p;
        pl->body = j;
    }
}

/* ---- тела ---- */

void bn_act_player_bodies(bn_sim_state *s)
{
    for (uint32_t p = 0; p < s->nplayers; ++p) bn_act_player_body(s, (int32_t)p);
}

void bn_act_player_body(bn_sim_state *s, int32_t p)
{
    bn_world *w = s->world;
    const bn_player *pl = &s->players[p];
    if (pl->body < 0 || pl->sector < 0) return;
    bn_sprite *sp = &w->sprites[pl->body];
    if (sp->sectnum != pl->sector) bn_sprite_change_sect(w, pl->body, pl->sector);
    sp->x = (bn_coord)(pl->x_q8 >> 8);
    sp->y = (bn_coord)(pl->y_q8 >> 8);
    sp->z = (bn_coord)(pl->z_q8 >> 8);
    sp->ang = pl->ang;
    sp->yrepeat = (uint8_t)(pl->height / 256);
    const int dead = G(s)->pl[p].dead != 0;
    sp->cstat = dead ? 0 : (uint16_t)(BN_SPR_BLOCK | BN_SPR_HITSCAN);
}

int32_t bn_act_bodies(bn_sim_state *s, bn_g_body *out, int32_t max)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    int32_t n = 0;
    for (int32_t i = 0; i < g->nactors_hi && n < max; ++i) {
        bn_actor *a = &g->actors[i];
        if (a->sprite < 0 || !bn_act_is_enemy(a->kind) || a->state == BN_ES_DYING) continue;
        const bn_enemy_def *d = edef(s, a);
        bn_g_body *b = &out[n++];
        b->player = -1;
        b->actor = i;
        b->x_q8 = &a->x_q8;
        b->y_q8 = &a->y_q8;
        b->z_q8 = &a->z_q8;
        b->sector = &w->sprites[a->sprite].sectnum;
        b->radius = d->radius;
        b->height = d->height;
        b->on_ground = !d->flies && (a->flags & 1u);
    }
    return n;
}

void bn_act_body_moved(bn_sim_state *s, int32_t actor, int32_t sector)
{
    bn_actor *a = &G(s)->actors[actor];
    if (a->sprite >= 0) place(s, a, sector);
}

/* ---- эффекты: искры, взрыв, обломки ---- */

static int32_t spawn_fx(bn_sim_state *s, uint8_t kind, int32_t pic, int32_t x, int32_t y, int32_t z, int32_t sect,
                        int32_t life, uint8_t repeat)
{
    const int32_t j = spawn(s, sect, BN_STAT_FX, kind, pic, x, y, z);
    if (j < 0) return -1;
    bn_sprite *sp = &s->world->sprites[j];
    sp->cstat = BN_SPR_CENTER;
    sp->xrepeat = sp->yrepeat = repeat;
    sp->shade = -16;
    G(s)->actors[G(s)->actor_of[j]].timer = life;
    return j;
}

void bn_act_spawn_debris(bn_sim_state *s, int32_t x, int32_t y, int32_t z, int32_t sector, int32_t n)
{
    bn_game *g = G(s);
    for (int32_t k = 0; k < n; ++k) {
        const int32_t j = spawn(s, sector, BN_STAT_FX, BN_ACT_DEBRIS, BN_PIC_DEBRIS, x, y, z);
        if (j < 0) return;
        bn_actor *a = &g->actors[g->actor_of[j]];
        s->world->sprites[j].xrepeat = s->world->sprites[j].yrepeat = 12;
        const bn_angle ang = (bn_angle)bn_g_rand(s, 0, 65535) << 16;
        const int32_t sp = bn_g_rand(s, 64, 256);           /* единиц/с */
        a->vx_q8 = ((int64_t)bn_cos_lerp(ang) >> 22) * sp / 60;
        a->vy_q8 = ((int64_t)bn_sin_lerp(ang) >> 22) * sp / 60;
        a->vz_q8 = -bn_shl64(Z16(bn_g_rand(s, 200, 500)), 8) / 60;
        a->timer = bn_g_rand(s, 40, 90);
    }
}

/* обломок: летит по баллистике, на полу останавливается, исчезает по таймеру */
static void debris_tick(bn_sim_state *s, int32_t ai)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_actor *a = &g->actors[ai];
    const int32_t j = a->sprite;
    if (--a->timer <= 0) { bn_act_free_sprite(s, j); return; }
    const int32_t sect = w->sprites[j].sectnum;
    a->vz_q8 += GRAVITY_Q8;
    int64_t nx = a->x_q8 + a->vx_q8, ny = a->y_q8 + a->vy_q8, nz = a->z_q8 + a->vz_q8;
    int32_t ns = bn_updatesector(w, (bn_coord)(nx >> 8), (bn_coord)(ny >> 8), sect);
    if (ns < 0) { nx = a->x_q8; ny = a->y_q8; ns = sect; a->vx_q8 = -a->vx_q8 / 2; a->vy_q8 = -a->vy_q8 / 2; }
    bn_coord cz, fz;
    bn_getzsofslope(w, ns, (bn_coord)(nx >> 8), (bn_coord)(ny >> 8), &cz, &fz);
    if (nz >= bn_shl64(fz, 8)) { nz = bn_shl64(fz, 8); a->vx_q8 = a->vy_q8 = a->vz_q8 = 0; }
    if (nz < bn_shl64(cz, 8)) { nz = bn_shl64(cz, 8); a->vz_q8 = 0; }
    a->x_q8 = nx; a->y_q8 = ny; a->z_q8 = nz;
    place(s, a, ns);
}

/* искры и взрыв: кадры по таймеру */
static void fx_tick(bn_sim_state *s, int32_t ai)
{
    bn_actor *a = &G(s)->actors[ai];
    if (--a->timer <= 0) { bn_act_free_sprite(s, a->sprite); return; }
    if (a->kind == BN_ACT_EXPLOSION) s->world->sprites[a->sprite].picnum = BN_PIC_EXPLOSION + (3 - a->timer * 4 / 25);
}

/* ---- урон ---- */

static void enemy_die(bn_sim_state *s, int32_t ai, int32_t attacker)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_actor *a = &g->actors[ai];
    bn_sprite *sp = &w->sprites[a->sprite];
    a->state = BN_ES_DYING;
    a->timer = 0;
    sp->cstat = 0;
    if (sp->statnum != BN_STAT_ACTOR) bn_sprite_change_stat(w, a->sprite, BN_STAT_ACTOR);
    const bn_enemy_def *d = edef(s, a);
    if (d->snd_die) bn_g_sound_sprite(g, w, (uint16_t)d->snd_die, a->sprite);
    const int32_t p = bn_act_player_of_sprite(s, attacker);
    if (p >= 0) g->pl[p].kills++;
    bn_sc_die(s, ai);                                  /* сценарий: что уронить и т. п. */
}

static void wake(bn_sim_state *s, int32_t ai, int32_t player, int32_t gx, int32_t gy)
{
    bn_world *w = s->world;
    bn_actor *a = &G(s)->actors[ai];
    if (a->state == BN_ES_DYING) return;
    if (a->state == BN_ES_SLEEP) {
        bn_sprite_change_stat(w, a->sprite, BN_STAT_ACTOR);
        a->state = BN_ES_CHASE;
        bn_sc_wake(s, ai);                             /* сценарий: перезарядка, крик тревоги */
    }
    a->target = player;
    a->gx = gx;
    a->gy = gy;
    a->unseen = 0;
}

void bn_g_damage_sprite(bn_sim_state *s, int32_t sprite, int32_t damage, int32_t attacker)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    if (sprite < 0 || damage <= 0) return;
    const int32_t p = bn_act_player_of_sprite(s, sprite);
    if (p >= 0) { bn_g_damage_player(s, p, damage, attacker); return; }
    const int32_t ai = g->actor_of[sprite];
    if (ai < 0) return;
    bn_actor *a = &g->actors[ai];
    bn_sprite *sp = &w->sprites[sprite];
    if (bn_act_is_enemy(a->kind)) {
        if (a->state == BN_ES_DYING) return;
        a->health -= damage;
        const int32_t ap = bn_act_player_of_sprite(s, attacker);
        if (ap >= 0) wake(s, ai, ap, w->sprites[attacker].x, w->sprites[attacker].y);
        if (a->health <= 0) { enemy_die(s, ai, attacker); return; }
        bn_sc_pain(s, ai, damage);                     /* сценарий: вздрогнуть или нет */
        return;
    }
    switch (a->kind) {
    case BN_ACT_LAMP:
        if (a->health <= 0) return;
        a->health = 0;
        sp->picnum = BN_PIC_LAMP_BROKEN;
        sp->cstat = (uint16_t)(sp->cstat & ~BN_SPR_HITSCAN);      /* без усечения константы (MSVC C4310) */
        bn_g_sound_sprite(g, w, BN_SND_GLASS, sprite);
        bn_fx_lamp_broken(s, sp->hitag);
        bn_act_spawn_debris(s, sp->x, sp->y, sp->z - Z16(56), sp->sectnum, 3);
        break;
    case BN_ACT_BARREL:
        if (a->health > 0 && (a->health -= damage) <= 0) { a->timer = 4; a->owner = attacker; }   /* взрыв через 4 тика */
        break;
    default:
        break;
    }
}

void bn_act_noise(bn_sim_state *s, int32_t x, int32_t y, int32_t radius, int32_t player)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    const int64_t r2 = (int64_t)radius * radius;
    for (int32_t j = w->head_stat[BN_STAT_SLEEP]; j >= 0;) {
        const int32_t next = w->next_stat[j];
        const int64_t dx = (int64_t)w->sprites[j].x - x, dy = (int64_t)w->sprites[j].y - y;
        const int32_t ai = g->actor_of[j];
        if (ai >= 0 && dx * dx + dy * dy <= r2) wake(s, ai, player, x, y);
        j = next;
    }
}

/* ---- выстрелы и взрывы ---- */

static void spawn_puff(bn_sim_state *s, const bn_rayhit *h, int32_t vx, int32_t vy, int32_t vz)
{
    const int64_t l = isq((int64_t)vx * vx + (int64_t)vy * vy);
    if (l <= 0 || h->sector < 0) return;
    const int32_t x = (int32_t)(h->x - bn_muldiv64(vx, 8, l)), y = (int32_t)(h->y - bn_muldiv64(vy, 8, l));
    const int32_t z = (int32_t)(h->z - bn_muldiv64(vz, 8, l));
    int32_t sect = bn_updatesector(s->world, x, y, h->sector);
    if (sect < 0) sect = h->sector;
    spawn_fx(s, BN_ACT_PUFF, BN_PIC_PUFF, x, y, z, sect, 10, 10);
}

int32_t bn_g_shoot_hitscan(bn_sim_state *s, int32_t shooter, int32_t x, int32_t y, int32_t z, int32_t sect,
                           bn_angle ang, int32_t vz, int32_t damage)
{
    const int32_t vx = bn_cos_lerp(ang) >> 16, vy = bn_sin_lerp(ang) >> 16;   /* длина 16384 */
    bn_rayhit h;
    bn_hitscan_ex(s->world, x, y, z, sect, vx, vy, vz, BN_RAY_SPRITES | BN_RAY_MASKED, 16384, shooter, &h);
    if (h.type == BN_HIT_SPRITE) { bn_g_damage_sprite(s, h.sprite, damage, shooter); spawn_puff(s, &h, vx, vy, vz); return h.sprite; }
    if (h.type != BN_HIT_NONE && !h.sky) {
        spawn_puff(s, &h, vx, vy, vz);
        if (bn_g_rand(s, 0, 2) == 0) bn_g_sound_at(G(s), BN_SND_RICOCHET, h.x, h.y, h.z);
    }
    return -1;
}

/* Центр тела (для урона и прицела). */
static int body_center(const bn_sim_state *s, int32_t sprite, int32_t *cx, int32_t *cy, int32_t *cz, int32_t *radius)
{
    const bn_sprite *sp = &s->world->sprites[sprite];
    *cx = sp->x;
    *cy = sp->y;
    *cz = sp->z - (int32_t)sp->yrepeat * 128;
    *radius = sp->clipdist * 4;
    return 1;
}

void bn_g_explode(bn_sim_state *s, int32_t x, int32_t y, int32_t z, int32_t sect, int32_t radius, int32_t damage, int32_t owner)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    if (sect < 0) return;
    spawn_fx(s, BN_ACT_EXPLOSION, BN_PIC_EXPLOSION, x, y, z, sect, 24, 32);
    bn_g_sound_at(g, BN_SND_EXPLOSION, x, y, z);
    /* кого задело: тела, фонари, бочки (в каждом секторе — по спискам спрайтов) */
    static int32_t hit[256];
    int32_t nh = 0;
    const int64_t r = radius;
    for (int32_t sct = 0; sct < w->numsectors && nh < 256; ++sct) {
        const bn_bbox *b = &w->sect_bbox[sct];
        if (x < b->x0 - r || x > b->x1 + r || y < b->y0 - r || y > b->y1 + r) continue;
        for (int32_t j = w->head_sect[sct]; j >= 0 && nh < 256; j = w->next_sect[j]) {
            const int32_t ai = g->actor_of[j];
            if (ai < 0) continue;
            const uint8_t k = g->actors[ai].kind;
            if (!bn_act_is_body(k) && k != BN_ACT_LAMP && k != BN_ACT_BARREL) continue;
            hit[nh++] = j;
        }
    }
    for (int32_t k = 0; k < nh; ++k) {
        const int32_t j = hit[k];
        if (w->sprites[j].statnum == BN_STAT_FREE || !(w->sprites[j].cstat & BN_SPR_HITSCAN)) continue;
        int32_t cx, cy, cz, br;
        body_center(s, j, &cx, &cy, &cz, &br);
        const int64_t dx = (int64_t)cx - x, dy = (int64_t)cy - y, dz = ((int64_t)cz - z) / 16;
        const int64_t d = isq(dx * dx + dy * dy + dz * dz) - br;
        if (d >= r) continue;
        if (!bn_cansee(w, x, y, z, sect, cx, cy, cz, w->sprites[j].sectnum)) continue;
        const int32_t dmg = (int32_t)(d <= 0 ? damage : (int64_t)damage * (r - d) / r);
        bn_g_damage_sprite(s, j, dmg > 0 ? dmg : 1, owner);
    }
    bn_fx_explosion(s, x, y, z, radius);
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        const int64_t dx = (s->players[p].x_q8 >> 8) - x, dy = (s->players[p].y_q8 >> 8) - y;
        if (dx * dx + dy * dy < 4 * r * r && g->pl[p].quake < 8) g->pl[p].quake = 8;
    }
    bn_act_noise(s, x, y, 4096, bn_act_player_of_sprite(s, owner));
}

/* ---- снаряды ---- */

int32_t bn_act_spawn_projectile(bn_sim_state *s, uint8_t kind, int32_t owner, int32_t x, int32_t y, int32_t z,
                                int32_t sect, int64_t vx_q8, int64_t vy_q8, int64_t vz_q8)
{
    const int32_t pic = kind == BN_ACT_ROCKET ? BN_PIC_ROCKET : kind == BN_ACT_PLASMA ? BN_PIC_PLASMA : BN_PIC_GRENADE;
    const int32_t j = spawn(s, sect, BN_STAT_PROJ, kind, pic, x, y, z);
    if (j < 0) return -1;
    bn_sprite *sp = &s->world->sprites[j];
    sp->cstat = BN_SPR_CENTER;
    sp->xrepeat = sp->yrepeat = kind == BN_ACT_PLASMA ? 20 : 14;
    if (kind == BN_ACT_PLASMA) sp->shade = -24;
    sp->owner = owner;
    sp->ang = bn_atan2(vy_q8, vx_q8);
    bn_actor *a = &G(s)->actors[G(s)->actor_of[j]];
    a->owner = owner;
    a->vx_q8 = vx_q8;
    a->vy_q8 = vy_q8;
    a->vz_q8 = vz_q8;
    a->timer = kind == BN_ACT_GRENADE ? 120 : 300;
    return j;
}

static void projectile_explode(bn_sim_state *s, bn_actor *a, int32_t x, int32_t y, int32_t z, int32_t sect)
{
    const int32_t owner = a->owner, kind = a->kind;
    bn_act_free_sprite(s, a->sprite);
    if (kind == BN_ACT_ROCKET) bn_g_explode(s, x, y, z, sect, 512, 70, owner);
    else if (kind == BN_ACT_GRENADE) bn_g_explode(s, x, y, z, sect, 640, 90, owner);
    else {
        bn_g_sound_at(G(s), BN_SND_PLASMA_HIT, x, y, z);
        spawn_fx(s, BN_ACT_PUFF, BN_PIC_PLASMA, x, y, z, sect, 8, 28);
    }
}

static void projectile_tick(bn_sim_state *s, int32_t ai)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_actor *a = &g->actors[ai];
    const int32_t j = a->sprite;
    const int32_t sect = w->sprites[j].sectnum;
    if (a->kind == BN_ACT_GRENADE) a->vz_q8 += GRAVITY_Q8;
    if (--a->timer <= 0) {
        if (a->kind == BN_ACT_PLASMA) bn_act_free_sprite(s, j);
        else projectile_explode(s, a, (int32_t)(a->x_q8 >> 8), (int32_t)(a->y_q8 >> 8), (int32_t)(a->z_q8 >> 8), sect);
        return;
    }
    const int64_t vxy = isq(a->vx_q8 * a->vx_q8 + a->vy_q8 * a->vy_q8);
    const int32_t x = (int32_t)(a->x_q8 >> 8), y = (int32_t)(a->y_q8 >> 8), z = (int32_t)(a->z_q8 >> 8);
    bn_rayhit h;
    memset(&h, 0, sizeof h);
    h.type = BN_HIT_NONE;
    if (vxy >= 64) {
        const int32_t range = (int32_t)(vxy >> 8) + 1;
        bn_hitscan_ex(w, x, y, z, sect, (int32_t)a->vx_q8, (int32_t)a->vy_q8, (int32_t)a->vz_q8,
                      a->kind == BN_ACT_GRENADE ? BN_RAY_MASKED : (BN_RAY_SPRITES | BN_RAY_MASKED), range, a->owner, &h);
    } else {
        /* почти вертикально: только пол и потолок */
        bn_coord cz, fz;
        bn_getzsofslope(w, sect, x, y, &cz, &fz);
        const int64_t nz = a->z_q8 + a->vz_q8;
        /* M8: пол или потолок — проходимый портал: падаем (летим) дальше, сектор найдётся по высоте */
        const bn_portal *fp = bn_plane_xportal(w, sect, 1), *cp = bn_plane_xportal(w, sect, 0);
        const int through = (nz >= bn_shl64(fz, 8) && fp && !(fp->flags & BN_PORTAL_BLOCK)) ||
                            (nz <= bn_shl64(cz, 8) && cp && !(cp->flags & BN_PORTAL_BLOCK));
        if (!through && (nz >= bn_shl64(fz, 8) || nz <= bn_shl64(cz, 8))) {
            h.type = BN_HIT_SECTOR;
            h.plane = nz >= bn_shl64(fz, 8) ? BN_PLANE_FLOOR : BN_PLANE_CEIL;
            h.sector = sect;
            h.x = x; h.y = y; h.z = nz >= bn_shl64(fz, 8) ? fz : cz;
        }
    }
    if (h.type != BN_HIT_NONE) {
        if (h.sky && a->kind != BN_ACT_GRENADE) { bn_act_free_sprite(s, j); return; }
        if (a->kind != BN_ACT_GRENADE) {
            if (h.type == BN_HIT_SPRITE) bn_g_damage_sprite(s, h.sprite, a->kind == BN_ACT_ROCKET ? 40 : 12, a->owner);
            /* точка взрыва — чуть назад по ходу, внутри сектора */
            const int64_t l = isq(a->vx_q8 * a->vx_q8 + a->vy_q8 * a->vy_q8 + (a->vz_q8 / 16) * (a->vz_q8 / 16));
            int32_t ex = h.x, ey = h.y, ez = h.z;
            if (l > 0) {
                ex -= (int32_t)bn_muldiv64(a->vx_q8, 16, l);
                ey -= (int32_t)bn_muldiv64(a->vy_q8, 16, l);
                ez -= (int32_t)bn_muldiv64(a->vz_q8, 16, l);
            }
            int32_t es = bn_updatesector(w, ex, ey, h.sector);
            if (es < 0) { es = h.sector; ex = h.x; ey = h.y; }
            projectile_explode(s, a, ex, ey, ez, es);
            return;
        }
        /* граната: отскок */
        if (h.type == BN_HIT_SECTOR) {
            a->vz_q8 = -a->vz_q8 * 2 / 5;
            a->vx_q8 = a->vx_q8 * 3 / 4;
            a->vy_q8 = a->vy_q8 * 3 / 4;
            if (h.plane == BN_PLANE_FLOOR && a->vz_q8 > -GRAVITY_Q8 * 3) a->vz_q8 = 0;
            a->z_q8 = bn_shl64(h.plane == BN_PLANE_FLOOR ? h.z - Z16(2) : h.z + Z16(2), 8);
        } else if (h.type == BN_HIT_WALL && h.wall >= 0) {
            const bn_wall *wa = &w->walls[h.wall], *wb = &w->walls[wa->point2];
            const int64_t ex = (int64_t)wb->x - wa->x, ey = (int64_t)wb->y - wa->y, el2 = ex * ex + ey * ey;
            if (el2 > 0) {
                /* отражение: v − 2(v·n)n, n ⊥ стене */
                const int64_t dot = a->vx_q8 * ey - a->vy_q8 * ex;
                a->vx_q8 = (a->vx_q8 - bn_muldiv64(2 * dot, ey, el2)) * 3 / 5;
                a->vy_q8 = (a->vy_q8 + bn_muldiv64(2 * dot, ex, el2)) * 3 / 5;
            }
        } else {
            a->vx_q8 = -a->vx_q8 / 2;
            a->vy_q8 = -a->vy_q8 / 2;
        }
        if (vxy > 256 || a->vz_q8 != 0) bn_g_sound_sprite(g, w, BN_SND_BOUNCE, j);
        return;
    }
    a->x_q8 += a->vx_q8;
    a->y_q8 += a->vy_q8;
    a->z_q8 += a->vz_q8;
    int32_t hint = sect;
    if (!bn_xform_is_identity(&h.xf)) {                 /* M8: путь прошёл через портал — снаряд за ним */
        bn_xform_q8(&h.xf, a->x_q8, a->y_q8, &a->x_q8, &a->y_q8);
        a->z_q8 += bn_shl64(h.xf.dz, 8);
        actor_through(s, a, &h.xf);
        hint = h.sector;
    }
    int32_t ns = bn_updatesector_z(w, (bn_coord)(a->x_q8 >> 8), (bn_coord)(a->y_q8 >> 8), (int32_t)(a->z_q8 >> 8), hint);
    if (ns < 0) ns = bn_updatesector(w, (bn_coord)(a->x_q8 >> 8), (bn_coord)(a->y_q8 >> 8), hint);
    if (ns < 0) { bn_act_free_sprite(s, j); return; }
    /* граната на полу: катится и тормозит */
    if (a->kind == BN_ACT_GRENADE) {
        bn_coord cz, fz;
        bn_getzsofslope(w, ns, (bn_coord)(a->x_q8 >> 8), (bn_coord)(a->y_q8 >> 8), &cz, &fz);
        if (a->z_q8 > bn_shl64(fz - Z16(2), 8)) { a->z_q8 = bn_shl64(fz - Z16(2), 8); a->vz_q8 = 0; a->vx_q8 = a->vx_q8 * 15 / 16; a->vy_q8 = a->vy_q8 * 15 / 16; }
    }
    place(s, a, ns);
}

/* ---- предметы, бочки ---- */

int32_t bn_act_spawn_item(bn_sim_state *s, int32_t picnum, int32_t x, int32_t y, int32_t z, int32_t sect)
{
    const int32_t j = spawn(s, sect, BN_STAT_ITEM, BN_ACT_ITEM, picnum, x, y, z);
    if (j >= 0) { s->world->sprites[j].cstat = 0; s->world->sprites[j].xrepeat = s->world->sprites[j].yrepeat = 24; }
    return j;
}

static void barrel_tick(bn_sim_state *s, int32_t ai)
{
    bn_actor *a = &G(s)->actors[ai];
    if (a->health > 0 || a->timer <= 0) return;
    if (--a->timer > 0) return;
    const bn_sprite *sp = &s->world->sprites[a->sprite];
    const int32_t x = sp->x, y = sp->y, z = sp->z - Z16(32), sect = sp->sectnum, owner = a->owner;
    bn_act_free_sprite(s, a->sprite);
    bn_act_spawn_debris(s, x, y, z, sect, 5);
    bn_g_explode(s, x, y, z, sect, 600, 80, owner);
}

/* ---- враги ---- */

int32_t bn_act_eye_z(const bn_sim_state *s, const bn_actor *a) { return (int32_t)(a->z_q8 >> 8) - edef(s, a)->height * 7 / 8; }

/* Живой игрок для врага: его цель, иначе ближайший. −1 — некого. */
int32_t bn_act_pick_target(bn_sim_state *s, const bn_actor *a)
{
    if (a->target >= 0 && a->target < (int32_t)s->nplayers && !G(s)->pl[a->target].dead) return a->target;
    int32_t best = -1;
    int64_t bd = 0;
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        if (G(s)->pl[p].dead || s->players[p].sector < 0) continue;
        bn_coord px, py;
        int32_t dz;
        bn_act_player_seen_at(s, a, (int32_t)p, &px, &py, &dz);            /* M8: через порталы — видимое */
        const int64_t dx = (int64_t)px - (a->x_q8 >> 8), dy = (int64_t)py - (a->y_q8 >> 8);
        const int64_t d = dx * dx + dy * dy;
        if (best < 0 || d < bd) { best = (int32_t)p; bd = d; }
    }
    return best;
}

int bn_act_player_seen_at(const bn_sim_state *s, const bn_actor *a, int32_t p, bn_coord *x, bn_coord *y, int32_t *dz)
{
    const bn_player *pl = &s->players[p];
    const bn_world *w = s->world;
    *x = (bn_coord)(pl->x_q8 >> 8);
    *y = (bn_coord)(pl->y_q8 >> 8);
    *dz = 0;
    const int32_t as = w->sprites[a->sprite].sectnum;
    if (w->numportals == 0 || pl->sector == as || pl->sector < 0) return 0;
    bn_xform t;
    if (bn_portal_path(w, pl->sector, as, BN_ACT_PORTAL_SEARCH, &t)) return -1;
    bn_xform_xy(&t, *x, *y, x, y);
    *dz = t.dz;
    return 0;
}

int bn_act_sees(bn_sim_state *s, const bn_actor *a, int32_t p)
{
    const bn_player *pl = &s->players[p];
    const bn_sprite *sp = &s->world->sprites[a->sprite];
    bn_coord px, py;
    int32_t dz;
    if (bn_act_player_seen_at(s, a, p, &px, &py, &dz)) return 0;
    return bn_cansee(s->world, sp->x, sp->y, bn_act_eye_z(s, a), sp->sectnum, px, py, bn_player_eye_z(pl) + dz, pl->sector);
}

static void sleeper_tick(bn_sim_state *s, int32_t ai)
{
    bn_game *g = G(s);
    bn_actor *a = &g->actors[ai];
    if (((g->tick + (uint32_t)ai) & 7) != 0) return;
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        if (g->pl[p].dead || s->players[p].sector < 0) continue;
        bn_coord px, py;
        int32_t dz;
        if (bn_act_player_seen_at(s, a, (int32_t)p, &px, &py, &dz)) continue;   /* M8: видимое через порталы */
        const int64_t dx = (int64_t)px - (a->x_q8 >> 8), dy = (int64_t)py - (a->y_q8 >> 8);
        if (dx * dx + dy * dy > (int64_t)WAKE_DIST * WAKE_DIST || !bn_act_sees(s, a, (int32_t)p)) continue;
        wake(s, ai, (int32_t)p, px, py);
        return;
    }
}

/* Тело врага для отсечения: позиция актёра, размеры из описания. */
static void enemy_clip(const bn_sim_state *s, const bn_actor *a, bn_body_pos *bp, bn_body *body)
{
    const bn_enemy_def *d = edef(s, a);
    bp->x_q8 = a->x_q8;
    bp->y_q8 = a->y_q8;
    bp->zbot = (int32_t)(a->z_q8 >> 8);
    bp->ztop = bp->zbot - d->height;
    bp->sector = s->world->sprites[a->sprite].sectnum;
    body->radius = d->radius;
    body->step = d->step;
    body->mask = BN_CLIP_BLOCK | BN_CLIP_SPRITES;
    body->ignore_sprite = a->sprite;
}

int bn_act_move(bn_sim_state *s, int32_t ai, bn_angle ang, int32_t speed)
{
    bn_actor *a = &G(s)->actors[ai];
    bn_body_pos bp;
    bn_body body;
    enemy_clip(s, a, &bp, &body);
    const int64_t v = PER_TICK(speed);
    const int64_t vx = ((int64_t)bn_cos_lerp(ang) >> 14) * v >> 16, vy = ((int64_t)bn_sin_lerp(ang) >> 14) * v >> 16;
    bn_cliphit hit;
    bn_xform xf;
    bn_clipmove_xf(s->world, &bp, vx, vy, &body, &hit, &xf);
    a->x_q8 = bp.x_q8;
    a->y_q8 = bp.y_q8;
    if (!bn_xform_is_identity(&xf)) {                   /* M8: шагнул через стену-портал */
        a->z_q8 += bn_shl64(xf.dz, 8);
        actor_through(s, a, &xf);
    }
    place(s, a, bp.sector);
    return hit.type != BN_HIT_NONE;
}

void bn_act_fall(bn_sim_state *s, int32_t ai)
{
    bn_actor *a = &G(s)->actors[ai];
    bn_body_pos bp;
    bn_body body;
    enemy_clip(s, a, &bp, &body);
    bn_zrange zr;
    bn_getzrange(s->world, &bp, &body, &zr);
    a->vz_q8 += GRAVITY_Q8;
    int64_t z = a->z_q8 + a->vz_q8;
    const int64_t fl = bn_shl64(zr.florz, 8);
    a->flags &= ~1u;
    if (z >= fl || (fl - z <= bn_shl64(body.step, 8) && a->vz_q8 >= 0)) { z = fl; a->vz_q8 = 0; a->flags |= 1u; }
    a->z_q8 = z;
    place(s, a, actor_settle_z(s, a, bp.sector, bp.zbot - bp.ztop));   /* M8: упал сквозь пол-портал */
}

void bn_act_hover(bn_sim_state *s, int32_t ai, int32_t p)
{
    bn_actor *a = &G(s)->actors[ai];
    bn_body_pos bp;
    bn_body body;
    enemy_clip(s, a, &bp, &body);
    bn_zrange zr;
    bn_getzrange(s->world, &bp, &body, &zr);
    int64_t tz = bn_shl64((int64_t)bn_player_eye_z(&s->players[p]) + Z16(64), 8);
    const int64_t lo = bn_shl64((int64_t)zr.florz - Z16(32), 8), hi = bn_shl64((int64_t)zr.ceilz + edef(s, a)->height + Z16(32), 8);
    if (tz > lo) tz = lo;
    if (tz < hi) tz = hi;
    const int64_t vz = PER_TICK(Z16(256));
    int64_t z = a->z_q8;
    z = z < tz ? (z + vz < tz ? z + vz : tz) : (z - vz > tz ? z - vz : tz);
    a->z_q8 = z;
    place(s, a, actor_settle_z(s, a, bp.sector, bp.zbot - bp.ztop));
}

void bn_act_set_state(bn_sim_state *s, int32_t ai, uint8_t state)
{
    bn_actor *a = &G(s)->actors[ai];
    a->state = state;
    const int16_t stat = state == BN_ES_SLEEP ? BN_STAT_SLEEP : BN_STAT_ACTOR;
    if (s->world->sprites[a->sprite].statnum != stat) bn_sprite_change_stat(s->world, a->sprite, stat);
}

/* Гибель: кадры по таймеру; летающий падает и взрывается, остальные остаются трупом. */
static void enemy_dying(bn_sim_state *s, int32_t ai)
{
    bn_world *w = s->world;
    bn_actor *a = &G(s)->actors[ai];
    bn_sprite *sp = &w->sprites[a->sprite];
    const bn_enemy_def *d = edef(s, a);
    a->timer++;
    const int32_t frames = d->die_count;
    const int32_t f = a->timer / 8;
    sp->picnum = d->die_pic + (f < frames ? f : frames - 1);
    if (d->falls) {
        a->vz_q8 += GRAVITY_Q8;
        bn_coord cz, fz;
        bn_getzsofslope(w, sp->sectnum, sp->x, sp->y, &cz, &fz);
        a->z_q8 += a->vz_q8;
        if (a->z_q8 >= bn_shl64(fz, 8)) {
            a->z_q8 = bn_shl64(fz, 8);
            if (a->timer > 6) {
                const int32_t x = sp->x, y = sp->y, sect = sp->sectnum;
                bn_act_free_sprite(s, a->sprite);
                bn_act_spawn_debris(s, x, y, fz - Z16(64), sect, 6);
                spawn_fx(s, BN_ACT_EXPLOSION, BN_PIC_EXPLOSION, x, y, fz - Z16(64), sect, 24, 20);
                return;
            }
        }
        place(s, a, sp->sectnum);
    } else if (a->timer >= frames * 8) {
        a->kind = BN_ACT_CORPSE;
        bn_sprite_change_stat(w, a->sprite, BN_STAT_DECOR);
    }
}

/* ---- тик ---- */

void bn_act_tick(bn_sim_state *s)
{
    bn_game *g = G(s);
    for (int32_t i = 0; i < g->nactors_hi; ++i) {
        const bn_actor *a = &g->actors[i];
        if (a->sprite < 0) continue;
        switch (a->kind) {
        case BN_ACT_DEBRIS: debris_tick(s, i); break;
        case BN_ACT_PUFF:
        case BN_ACT_EXPLOSION: fx_tick(s, i); break;
        case BN_ACT_ROCKET:
        case BN_ACT_PLASMA:
        case BN_ACT_GRENADE: projectile_tick(s, i); break;
        case BN_ACT_BARREL: barrel_tick(s, i); break;
        default:
            if (!bn_act_is_enemy(a->kind)) break;
            if (a->state == BN_ES_SLEEP) sleeper_tick(s, i);
            else if (a->state == BN_ES_DYING) enemy_dying(s, i);
            else bn_sc_think(s, i);                    /* «мозг» — в сценарии */
            break;
        }
    }
}

void bn_act_lerp_begin(bn_sim_state *s)
{
    bn_game *g = G(s);
    const bn_world *w = s->world;
    for (int32_t i = 0; i < g->nactors_hi; ++i) {
        const bn_actor *a = &g->actors[i];
        if (a->sprite < 0 || a->kind == BN_ACT_ITEM || a->kind == BN_ACT_CORPSE || a->kind == BN_ACT_LAMP ||
            a->kind == BN_ACT_BARREL || (a->state == BN_ES_SLEEP && bn_act_is_enemy(a->kind)))
            continue;
        const bn_sprite *sp = &w->sprites[a->sprite];
        bn_g_lerp_add(g, BN_LERP_SPRX, a->sprite, sp->x);
        bn_g_lerp_add(g, BN_LERP_SPRY, a->sprite, sp->y);
        bn_g_lerp_add(g, BN_LERP_SPRZ, a->sprite, sp->z);
    }
}

uint64_t bn_act_hash(uint64_t h, const bn_game *g)
{
    h = bn_hash_u32(h, (uint32_t)g->nactors_hi);
    for (int32_t i = 0; i < g->nactors_hi; ++i) {
        const bn_actor *a = &g->actors[i];
        if (a->sprite < 0) continue;
        h = bn_hash_u32(h, (uint32_t)i);
        h = bn_hash_u32(h, (uint32_t)a->sprite);
        h = bn_hash_u32(h, (uint32_t)a->kind | ((uint32_t)a->state << 8) | ((uint32_t)a->flags << 16));
        h = bn_hash_u32(h, (uint32_t)a->health);
        h = bn_hash_u32(h, (uint32_t)a->timer);
        h = bn_hash_u32(h, (uint32_t)a->timer2);
        h = bn_hash_u32(h, (uint32_t)a->owner);
        h = bn_hash_u32(h, (uint32_t)a->target);
        h = bn_hash_u64(h, (uint64_t)a->x_q8);
        h = bn_hash_u64(h, (uint64_t)a->y_q8);
        h = bn_hash_u64(h, (uint64_t)a->z_q8);
        h = bn_hash_u64(h, (uint64_t)a->vx_q8);
        h = bn_hash_u64(h, (uint64_t)a->vy_q8);
        h = bn_hash_u64(h, (uint64_t)a->vz_q8);
        h = bn_hash_u32(h, a->born);
        h = bn_hash_u32(h, (uint32_t)a->gx);
        h = bn_hash_u32(h, (uint32_t)a->gy);
        h = bn_hash_u32(h, (uint32_t)a->cooldown);
        h = bn_hash_u32(h, (uint32_t)a->unseen);
        h = bn_hash_u32(h, (uint32_t)a->wander);
        h = bn_hash_u32(h, (uint32_t)a->wander_ang);
    }
    return h;
}
