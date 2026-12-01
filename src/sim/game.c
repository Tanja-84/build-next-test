/*
 * game.c — игровой слой: жизненный цикл, порядок тика, события, хэш, «тела» для подвижной
 * геометрии, интерполяция мира для рендера (см. bn_game.h).
 *
 * Порядок тика (фиксирован — от него зависит хэш):
 *   1. записи интерполяции: значения на начало тика (эффекты, актёры);
 *   2. игроки по возрастанию индекса: движение (bn_player_tick), оружие, предметы, «вошёл в
 *      сектор» (секреты, выход, телепорты, вода), USE (двери, выключатели);
 *   3. тела игроков (спрайты) — на позиции игроков;
 *   4. эффекты (двери, лифты, свет, вращение, поезда…) по индексу эффекта;
 *   5. актёры по возрастанию индекса слота: враги, снаряды, взрывы, предметы.
 */
#include "game_internal.h"
#include "core/bn_hash.h"
#include "world/bn_clip.h"
#include "world/bn_geom.h"
#include <string.h>

void bn_game_reset(bn_game *g)
{
    memset(g, 0, sizeof *g);
    for (int32_t i = 0; i < BN_MAXSPRITES; ++i) g->actor_of[i] = -1;
    for (int32_t i = 0; i < BN_GAME_MAX_ACTORS; ++i) g->actors[i].sprite = -1;
    for (int32_t i = 0; i < BN_GAME_MAX_ANIMS; ++i) g->anims[i].sector = -1;
    for (int32_t p = 0; p < BN_MAX_PLAYERS; ++p) { g->pl[p].last_sector = -1; g->pl[p].tp_lock = -1; }
}

void bn_game_init(bn_sim_state *s)
{
    bn_game *g = G(s);
    bn_game_reset(g);
    if (!s->world) return;
    if (!s->scripts) s->scripts = bn_scripts_active();   /* M6: враги, оружие, предметы — сценарии */
    g->active = 1;
    g->tick = s->tick;
    bn_fx_init(s);
    bn_act_init(s);
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        bn_wpn_player_init(s, &g->pl[p]);
        g->pl[p].last_sector = s->players[p].sector;
    }
    g->nevents = 0;
    g->nlerp = 0;
}

/* ---- события ---- */

void bn_g_event(bn_game *g, uint16_t type, uint16_t id, int32_t x, int32_t y, int32_t z, int32_t sprite, int32_t player)
{
    if (g->nevents >= BN_GAME_MAX_EVENTS) return;
    bn_event *e = &g->events[g->nevents++];
    e->type = type;
    e->id = id;
    e->x = x; e->y = y; e->z = z;
    e->sprite = sprite;
    e->player = player;
}

void bn_g_sound_at(bn_game *g, uint16_t snd, int32_t x, int32_t y, int32_t z)
{
    bn_g_event(g, BN_EV_SOUND, snd, x, y, z, -1, -1);
}

void bn_g_sound_sprite(bn_game *g, const bn_world *w, uint16_t snd, int32_t sprite)
{
    const bn_sprite *sp = &w->sprites[sprite];
    bn_g_event(g, BN_EV_SOUND, snd, sp->x, sp->y, sp->z, sprite, -1);
}

void bn_g_message(bn_game *g, uint16_t msg, int32_t player)
{
    bn_g_event(g, BN_EV_MESSAGE, msg, 0, 0, 0, -1, player);
}

int32_t bn_g_rand(bn_sim_state *s, int32_t lo, int32_t hi)
{
    if (hi <= lo) return lo;
    return lo + (int32_t)bn_rng_below(&s->rng, (uint32_t)(hi - lo + 1));
}

/* ---- интерполяция ---- */

void bn_g_lerp_add(bn_game *g, uint8_t kind, int32_t index, int32_t old)
{
    if (g->nlerp >= BN_GAME_MAX_LERP) return;
    bn_lerp *l = &g->lerp[g->nlerp++];
    l->kind = kind;
    l->index = index;
    l->old = old;
}

void bn_g_lerp_forget_sprite(bn_game *g, int32_t sprite)
{
    for (int32_t i = 0; i < g->nlerp; ++i)
        if (g->lerp[i].kind >= BN_LERP_SPRX && g->lerp[i].index == sprite) g->lerp[i].kind = 0;
}

static int32_t *lerp_field(bn_world *w, const bn_lerp *l)
{
    switch (l->kind) {
    case BN_LERP_CEILZ:  return &w->sectors[l->index].ceiling.z;
    case BN_LERP_FLOORZ: return &w->sectors[l->index].floor.z;
    case BN_LERP_WALLX:  return &w->walls[l->index].x;
    case BN_LERP_WALLY:  return &w->walls[l->index].y;
    case BN_LERP_SPRX:   return w->sprites[l->index].statnum == BN_STAT_FREE ? NULL : &w->sprites[l->index].x;
    case BN_LERP_SPRY:   return w->sprites[l->index].statnum == BN_STAT_FREE ? NULL : &w->sprites[l->index].y;
    case BN_LERP_SPRZ:   return w->sprites[l->index].statnum == BN_STAT_FREE ? NULL : &w->sprites[l->index].z;
    default:             return NULL;
    }
}

void bn_game_lerp_apply(bn_game *g, bn_world *w, int32_t alpha_q16)
{
    if (g->lerp_applied) return;
    for (int32_t i = 0; i < g->nlerp; ++i) {
        int32_t *f = lerp_field(w, &g->lerp[i]);
        if (!f) continue;
        const int32_t cur = *f;
        g->lerp_cur[i] = cur;
        *f = (int32_t)(g->lerp[i].old + ((((int64_t)cur - g->lerp[i].old) * alpha_q16) >> 16));
    }
    g->lerp_applied = 1;
}

void bn_game_lerp_restore(bn_game *g, bn_world *w)
{
    if (!g->lerp_applied) return;
    for (int32_t i = g->nlerp - 1; i >= 0; --i) {
        int32_t *f = lerp_field(w, &g->lerp[i]);
        if (f) *f = g->lerp_cur[i];
    }
    g->lerp_applied = 0;
}

/* ---- тела ---- */

int32_t bn_g_bodies(bn_sim_state *s, bn_g_body *out, int32_t max)
{
    int32_t n = 0;
    for (uint32_t p = 0; p < s->nplayers && n < max; ++p) {
        bn_player *pl = &s->players[p];
        if (pl->sector < 0) continue;
        bn_g_body *b = &out[n++];
        b->player = (int32_t)p;
        b->actor = -1;
        b->x_q8 = &pl->x_q8;
        b->y_q8 = &pl->y_q8;
        b->z_q8 = &pl->z_q8;
        b->sector = &pl->sector;
        b->radius = s->tuning.radius;
        b->height = pl->height;
        b->on_ground = (pl->flags & BN_PL_ON_GROUND) != 0;
    }
    n += bn_act_bodies(s, out + n, max - n);
    return n;
}

void bn_g_body_sync(bn_sim_state *s, bn_g_body *b)
{
    bn_world *w = s->world;
    const bn_coord x = (bn_coord)(*b->x_q8 >> 8), y = (bn_coord)(*b->y_q8 >> 8);
    const bn_coord zmid = (bn_coord)(*b->z_q8 >> 8) - b->height / 2;
    int32_t sect = bn_updatesector_z(w, x, y, zmid, *b->sector);
    if (sect < 0) sect = bn_updatesector(w, x, y, *b->sector);
    if (b->player >= 0) {
        if (sect >= 0) *b->sector = sect;
    } else {
        bn_act_body_moved(s, b->actor, sect);
    }
}

int bn_g_body_touches(const bn_world *w, const bn_g_body *b, int32_t sect)
{
    const bn_coord x = (bn_coord)(*b->x_q8 >> 8), y = (bn_coord)(*b->y_q8 >> 8);
    if (*b->sector == sect || bn_inside(w, x, y, sect)) return 1;
    const bn_bbox *bb = &w->sect_bbox[sect];
    if (x < bb->x0 - b->radius || x > bb->x1 + b->radius || y < bb->y0 - b->radius || y > bb->y1 + b->radius) return 0;
    const int64_t r2 = ((int64_t)b->radius << 8) * ((int64_t)b->radius << 8);
    const bn_sector *sec = &w->sectors[sect];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
        if (bn_clip_dist2_to_wall(w, i, *b->x_q8, *b->y_q8) < r2) return 1;
    return 0;
}

static void body_to_clip(const bn_g_body *b, int32_t ignore, bn_body_pos *bp, bn_body *body)
{
    const int32_t feet = (int32_t)(*b->z_q8 >> 8);
    bp->x_q8 = *b->x_q8;
    bp->y_q8 = *b->y_q8;
    bp->zbot = feet;
    bp->ztop = feet - b->height;
    bp->sector = *b->sector;
    body->radius = b->radius;
    body->step = 64 * 16;
    body->mask = BN_CLIP_BLOCK;
    body->ignore_sprite = ignore;
}

int bn_g_body_push(bn_sim_state *s, bn_g_body *b)
{
    bn_body_pos bp;
    bn_body body;
    body_to_clip(b, -1, &bp, &body);
    const int r = bn_pushmove(s->world, &bp, &body);
    *b->x_q8 = bp.x_q8;
    *b->y_q8 = bp.y_q8;
    bn_g_body_sync(s, b);
    return r;
}

void bn_g_body_slide(bn_sim_state *s, bn_g_body *b, int64_t dx_q8, int64_t dy_q8)
{
    bn_body_pos bp;
    bn_body body;
    body_to_clip(b, -1, &bp, &body);
    bn_clipmove(s->world, &bp, dx_q8, dy_q8, &body, NULL);
    *b->x_q8 = bp.x_q8;
    *b->y_q8 = bp.y_q8;
    if (b->player >= 0) *b->sector = bp.sector;
    bn_g_body_sync(s, b);
}

/* ---- тик ---- */

void bn_game_tick(bn_sim_state *s, const bn_input inputs[BN_MAX_PLAYERS])
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    if (!g->active || !w) return;
    g->tick = s->tick;
    g->nevents = 0;
    g->nlerp = 0;
    g->lerp_applied = 0;
    bn_fx_lerp_begin(s);
    bn_act_lerp_begin(s);

    for (uint32_t p = 0; p < s->nplayers; ++p) {
        bn_player *pl = &s->players[p];
        bn_pgame *pg = &g->pl[p];
        const uint32_t btn = inputs[p].buttons, pressed = btn & ~pg->prev_buttons;
        pg->prev_buttons = btn;
        if (pg->hurt > 0) pg->hurt--;
        if (pg->bonus > 0) pg->bonus--;
        if (pg->quake > 0) pg->quake--;
        if (pg->dead) {
            bn_wpn_dead_tick(s, (int32_t)p, &inputs[p], pressed);
            continue;
        }
        bn_player_tick(pl, w, &s->tuning, &inputs[p]);
        bn_act_player_body(s, (int32_t)p);      /* следующий игрок видит тело уже здесь */
        bn_fx_player_sectors(s, (int32_t)p, pressed, btn);
        bn_wpn_player_tick(s, (int32_t)p, &inputs[p], pressed);
        pg->last_sector = pl->sector;
    }
    bn_act_player_bodies(s);
    bn_fx_tick(s);
    bn_act_tick(s);
}

uint64_t bn_game_hash(uint64_t h, const bn_game *g)
{
    if (!g->active) return h;
    for (int32_t p = 0; p < BN_MAX_PLAYERS; ++p) {
        const bn_pgame *pg = &g->pl[p];
        h = bn_hash_u32(h, (uint32_t)pg->health);
        h = bn_hash_u32(h, (uint32_t)pg->armor);
        for (int32_t k = 0; k < BN_WPN_MAX; ++k) h = bn_hash_u32(h, (uint32_t)pg->ammo[k]);
        h = bn_hash_u32(h, pg->weapons);
        h = bn_hash_u32(h, (uint32_t)pg->weapon);
        h = bn_hash_u32(h, (uint32_t)pg->fire_timer);
        h = bn_hash_u32(h, (uint32_t)pg->fire_anim);
        h = bn_hash_u32(h, pg->keys);
        h = bn_hash_u32(h, (uint32_t)pg->dead);
        h = bn_hash_u32(h, (uint32_t)pg->hurt);
        h = bn_hash_u32(h, (uint32_t)pg->bonus);
        h = bn_hash_u32(h, (uint32_t)pg->quake);
        h = bn_hash_u32(h, (uint32_t)pg->last_sector);
        h = bn_hash_u32(h, (uint32_t)pg->tp_lock);
        h = bn_hash_u32(h, (uint32_t)pg->kills);
        h = bn_hash_u32(h, (uint32_t)pg->secrets);
        h = bn_hash_u32(h, pg->prev_buttons);
    }
    h = bn_act_hash(h, g);
    h = bn_fx_hash(h, g);
    h = bn_hash_u32(h, (uint32_t)g->kills_total);
    h = bn_hash_u32(h, (uint32_t)g->secrets_total);
    h = bn_hash_u32(h, g->level_done);
    h = bn_hash_u32(h, (uint32_t)g->restart);
    return h;
}

int bn_game_is_enemy(const bn_actor *a) { return a->sprite >= 0 && bn_act_is_enemy(a->kind); }
int32_t bn_game_enemy_def(const bn_actor *a) { return bn_game_is_enemy(a) ? (int32_t)a->kind - BN_ACT_ENEMY0 : -1; }

void bn_game_activate(bn_sim_state *s, int32_t channel, int32_t player)
{
    if (G(s)->active) bn_fx_activate(s, channel, player);
}

int bn_game_operate_sector(bn_sim_state *s, int32_t sector, int32_t player)
{
    return G(s)->active ? bn_fx_operate_sector(s, sector, player, 1) : 0;
}
