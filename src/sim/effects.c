/*
 * effects.c — эффекторы и теги секторов (M5, spec v2 §3.5; смысл тегов — docs/formats/TAGS.md).
 *
 * Двери и лифты (ST 16–22) — аниматоры на ceiling.z / floor.z (как animateptr в Build).
 * Подвижная геометрия (распашные и раздвижные двери, вращение, поезда) двигает «вершины»:
 * для каждой точки сектора-острова запоминаются все стены, которые в ней начинаются
 * (bn_vertex_walls, как dragpoint), и их исходные координаты. Положение всегда считается от
 * исходного (поворот на полный угол, сдвиг на полный вектор) — ошибка не накапливается.
 * Тела на движущемся полу едут вместе с ним; тела, которых задела стена, выталкиваются
 * (bn_pushmove); дверь, которой мешает тело, поворачивает назад.
 *
 * Факты об оригинале (что делает SE N, какие ST бывают) — BUILD-REFERENCE §7.5–7.7. Код и
 * точное поведение — свои (ADR-0001).
 */
#include "game_internal.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "world/bn_geom.h"
#include "world/bn_clip.h"
#include <string.h>

#define Z16(u)            ((u) * 16)
#define DOOR_SPEED        (Z16(1024) / 60)      /* Z за тик: 1024 единицы в секунду */
#define LIFT_SPEED        (Z16(512) / 60)
#define AUTOCLOSE_TICKS   240
#define BUILD_DEG(b)      ((int64_t)(b) * (1 << 21))   /* единицы угла Build (2048 = 360°) → BAM; без сдвига отрицательных (UB) */
#define MAX_BODIES        64
#define DEFAULT_DARK      16
#define DEFAULT_FLASH     10                      /* SE 4: насколько ярче вспышка зажигания */

/* ---- мелочи ---- */

static int32_t approach32(int32_t v, int32_t target, int32_t step)
{
    if (v < target) return (int64_t)v + step < target ? v + step : target;
    if (v > target) return (int64_t)v - step > target ? v - step : target;
    return v;
}

static void sector_center(const bn_world *w, int32_t s, int32_t *x, int32_t *y)
{
    const bn_bbox *b = &w->sect_bbox[s];
    *x = (int32_t)(((int64_t)b->x0 + b->x1) / 2);
    *y = (int32_t)(((int64_t)b->y0 + b->y1) / 2);
}

static void sound_sector(bn_sim_state *s, uint16_t snd, int32_t sect)
{
    int32_t x, y;
    sector_center(s->world, sect, &x, &y);
    bn_g_sound_at(G(s), snd, x, y, s->world->sectors[sect].floor.z);
}

static int32_t fx_new(bn_game *g, uint8_t type, int32_t sector, int32_t sprite, int16_t channel)
{
    if (g->nfx >= BN_GAME_MAX_FX) { g->overflow++; return -1; }
    bn_fx *f = &g->fx[g->nfx];
    memset(f, 0, sizeof *f);
    f->type = type;
    f->sector = sector;
    f->sprite = sprite;
    f->channel = channel;
    f->link = -1;
    f->vfirst = g->nmverts;
    f->sfirst = g->nmsect;
    return g->nfx++;
}

static int32_t fx_of_sector(const bn_game *g, int32_t sector, uint8_t type)
{
    for (int32_t i = 0; i < g->nfx; ++i)
        if (g->fx[i].sector == sector && g->fx[i].type == type) return i;
    return -1;
}

/* ---- аниматоры ---- */

static int32_t anim_set(bn_game *g, int32_t sect, int32_t plane, int32_t z_now, int32_t goal, int32_t vel, int32_t fx)
{
    int32_t free_slot = -1;
    for (int32_t i = 0; i < BN_GAME_MAX_ANIMS; ++i) {
        bn_anim *a = &g->anims[i];
        if (a->sector == sect && a->plane == plane) { a->goal = goal; a->vel = vel; a->fx = fx; return i; }
        if (a->sector < 0 && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) { g->overflow++; return -1; }
    bn_anim *a = &g->anims[free_slot];
    /* новый аниматор в середине тика: значение на начало тика — текущее */
    bn_g_lerp_add(g, plane ? BN_LERP_FLOORZ : BN_LERP_CEILZ, sect, z_now);
    a->sector = sect;
    a->plane = plane;
    a->goal = goal;
    a->vel = vel;
    a->fx = fx;
    return free_slot;
}

static int anim_busy(const bn_game *g, int32_t fx)
{
    for (int32_t i = 0; i < BN_GAME_MAX_ANIMS; ++i)
        if (g->anims[i].sector >= 0 && g->anims[i].fx == fx) return 1;
    return 0;
}

static void door_reverse(bn_sim_state *s, int32_t fi);

/* Тела, которые не дадут плоскости сектора сдвинуться на dz: потолок упрётся в голову
 * или пол поднимет тело в потолок. */
static int plane_blocked(bn_sim_state *s, const bn_g_body *bodies, int32_t nb, int32_t sect, int32_t plane, int32_t nz)
{
    const bn_sector *sec = &s->world->sectors[sect];
    for (int32_t k = 0; k < nb; ++k) {
        const bn_g_body *b = &bodies[k];
        if (!bn_g_body_touches(s->world, b, sect)) continue;
        const int32_t feet = (int32_t)(*b->z_q8 >> 8), top = feet - b->height;
        if (plane == 0 && nz > sec->ceiling.z && top < nz + Z16(4)) return 1;
        if (plane == 1 && nz < sec->floor.z && feet > nz && nz - b->height < sec->ceiling.z + Z16(4)) return 1;
    }
    return 0;
}

static void anims_tick(bn_sim_state *s)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_g_body bodies[MAX_BODIES];
    const int32_t nb = bn_g_bodies(s, bodies, MAX_BODIES);
    for (int32_t i = 0; i < BN_GAME_MAX_ANIMS; ++i) {
        bn_anim *a = &g->anims[i];
        if (a->sector < 0) continue;
        bn_sector *sec = &w->sectors[a->sector];
        int32_t *z = a->plane ? &sec->floor.z : &sec->ceiling.z;
        const int32_t nz = approach32(*z, a->goal, a->vel), dz = nz - *z;
        if (dz != 0 && a->fx >= 0 && plane_blocked(s, bodies, nb, a->sector, a->plane, nz)) {
            door_reverse(s, a->fx);
            continue;
        }
        if (a->plane == 1 && dz != 0) {
            /* тела, стоящие на этом полу, едут вместе с ним */
            for (int32_t k = 0; k < nb; ++k) {
                bn_g_body *b = &bodies[k];
                if (*b->sector != a->sector) continue;
                const int32_t feet = (int32_t)(*b->z_q8 >> 8);
                if (feet < *z - Z16(2) || feet > *z + Z16(2)) continue;
                *b->z_q8 += bn_shl64(dz, 8);
            }
        }
        *z = nz;
        if (nz == a->goal) a->sector = -1;
    }
}

/* ---- свет ---- */

static void apply_light(bn_sim_state *s, int32_t sect, int32_t delta)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_sector *sec = &w->sectors[sect];
    sec->ceiling.shade = (int8_t)bn_clamp32(g->sect_shade0[sect][0] + delta, -127, 127);
    sec->floor.shade = (int8_t)bn_clamp32(g->sect_shade0[sect][1] + delta, -127, 127);
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
        w->walls[i].shade = (int8_t)bn_clamp32(g->wall_shade0[i] + delta, -127, 127);
}

/* ---- вершины подвижной геометрии ---- */

static void add_sect(bn_game *g, bn_fx *f, int32_t sect)
{
    for (int32_t i = f->sfirst; i < f->sfirst + f->scount; ++i) if (g->msect[i] == sect) return;
    if (g->nmsect >= BN_GAME_MAX_MSECT) { g->overflow++; return; }
    g->msect[g->nmsect++] = sect;
    f->scount++;
}

/* Все вершины сектора sect: стены, которые в них начинаются (и сектора этих стен). */
static void collect_verts(bn_sim_state *s, int32_t fi, int32_t sect)
{
    bn_game *g = G(s);
    const bn_world *w = s->world;
    bn_fx *f = &g->fx[fi];
    const bn_sector *sec = &w->sectors[sect];
    f->vfirst = g->nmverts;
    f->vcount = 0;
    f->sfirst = g->nmsect;
    f->scount = 0;
    add_sect(g, f, sect);
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        int32_t vw[32];
        const int32_t n = bn_vertex_walls(w, i, vw, 32);
        for (int32_t k = 0; k < n; ++k) {
            int dup = 0;
            for (int32_t j = f->vfirst; j < f->vfirst + f->vcount; ++j) if (g->mverts[j].wall == vw[k]) { dup = 1; break; }
            if (dup) continue;
            if (g->nmverts >= BN_GAME_MAX_MVERTS) { g->overflow++; return; }
            bn_mvert *m = &g->mverts[g->nmverts++];
            m->wall = vw[k];
            m->x0 = w->walls[vw[k]].x;
            m->y0 = w->walls[vw[k]].y;
            f->vcount++;
            add_sect(g, f, w->wall_sect[vw[k]]);
        }
    }
}

/* Поставить вершины эффекта: поворот на ang (BAM) вокруг pivot, затем сдвиг (dx, dy) Q8. */
static void place_verts(bn_sim_state *s, const bn_fx *f, uint32_t ang, int64_t dx_q8, int64_t dy_q8)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    const int64_t c = bn_cos_lerp(ang), sn = bn_sin_lerp(ang);
    for (int32_t j = f->vfirst; j < f->vfirst + f->vcount; ++j) {
        const bn_mvert *m = &g->mverts[j];
        int64_t x = m->x0, y = m->y0;
        if (ang) {
            const int64_t rx = x - f->pivot_x, ry = y - f->pivot_y;
            x = f->pivot_x + ((rx * c - ry * sn + ((int64_t)1 << 29)) >> 30);
            y = f->pivot_y + ((rx * sn + ry * c + ((int64_t)1 << 29)) >> 30);
        }
        x += (dx_q8 + 128) >> 8;
        y += (dy_q8 + 128) >> 8;
        w->walls[m->wall].x = (bn_coord)x;
        w->walls[m->wall].y = (bn_coord)y;
    }
    for (int32_t j = f->sfirst; j < f->sfirst + f->scount; ++j) bn_world_sector_moved(w, g->msect[j]);
}

static void lerp_verts(bn_game *g, const bn_world *w, const bn_fx *f)
{
    for (int32_t j = f->vfirst; j < f->vfirst + f->vcount; ++j) {
        const int32_t wi = g->mverts[j].wall;
        bn_g_lerp_add(g, BN_LERP_WALLX, wi, w->walls[wi].x);
        bn_g_lerp_add(g, BN_LERP_WALLY, wi, w->walls[wi].y);
    }
}

static int is_body_sprite(const bn_game *g, int32_t sp)
{
    const int32_t a = g->actor_of[sp];
    return a >= 0 && bn_act_is_body(g->actors[a].kind);
}

/* Локаторы — точки маршрута, они стоят на месте; тела везёт carry_and_push. Маркеры
 * эффекторов принадлежат своему сектору и едут с ним. */
static int is_marker_or_body(const bn_game *g, const bn_world *w, int32_t sp)
{
    return w->sprites[sp].statnum == BN_STAT_LOCATOR || is_body_sprite(g, sp);
}

/* Спрайты (не тела) в секторе sect — вместе с сектором: сдвиг и поворот на дельту. */
static void carry_sprites(bn_sim_state *s, int32_t sect, uint32_t dang, int32_t px, int32_t py, int64_t dx_q8, int64_t dy_q8)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    const int64_t c = bn_cos_lerp(dang), sn = bn_sin_lerp(dang);
    for (int32_t j = w->head_sect[sect]; j >= 0; j = w->next_sect[j]) {
        if (is_marker_or_body(g, w, j)) continue;
        bn_sprite *sp = &w->sprites[j];
        int64_t x = sp->x, y = sp->y;
        if (dang) {
            const int64_t rx = x - px, ry = y - py;
            x = px + ((rx * c - ry * sn + ((int64_t)1 << 29)) >> 30);
            y = py + ((rx * sn + ry * c + ((int64_t)1 << 29)) >> 30);
            sp->ang += dang;
        }
        sp->x = (bn_coord)(x + ((dx_q8 + 128) >> 8));
        sp->y = (bn_coord)(y + ((dy_q8 + 128) >> 8));
    }
}

static void lerp_sprites(bn_game *g, const bn_world *w, int32_t sect)
{
    for (int32_t j = w->head_sect[sect]; j >= 0; j = w->next_sect[j]) {
        if (is_marker_or_body(g, w, j)) continue;
        bn_g_lerp_add(g, BN_LERP_SPRX, j, w->sprites[j].x);
        bn_g_lerp_add(g, BN_LERP_SPRY, j, w->sprites[j].y);
    }
}

/* Тела в секторе sect едут вместе с ним (поворот на dang вокруг p и сдвиг), остальные тела
 * рядом выталкиваются. 1 — кто-то зажат. */
static int carry_and_push(bn_sim_state *s, const bn_fx *f, int32_t sect, uint32_t dang, int64_t dx_q8, int64_t dy_q8)
{
    bn_g_body bodies[MAX_BODIES];
    const int32_t nb = bn_g_bodies(s, bodies, MAX_BODIES);
    const int64_t c = bn_cos_lerp(dang), sn = bn_sin_lerp(dang);
    int stuck = 0;
    for (int32_t k = 0; k < nb; ++k) {
        bn_g_body *b = &bodies[k];
        if (sect >= 0 && *b->sector == sect) {
            int64_t x = *b->x_q8, y = *b->y_q8;
            if (dang) {
                const int64_t rx = x - bn_shl64(f->pivot_x, 8), ry = y - bn_shl64(f->pivot_y, 8);
                x = bn_shl64(f->pivot_x, 8) + ((rx * (c >> 8) - ry * (sn >> 8)) >> 22);
                y = bn_shl64(f->pivot_y, 8) + ((rx * (sn >> 8) + ry * (c >> 8)) >> 22);
            }
            *b->x_q8 = x + dx_q8;
            *b->y_q8 = y + dy_q8;
            bn_g_body_sync(s, b);
            if (bn_g_body_push(s, b) < 0) stuck = 1;
            continue;
        }
        int near = 0;
        for (int32_t j = f->sfirst; j < f->sfirst + f->scount && !near; ++j)
            near = bn_g_body_touches(s->world, b, G(s)->msect[j]);
        if (near && bn_g_body_push(s, b) < 0) stuck = 1;
    }
    return stuck;
}

/* ---- двери и лифты на аниматорах ---- */

static int is_lift(int32_t lotag) { return lotag >= BN_ST_PLAT_DOWN && lotag <= BN_ST_LIFT_UP; }

static void door_init(bn_sim_state *s, int32_t sect)
{
    bn_world *w = s->world;
    bn_sector *sec = &w->sectors[sect];
    const int32_t fi = fx_new(G(s), BN_FX_DOOR, sect, -1, sec->hitag);
    if (fi < 0) return;
    bn_fx *f = &G(s)->fx[fi];
    const int32_t c = sec->ceiling.z, fl = sec->floor.z;
    f->p0 = c; f->p1 = fl; f->p2 = c; f->p3 = fl;
    f->key = (int16_t)(sec->extra & (int32_t)(BN_KEY_RED | BN_KEY_BLUE));
    f->switch_only = (sec->extra & BN_DOOR_SWITCH_ONLY) != 0;
    f->speed = is_lift(sec->lotag) ? LIFT_SPEED : DOOR_SPEED;
    bn_coord z;
    switch (sec->lotag) {
    case BN_ST_DOOR_UP:
        if (bn_neighbor_z(w, sect, fl, 0, -1, &z)) f->p2 = z;
        break;
    case BN_ST_DOOR_DOWN:
        if (bn_neighbor_z(w, sect, c, 1, +1, &z)) f->p3 = z;
        break;
    case BN_ST_DOOR_SPLIT: {
        const int32_t mid = (int32_t)(((int64_t)c + fl) / 2);
        if (bn_neighbor_z(w, sect, mid, 0, -1, &z)) f->p2 = z;
        if (bn_neighbor_z(w, sect, mid, 1, +1, &z)) f->p3 = z;
        break;
    }
    case BN_ST_PLAT_DOWN:
        if (bn_neighbor_z(w, sect, fl, 1, +1, &z)) f->p3 = z;
        break;
    case BN_ST_PLAT_UP:
        if (bn_neighbor_z(w, sect, fl, 1, -1, &z) && z > c) f->p3 = z;
        break;
    case BN_ST_LIFT_DOWN:
    case BN_ST_LIFT_UP:
        if (bn_neighbor_z(w, sect, fl, 1, sec->lotag == BN_ST_LIFT_DOWN ? +1 : -1, &z)) { f->p3 = z; f->p2 = c + (z - fl); }
        break;
    default:
        break;
    }
}

static void door_start(bn_sim_state *s, int32_t fi, int open)
{
    bn_game *g = G(s);
    bn_fx *f = &g->fx[fi];
    const int32_t lotag = s->world->sectors[f->sector].lotag;
    f->state = open ? BN_DS_OPENING : BN_DS_CLOSING;
    f->timer = 0;
    const int32_t cz = open ? f->p2 : f->p0, fz = open ? f->p3 : f->p1;
    if (f->type == BN_FX_DOOR) {
        const int moves_ceil = lotag == BN_ST_DOOR_UP || lotag == BN_ST_DOOR_SPLIT || lotag == BN_ST_LIFT_DOWN || lotag == BN_ST_LIFT_UP;
        const int moves_floor = lotag != BN_ST_DOOR_UP;
        const bn_sector *sec = &s->world->sectors[f->sector];
        if (moves_ceil) anim_set(g, f->sector, 0, sec->ceiling.z, cz, f->speed, fi);
        if (moves_floor) anim_set(g, f->sector, 1, sec->floor.z, fz, f->speed, fi);
    } else {
        if (f->pos == f->goal) lerp_verts(g, s->world, f);     /* тронулась в середине тика */
        f->goal = open ? f->p0 : 0;
    }
    sound_sector(s, is_lift(lotag) ? BN_SND_LIFT_MOVE : BN_SND_DOOR_MOVE, f->sector);
}

static void door_reverse(bn_sim_state *s, int32_t fi)
{
    bn_fx *f = &G(s)->fx[fi];
    if (f->type == BN_FX_DOOR || f->type == BN_FX_SWING || f->type == BN_FX_SLIDE) {
        if (f->state == BN_DS_CLOSING) door_start(s, fi, 1);
        else if (f->state == BN_DS_OPENING && is_lift(s->world->sectors[f->sector].lotag)) door_start(s, fi, 0);
    }
}

static void door_toggle(bn_sim_state *s, int32_t fi)
{
    const bn_fx *f = &G(s)->fx[fi];
    door_start(s, fi, f->state == BN_DS_CLOSED || f->state == BN_DS_CLOSING);
}

/* Дверь дошла: открыта или закрыта; автозакрытие. */
static void door_tick(bn_sim_state *s, int32_t fi)
{
    bn_fx *f = &G(s)->fx[fi];
    if (f->state == BN_DS_OPENING || f->state == BN_DS_CLOSING) {
        const int moving = f->type == BN_FX_DOOR ? anim_busy(G(s), fi) : f->pos != f->goal;
        if (!moving) {
            f->state = f->state == BN_DS_OPENING ? BN_DS_OPEN : BN_DS_CLOSED;
            f->timer = 0;
            sound_sector(s, BN_SND_DOOR_STOP, f->sector);
        }
    } else if (f->state == BN_DS_OPEN && f->delay > 0) {
        if (++f->timer >= f->delay) door_start(s, fi, 0);
    }
}

/* распашная (поворот) и раздвижная (сдвиг) двери */
static void moving_door_tick(bn_sim_state *s, int32_t fi)
{
    bn_fx *f = &G(s)->fx[fi];
    if (f->pos != f->goal) {
        const int32_t old = f->pos;
        f->pos = approach32(f->pos, f->goal, f->speed);
        const uint32_t ang = f->type == BN_FX_SWING ? (uint32_t)f->pos : 0u;
        const int64_t dx = f->type == BN_FX_SLIDE ? ((int64_t)f->pos * f->dir_x) >> 6 : 0;   /* Q8 */
        const int64_t dy = f->type == BN_FX_SLIDE ? ((int64_t)f->pos * f->dir_y) >> 6 : 0;
        const uint32_t oa = f->type == BN_FX_SWING ? (uint32_t)old : 0u;
        const int64_t ox = f->type == BN_FX_SLIDE ? ((int64_t)old * f->dir_x) >> 6 : 0;
        const int64_t oy = f->type == BN_FX_SLIDE ? ((int64_t)old * f->dir_y) >> 6 : 0;
        place_verts(s, f, ang, dx, dy);
        if (carry_and_push(s, f, -1, 0, 0, 0)) {
            /* тело мешает: вернуть шаг и повернуть назад */
            f->pos = old;
            place_verts(s, f, oa, ox, oy);
            door_reverse(s, fi);
        } else {
            /* маркеры створки — вместе с ней */
            carry_sprites(s, f->sector, ang - oa, f->pivot_x, f->pivot_y,
                          bn_shl64(((dx + 128) >> 8) - ((ox + 128) >> 8), 8), bn_shl64(((dy + 128) >> 8) - ((oy + 128) >> 8), 8));
        }
    }
    door_tick(s, fi);
}

/* ---- вращение и поезд ---- */

static void rotate_tick(bn_sim_state *s, int32_t fi)
{
    bn_fx *f = &G(s)->fx[fi];
    if (f->flags & BN_FXF_OFF) return;
    const uint32_t old = (uint32_t)f->pos, nw = old + (uint32_t)f->speed;
    f->pos = (int32_t)nw;
    place_verts(s, f, nw, 0, 0);
    carry_sprites(s, f->sector, (uint32_t)f->speed, f->pivot_x, f->pivot_y, 0, 0);
    carry_and_push(s, f, f->sector, (uint32_t)f->speed, 0, 0);
}

static int32_t find_locator(const bn_world *w, int16_t channel, int32_t order)
{
    for (int32_t j = w->head_stat[BN_STAT_LOCATOR]; j >= 0; j = w->next_stat[j])
        if (w->sprites[j].hitag == channel && w->sprites[j].lotag == order) return j;
    return -1;
}

static void train_tick(bn_sim_state *s, int32_t fi)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_fx *f = &g->fx[fi];
    if ((f->flags & BN_FXF_OFF) || f->p1 <= 0) return;
    if (f->timer > 0) { f->timer--; return; }
    const int32_t loc = find_locator(w, f->channel, f->p0);
    if (loc < 0) { f->p0 = 0; return; }
    const int64_t tx = bn_shl64((int64_t)w->sprites[loc].x - f->pivot_x, 8), ty = bn_shl64((int64_t)w->sprites[loc].y - f->pivot_y, 8);
    const int64_t ex = tx - f->dx, ey = ty - f->dy;
    const int64_t len = (int64_t)bn_isqrt64((uint64_t)(ex * ex + ey * ey));
    int64_t mx = ex, my = ey;
    if (len > f->speed) { mx = bn_muldiv64(ex, f->speed, len); my = bn_muldiv64(ey, f->speed, len); }
    else {
        f->timer = w->sprites[loc].extra > 0 ? w->sprites[loc].extra : 90;
        f->p0 = (f->p0 + 1) % f->p1;
    }
    const int32_t ndx = f->dx + (int32_t)mx, ndy = f->dy + (int32_t)my;
    /* двигатель и вагоны того же канала: тот же сдвиг */
    for (int32_t i = 0; i < g->nfx; ++i) {
        bn_fx *c = &g->fx[i];
        if (i != fi && !(c->type == BN_FX_TRAIN_CAR && c->channel == f->channel)) continue;
        const int64_t odx = c->dx, ody = c->dy;
        c->dx = ndx;
        c->dy = ndy;
        place_verts(s, c, 0, c->dx, c->dy);
        const int64_t sx = ((c->dx + 128) >> 8) - ((odx + 128) >> 8), sy = ((c->dy + 128) >> 8) - ((ody + 128) >> 8);
        carry_sprites(s, c->sector, 0, 0, 0, bn_shl64(sx, 8), bn_shl64(sy, 8));
        carry_and_push(s, c, c->sector, 0, c->dx - odx, c->dy - ody);
    }
    /* локаторы стоят на месте: если поезд уехал из-под локатора — сектор по точке */
    for (int32_t j = w->head_stat[BN_STAT_LOCATOR]; j >= 0; j = w->next_stat[j]) {
        bn_sprite *sp = &w->sprites[j];
        if (sp->hitag != f->channel || bn_inside(w, sp->x, sp->y, sp->sectnum)) continue;
        const int32_t ns = bn_updatesector(w, sp->x, sp->y, sp->sectnum);
        if (ns >= 0) bn_sprite_change_sect(w, j, ns);
    }
    if (len > 0 && f->timer == 0 && (g->tick & 63) == 0) sound_sector(s, BN_SND_TRAIN, f->sector);
}

/* ---- прочие эффекты ---- */

static void quake_tick(bn_sim_state *s, int32_t fi)
{
    bn_fx *f = &G(s)->fx[fi];
    if (f->timer <= 0) return;
    bn_sector *sec = &s->world->sectors[f->sector];
    f->timer--;
    const int32_t nz = f->timer > 0 ? f->p1 + bn_g_rand(s, -f->p2, f->p2) : f->p1;
    const int32_t dz = nz - sec->floor.z;
    bn_g_body bodies[MAX_BODIES];
    const int32_t nb = bn_g_bodies(s, bodies, MAX_BODIES);
    for (int32_t k = 0; k < nb; ++k) {
        bn_g_body *b = &bodies[k];
        if (*b->sector == f->sector && b->on_ground) *b->z_q8 += bn_shl64(dz, 8);
    }
    sec->floor.z = nz;
    int32_t cx, cy;
    sector_center(s->world, f->sector, &cx, &cy);
    for (uint32_t p = 0; p < s->nplayers; ++p) {
        const int64_t dx = (s->players[p].x_q8 >> 8) - cx, dy = (s->players[p].y_q8 >> 8) - cy;
        if (dx * dx + dy * dy < (int64_t)8192 * 8192 && G(s)->pl[p].quake < 4) G(s)->pl[p].quake = 4;
    }
}

/* SE 4 — лампа дневного света со стартером. Горит ровно, потом гаснет; стартер замыкается
 * («клац»), концы трубки тлеют; стартер размыкается — трубка коротко вспыхивает и гаснет снова;
 * с последней попытки зажигается — вспышка ярче обычного («дзынь») — и горит ровно.
 * p0 — насколько темнее без света, p1 — насколько ярче вспышка, p2 — неудачных попыток осталось. */
enum { FL_LIT = 0, FL_OFF, FL_PREHEAT, FL_BLINK, FL_IGNITE, FL_SETTLE };

static void flicker_tick(bn_sim_state *s, int32_t fi)
{
    bn_fx *f = &G(s)->fx[fi];
    if (f->flags & BN_FXF_OFF) return;
    if (--f->timer > 0) return;
    int32_t light;
    switch (f->state) {
    case FL_LIT:                                   /* погасла */
        f->state = FL_OFF;
        f->timer = bn_g_rand(s, 20, 70);
        f->p2 = bn_g_rand(s, 1, 3);
        light = f->p0;
        break;
    case FL_OFF:                                   /* стартер замкнулся: щелчок, концы тлеют */
        f->state = FL_PREHEAT;
        f->timer = bn_g_rand(s, 10, 24);
        light = f->p0 * 2 / 3;
        sound_sector(s, BN_SND_STARTER, f->sector);
        break;
    case FL_PREHEAT:                               /* стартер разомкнулся: удар напряжения */
        if (f->p2 > 0) {
            f->p2--;
            f->state = FL_BLINK;
            f->timer = bn_g_rand(s, 2, 4);
            light = -f->p1 / 2;
        } else {
            f->state = FL_IGNITE;
            f->timer = bn_g_rand(s, 5, 8);
            light = -f->p1;
            sound_sector(s, BN_SND_TUBE_ON, f->sector);
        }
        break;
    case FL_BLINK:                                 /* не зажглась: снова темно, ещё попытка */
        f->state = FL_OFF;
        f->timer = bn_g_rand(s, 6, 16);
        light = f->p0;
        break;
    case FL_IGNITE:                                /* вспышка спадает */
        f->state = FL_SETTLE;
        f->timer = 4;
        light = -f->p1 / 3;
        break;
    default:                                       /* ровный свет */
        f->state = FL_LIT;
        f->timer = bn_g_rand(s, 120, 420);
        light = 0;
        break;
    }
    f->flags = (uint16_t)(light > 0 ? (f->flags | BN_FXF_DARK) : (f->flags & ~BN_FXF_DARK));
    apply_light(s, f->sector, light);
}

static void conveyor_tick(bn_sim_state *s, int32_t fi)
{
    bn_fx *f = &G(s)->fx[fi];
    if (f->flags & BN_FXF_OFF) return;
    bn_sector *sec = &s->world->sectors[f->sector];
    const int64_t vx = ((int64_t)f->speed * f->dir_x) >> 14, vy = ((int64_t)f->speed * f->dir_y) >> 14;   /* Q8 за тик */
    f->pos += f->speed;
    /* текстура пола: 1 тексель = 16 единиц (Q8 → 8.8 текселей) */
    sec->floor.xpan = (uint16_t)(sec->floor.xpan - (uint16_t)(vx / 16));
    sec->floor.ypan = (uint16_t)(sec->floor.ypan - (uint16_t)(vy / 16));
    bn_g_body bodies[MAX_BODIES];
    const int32_t nb = bn_g_bodies(s, bodies, MAX_BODIES);
    for (int32_t k = 0; k < nb; ++k) {
        bn_g_body *b = &bodies[k];
        if (*b->sector != f->sector || !b->on_ground) continue;
        bn_g_body_slide(s, b, vx, vy);
    }
}

static void demolish(bn_sim_state *s, int32_t fi)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_fx *f = &g->fx[fi];
    if (f->flags & BN_FXF_DONE) return;
    f->flags |= BN_FXF_DONE;
    bn_sector *sec = &w->sectors[f->sector];
    bn_g_lerp_add(g, BN_LERP_CEILZ, f->sector, f->p2);   /* мгновенно: без интерполяции */
    sec->ceiling.z = f->p2;
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        if (w->walls[i].picnum == BN_PIC_CRACK) w->walls[i].picnum = BN_PIC_RUBBLE;
        if (w->walls[i].overpicnum == BN_PIC_CRACK) w->walls[i].overpicnum = BN_PIC_RUBBLE;
        const int32_t nw = w->walls[i].nextwall;
        if (nw >= 0 && w->walls[nw].picnum == BN_PIC_CRACK) w->walls[nw].picnum = BN_PIC_RUBBLE;
    }
    int32_t cx, cy;
    sector_center(w, f->sector, &cx, &cy);
    bn_g_sound_at(g, BN_SND_DEMOLISH, cx, cy, (sec->floor.z + f->p0) / 2);
    bn_act_spawn_debris(s, cx, cy, sec->floor.z - Z16(256), f->sector, 8);
}

/* ---- разбор карты ---- */

static void se_init(bn_sim_state *s, int32_t j)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_sprite *sp = &w->sprites[j];
    bn_sprite_change_stat(w, j, BN_STAT_EFFECT);
    sp->cstat = (uint16_t)((sp->cstat | BN_SPR_INVISIBLE) & ~(BN_SPR_BLOCK | BN_SPR_HITSCAN));
    const int32_t sect = sp->sectnum;
    int32_t fi = -1;
    switch (sp->lotag) {
    case BN_SE_ROTATE:
        fi = fx_new(g, BN_FX_ROTATE, sect, j, sp->hitag);
        if (fi >= 0) {
            g->fx[fi].speed = (int32_t)(BUILD_DEG(sp->xvel ? sp->xvel : 256) / 60);
            g->fx[fi].pivot_x = sp->x;
            g->fx[fi].pivot_y = sp->y;
            if (sp->extra & 1) g->fx[fi].flags |= BN_FXF_OFF;
        }
        break;
    case BN_SE_QUAKE:
        fi = fx_new(g, BN_FX_QUAKE, sect, j, sp->hitag);
        if (fi >= 0) {
            g->fx[fi].p0 = sp->extra > 0 ? sp->extra : 180;
            g->fx[fi].p1 = w->sectors[sect].floor.z;
            g->fx[fi].p2 = sp->xvel > 0 ? sp->xvel : Z16(8);
        }
        break;
    case BN_SE_LIGHT_SHOT:
    case BN_SE_LIGHT_FLICKER:
    case BN_SE_LIGHT_SWITCH:
        fi = fx_new(g, sp->lotag == BN_SE_LIGHT_SHOT ? BN_FX_LIGHT_SHOT : sp->lotag == BN_SE_LIGHT_FLICKER ? BN_FX_FLICKER : BN_FX_LIGHT_SWITCH,
                    sect, j, sp->hitag);
        if (fi >= 0) {
            g->fx[fi].p0 = sp->extra != 0 ? sp->extra : DEFAULT_DARK;
            if (sp->lotag == BN_SE_LIGHT_FLICKER) g->fx[fi].p1 = sp->xvel > 0 ? sp->xvel : DEFAULT_FLASH;
            g->fx[fi].timer = 1;
            if (sp->lotag == BN_SE_LIGHT_SWITCH && (sp->xvel & 1)) { g->fx[fi].flags |= BN_FXF_DARK; apply_light(s, sect, g->fx[fi].p0); }
        }
        break;
    case BN_SE_TRAIN:
    case BN_SE_TRAIN_CAR:
        fi = fx_new(g, sp->lotag == BN_SE_TRAIN ? BN_FX_TRAIN : BN_FX_TRAIN_CAR, sect, j, sp->hitag);
        if (fi >= 0) {
            g->fx[fi].speed = (int32_t)(((int64_t)(sp->xvel ? sp->xvel : 512) * 256) / 60);   /* Q8 за тик */
            g->fx[fi].pivot_x = sp->x;
            g->fx[fi].pivot_y = sp->y;
            if (sp->extra & 1) g->fx[fi].flags |= BN_FXF_OFF;
        }
        break;
    case BN_SE_TELEPORT:
    case BN_SE_TELE_EXIT:
        fi = fx_new(g, BN_FX_TELEPORT, sect, j, sp->hitag);
        if (fi >= 0 && sp->lotag == BN_SE_TELE_EXIT) g->fx[fi].flags |= BN_FXF_ONEWAY;
        break;
    case BN_SE_AUTOCLOSE: {
        for (int32_t k = 0; k < g->nfx; ++k) {
            bn_fx *f = &g->fx[k];
            if (f->sector == sect && (f->type == BN_FX_DOOR || f->type == BN_FX_SWING || f->type == BN_FX_SLIDE))
                f->delay = sp->extra > 0 ? sp->extra : AUTOCLOSE_TICKS;
        }
        break;
    }
    case BN_SE_SWING: {
        const int32_t k = fx_of_sector(g, sect, BN_FX_SWING);
        if (k >= 0) {
            g->fx[k].pivot_x = sp->x;
            g->fx[k].pivot_y = sp->y;
            g->fx[k].p0 = (int32_t)BUILD_DEG(sp->xvel ? sp->xvel : 512);
            g->fx[k].speed = (int32_t)(BUILD_DEG(512) / 45);          /* 90° за 0,75 с */
            g->fx[k].sprite = j;
        }
        break;
    }
    case BN_SE_DEMOLISH:
        fi = fx_new(g, BN_FX_DEMOLISH, sect, j, sp->hitag);
        if (fi >= 0) {
            bn_coord z = w->sectors[sect].ceiling.z;
            bn_neighbor_z(w, sect, w->sectors[sect].floor.z, 0, -1, &z);
            g->fx[fi].p0 = sp->xvel > 0 ? sp->xvel : 640;              /* радиус срабатывания */
            g->fx[fi].p2 = z;                                          /* потолок после подрыва */
        }
        break;
    case BN_SE_SLIDE: {
        const int32_t k = fx_of_sector(g, sect, BN_FX_SLIDE);
        if (k >= 0) {
            bn_fx *f = &g->fx[k];
            f->dir_x = bn_cos_lerp(sp->ang) >> 16;      /* Q14 */
            f->dir_y = bn_sin_lerp(sp->ang) >> 16;
            int32_t dist = sp->xvel;
            if (dist <= 0) {
                const bn_bbox *b = &w->sect_bbox[sect];
                const int32_t ex = b->x1 - b->x0, ey = b->y1 - b->y0;
                dist = (int32_t)((((int64_t)ex * (f->dir_x < 0 ? -f->dir_x : f->dir_x)) + ((int64_t)ey * (f->dir_y < 0 ? -f->dir_y : f->dir_y))) >> 14);
            }
            f->p0 = dist;
            f->speed = 512 / 60 + 1;
            f->sprite = j;
        }
        break;
    }
    case BN_SE_CONVEYOR:
        fi = fx_new(g, BN_FX_CONVEYOR, sect, j, sp->hitag);
        if (fi >= 0) {
            g->fx[fi].dir_x = bn_cos_lerp(sp->ang) >> 16;
            g->fx[fi].dir_y = bn_sin_lerp(sp->ang) >> 16;
            g->fx[fi].speed = (int32_t)(((int64_t)(sp->xvel ? sp->xvel : 256) * 256) / 60);
            if (sp->extra & 1) g->fx[fi].flags |= BN_FXF_OFF;
        }
        break;
    default:
        break;
    }
}

void bn_fx_init(bn_sim_state *s)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    for (int32_t i = 0; i < w->numwalls; ++i) g->wall_shade0[i] = w->walls[i].shade;
    for (int32_t i = 0; i < w->numsectors; ++i) {
        g->sect_shade0[i][0] = w->sectors[i].ceiling.shade;
        g->sect_shade0[i][1] = w->sectors[i].floor.shade;
    }
    /* секторы с тегами */
    for (int32_t i = 0; i < w->numsectors; ++i) {
        const int32_t lt = w->sectors[i].lotag;
        if ((lt >= BN_ST_PLAT_DOWN && lt <= BN_ST_DOOR_SPLIT)) door_init(s, i);
        else if (lt == BN_ST_DOOR_SWING || lt == BN_ST_DOOR_SLIDE) {
            const int32_t fi = fx_new(g, lt == BN_ST_DOOR_SWING ? BN_FX_SWING : BN_FX_SLIDE, i, -1, w->sectors[i].hitag);
            if (fi >= 0) g->fx[fi].key = (int16_t)(w->sectors[i].extra & (int32_t)(BN_KEY_RED | BN_KEY_BLUE));
        } else if (lt == BN_ST_TRANSPORT) fx_new(g, BN_FX_TRANSPORT, i, -1, w->sectors[i].hitag);
        else if (lt == BN_ST_SECRET) g->secrets_total++;
    }
    /* маркеры: эффекторы и локаторы */
    for (int32_t j = 0; j < w->sprite_hiwater; ++j) {
        bn_sprite *sp = &w->sprites[j];
        if (sp->statnum == BN_STAT_FREE) continue;
        if (sp->picnum == BN_PIC_EFFECTOR) se_init(s, j);
        else if (sp->picnum == BN_PIC_LOCATOR) {
            bn_sprite_change_stat(w, j, BN_STAT_LOCATOR);
            sp->cstat = (uint16_t)((sp->cstat | BN_SPR_INVISIBLE) & ~(BN_SPR_BLOCK | BN_SPR_HITSCAN));
        }
    }
    /* подвижная геометрия: вершины, опоры, зоны досягаемости */
    int grid_dirty = 0;
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        bn_fx *f = &g->fx[fi];
        if (f->type == BN_FX_ROTATE) {
            for (int32_t j = w->head_stat[BN_STAT_EFFECT]; j >= 0; j = w->next_stat[j])
                if (w->sprites[j].lotag == BN_SE_PIVOT && w->sprites[j].hitag == f->channel) {
                    f->pivot_x = w->sprites[j].x;
                    f->pivot_y = w->sprites[j].y;
                    break;
                }
        }
        if (f->type == BN_FX_TRAIN) {
            for (int32_t j = w->head_stat[BN_STAT_LOCATOR]; j >= 0; j = w->next_stat[j])
                if (w->sprites[j].hitag == f->channel) f->p1++;
        }
        if (f->type != BN_FX_ROTATE && f->type != BN_FX_SWING && f->type != BN_FX_SLIDE &&
            f->type != BN_FX_TRAIN && f->type != BN_FX_TRAIN_CAR) continue;
        if (f->type == BN_FX_SWING || f->type == BN_FX_SLIDE) {
            if (f->sprite < 0) continue;        /* нет SE 11 / SE 15 — дверь не двигается */
        }
        if (f->type == BN_FX_TRAIN_CAR) {
            /* вагон едет по маршруту двигателя: опорная точка — двигателя */
            for (int32_t k = 0; k < g->nfx; ++k)
                if (g->fx[k].type == BN_FX_TRAIN && g->fx[k].channel == f->channel) {
                    f->pivot_x = g->fx[k].pivot_x;
                    f->pivot_y = g->fx[k].pivot_y;
                }
        }
        collect_verts(s, fi, f->sector);
        /* зона: всё, куда сектор может дойти */
        int64_t rmax = 0;
        bn_bbox reach = w->sect_bbox[f->sector];
        for (int32_t j = f->vfirst; j < f->vfirst + f->vcount; ++j) {
            const int64_t dx = (int64_t)g->mverts[j].x0 - f->pivot_x, dy = (int64_t)g->mverts[j].y0 - f->pivot_y;
            const int64_t r = (int64_t)bn_isqrt64((uint64_t)(dx * dx + dy * dy)) + 1;
            if (r > rmax) rmax = r;
        }
        if (f->type == BN_FX_ROTATE || f->type == BN_FX_SWING) {
            const bn_bbox c = { (bn_coord)(f->pivot_x - rmax), (bn_coord)(f->pivot_y - rmax),
                                (bn_coord)(f->pivot_x + rmax), (bn_coord)(f->pivot_y + rmax) };
            reach = c;
        } else if (f->type == BN_FX_SLIDE) {
            const int32_t ex = (int32_t)(((int64_t)f->p0 * f->dir_x) >> 14), ey = (int32_t)(((int64_t)f->p0 * f->dir_y) >> 14);
            bn_bbox b = reach;
            if (ex < 0) b.x0 += ex; else b.x1 += ex;
            if (ey < 0) b.y0 += ey; else b.y1 += ey;
            reach = b;
        } else {
            const bn_bbox b0 = w->sect_bbox[f->sector];
            for (int32_t j = w->head_stat[BN_STAT_LOCATOR]; j >= 0; j = w->next_stat[j]) {
                if (w->sprites[j].hitag != f->channel) continue;
                const int32_t ox = w->sprites[j].x - f->pivot_x, oy = w->sprites[j].y - f->pivot_y;
                if (b0.x0 + ox < reach.x0) reach.x0 = b0.x0 + ox;
                if (b0.x1 + ox > reach.x1) reach.x1 = b0.x1 + ox;
                if (b0.y0 + oy < reach.y0) reach.y0 = b0.y0 + oy;
                if (b0.y1 + oy > reach.y1) reach.y1 = b0.y1 + oy;
            }
        }
        for (int32_t j = f->sfirst; j < f->sfirst + f->scount; ++j) bn_world_extend_reach(w, g->msect[j], &reach);
        grid_dirty = 1;
    }
    if (grid_dirty) bn_world_rebuild_grid(w);
    /* пары телепортов: первый другой телепорт того же канала */
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        bn_fx *f = &g->fx[fi];
        if (f->type != BN_FX_TELEPORT) continue;
        for (int32_t k = 0; k < g->nfx; ++k)
            if (k != fi && g->fx[k].type == BN_FX_TELEPORT && g->fx[k].channel == f->channel) { f->link = k; break; }
    }
}

/* ---- тик ---- */

void bn_fx_lerp_begin(bn_sim_state *s)
{
    bn_game *g = G(s);
    const bn_world *w = s->world;
    for (int32_t i = 0; i < BN_GAME_MAX_ANIMS; ++i) {
        const bn_anim *a = &g->anims[i];
        if (a->sector < 0) continue;
        const bn_sector *sec = &w->sectors[a->sector];
        bn_g_lerp_add(g, a->plane ? BN_LERP_FLOORZ : BN_LERP_CEILZ, a->sector, a->plane ? sec->floor.z : sec->ceiling.z);
    }
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        const bn_fx *f = &g->fx[fi];
        int moving = 0;
        switch (f->type) {
        case BN_FX_SWING: case BN_FX_SLIDE: moving = f->pos != f->goal; break;
        case BN_FX_ROTATE: moving = !(f->flags & BN_FXF_OFF); break;
        case BN_FX_TRAIN: case BN_FX_TRAIN_CAR: moving = 1; break;
        case BN_FX_QUAKE: if (f->timer > 0) bn_g_lerp_add(g, BN_LERP_FLOORZ, f->sector, w->sectors[f->sector].floor.z); break;
        default: break;
        }
        if (!moving) continue;
        lerp_verts(g, w, f);
        if (f->type != BN_FX_SWING && f->type != BN_FX_SLIDE) lerp_sprites(g, w, f->sector);
    }
}

void bn_fx_tick(bn_sim_state *s)
{
    bn_game *g = G(s);
    anims_tick(s);
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        switch (g->fx[fi].type) {
        case BN_FX_DOOR:      door_tick(s, fi); break;
        case BN_FX_SWING:
        case BN_FX_SLIDE:     moving_door_tick(s, fi); break;
        case BN_FX_ROTATE:    rotate_tick(s, fi); break;
        case BN_FX_TRAIN:     train_tick(s, fi); break;
        case BN_FX_QUAKE:     quake_tick(s, fi); break;
        case BN_FX_FLICKER:   flicker_tick(s, fi); break;
        case BN_FX_CONVEYOR:  conveyor_tick(s, fi); break;
        default: break;
        }
    }
}

/* ---- включение ---- */

int bn_fx_operate_sector(bn_sim_state *s, int32_t sector, int32_t player, int check_key)
{
    bn_game *g = G(s);
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        bn_fx *f = &g->fx[fi];
        if (f->sector != sector || (f->type != BN_FX_DOOR && f->type != BN_FX_SWING && f->type != BN_FX_SLIDE)) continue;
        if ((f->type == BN_FX_SWING || f->type == BN_FX_SLIDE) && f->sprite < 0) return 0;
        if (check_key && f->switch_only) {                     /* ворота открывает только выключатель */
            sound_sector(s, BN_SND_LOCKED, sector);
            return 1;
        }
        if (check_key && f->key && player >= 0 && !(g->pl[player].keys & (uint32_t)f->key)) {
            bn_g_message(g, f->key & (int16_t)BN_KEY_RED ? BN_MSG_LOCKED_RED : BN_MSG_LOCKED_BLUE, player);
            sound_sector(s, BN_SND_LOCKED, sector);
            return 1;
        }
        door_toggle(s, fi);
        return 1;
    }
    return 0;
}

void bn_fx_activate(bn_sim_state *s, int32_t channel, int32_t player)
{
    bn_game *g = G(s);
    if (channel == 0) return;
    (void)player;
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        bn_fx *f = &g->fx[fi];
        if (f->channel != channel) continue;
        switch (f->type) {
        case BN_FX_DOOR: case BN_FX_SWING: case BN_FX_SLIDE:
            if ((f->type == BN_FX_SWING || f->type == BN_FX_SLIDE) && f->sprite < 0) break;
            door_toggle(s, fi);
            break;
        case BN_FX_LIGHT_SWITCH:
            f->flags ^= BN_FXF_DARK;
            apply_light(s, f->sector, (f->flags & BN_FXF_DARK) ? f->p0 : 0);
            break;
        case BN_FX_FLICKER:
            f->flags ^= BN_FXF_OFF;
            if (f->flags & BN_FXF_OFF) {                  /* выключили: ровный свет; включат — цикл заново */
                f->flags &= ~BN_FXF_DARK;
                f->state = FL_LIT;
                f->timer = 1;
                apply_light(s, f->sector, 0);
            }
            break;
        case BN_FX_QUAKE:
            if (f->timer <= 0) sound_sector(s, BN_SND_QUAKE, f->sector);
            f->timer = f->p0;
            break;
        case BN_FX_DEMOLISH:
            demolish(s, fi);
            break;
        case BN_FX_ROTATE: case BN_FX_CONVEYOR: case BN_FX_TRAIN:
            f->flags ^= BN_FXF_OFF;
            break;
        default:
            break;
        }
    }
}

void bn_fx_lamp_broken(bn_sim_state *s, int32_t channel)
{
    bn_game *g = G(s);
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        bn_fx *f = &g->fx[fi];
        if (f->type != BN_FX_LIGHT_SHOT || f->channel != channel || (f->flags & BN_FXF_DARK)) continue;
        f->flags |= BN_FXF_DARK;
        apply_light(s, f->sector, f->p0);
    }
}

void bn_fx_explosion(bn_sim_state *s, int32_t x, int32_t y, int32_t z, int32_t radius)
{
    bn_game *g = G(s);
    const bn_world *w = s->world;
    (void)z;
    for (int32_t fi = 0; fi < g->nfx; ++fi) {
        const bn_fx *f = &g->fx[fi];
        if (f->type != BN_FX_DEMOLISH || (f->flags & BN_FXF_DONE) || f->sprite < 0) continue;
        const int64_t dx = (int64_t)w->sprites[f->sprite].x - x, dy = (int64_t)w->sprites[f->sprite].y - y;
        const int64_t r = (int64_t)radius + f->p0;
        if (dx * dx + dy * dy <= r * r) demolish(s, fi);
    }
}

/* ---- игрок и секторы: USE, телепорты, вода, секреты, выход ---- */

static int32_t teleport_fx_in(const bn_game *g, int32_t sector)
{
    for (int32_t fi = 0; fi < g->nfx; ++fi)
        if (g->fx[fi].type == BN_FX_TELEPORT && g->fx[fi].sector == sector) return fi;
    return -1;
}

static void player_teleport(bn_sim_state *s, int32_t p, int64_t x_q8, int64_t y_q8, int64_t z_q8, int32_t sector)
{
    bn_player *pl = &s->players[p];
    pl->x_q8 = x_q8;
    pl->y_q8 = y_q8;
    pl->z_q8 = z_q8;
    pl->sector = sector;
    pl->view_dz = 0;
    pl->teleports++;
}

static void use_switch(bn_sim_state *s, int32_t p, int32_t hitag, int32_t *picnum, int32_t x, int32_t y, int32_t z)
{
    if (*picnum == BN_PIC_SWITCH_OFF) *picnum = BN_PIC_SWITCH_ON;
    else if (*picnum == BN_PIC_SWITCH_ON) *picnum = BN_PIC_SWITCH_OFF;
    bn_g_sound_at(G(s), BN_SND_SWITCH, x, y, z);
    bn_fx_activate(s, hitag, p);
}

static void player_use(bn_sim_state *s, int32_t p)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_player *pl = &s->players[p];
    const int32_t here = pl->sector;
    /* транспортный лифт: USE внутри */
    if (here >= 0 && w->sectors[here].lotag == BN_ST_TRANSPORT) {
        for (int32_t i = 0; i < w->numsectors; ++i) {
            if (i == here || w->sectors[i].lotag != BN_ST_TRANSPORT || w->sectors[i].hitag != w->sectors[here].hitag) continue;
            const bn_wall *a = &w->walls[w->sectors[here].wallptr], *b = &w->walls[w->sectors[i].wallptr];
            const int64_t dz = (int64_t)w->sectors[i].floor.z - w->sectors[here].floor.z;
            player_teleport(s, p, pl->x_q8 + bn_shl64((int64_t)b->x - a->x, 8), pl->y_q8 + bn_shl64((int64_t)b->y - a->y, 8),
                            pl->z_q8 + bn_shl64(dz, 8), i);
            bn_g_sound_at(g, BN_SND_TELEPORT, b->x, b->y, w->sectors[i].floor.z);
            g->pl[p].tp_lock = i;
            return;
        }
    }
    const int32_t wl = pl->use_wall, sp = pl->use_sprite;
    const bn_coord ex = (bn_coord)(pl->x_q8 >> 8), ey = (bn_coord)(pl->y_q8 >> 8), ez = bn_player_eye_z(pl);
    if (sp >= 0 && w->sprites[sp].lotag == BN_WT_SWITCH) {
        use_switch(s, p, w->sprites[sp].hitag, &w->sprites[sp].picnum, w->sprites[sp].x, w->sprites[sp].y, w->sprites[sp].z);
        return;
    }
    if (wl >= 0 && (w->walls[wl].lotag == BN_WT_SWITCH || w->walls[wl].lotag == BN_WT_EXIT)) {
        if (w->walls[wl].lotag == BN_WT_EXIT) {
            if (!g->level_done) {
                g->level_done = g->tick + 1;
                bn_g_message(g, BN_MSG_LEVEL_DONE, -1);
                bn_g_sound_at(g, BN_SND_LEVEL_DONE, ex, ey, ez);
            }
            return;
        }
        use_switch(s, p, w->walls[wl].hitag, &w->walls[wl].picnum, w->walls[wl].x, w->walls[wl].y, ez);
        return;
    }
    if (pl->use_sector >= 0) bn_fx_operate_sector(s, pl->use_sector, p, 1);
}

void bn_fx_player_sectors(bn_sim_state *s, int32_t p, uint32_t pressed, uint32_t buttons)
{
    bn_game *g = G(s);
    bn_world *w = s->world;
    bn_player *pl = &s->players[p];
    bn_pgame *pg = &g->pl[p];
    if (pressed & BN_BTN_USE) player_use(s, p);
    const int32_t here = pl->sector;
    if (here < 0) return;
    if (pg->tp_lock >= 0 && here != pg->tp_lock) pg->tp_lock = -1;
    bn_sector *sec = &w->sectors[here];

    /* вошёл в сектор: секрет, выход, разовый звук */
    if (here != pg->last_sector) {
        if (sec->lotag == BN_ST_SECRET) {
            pg->secrets++;
            sec->lotag = 0;
            bn_g_message(g, BN_MSG_SECRET, p);
            bn_g_sound_at(g, BN_SND_SECRET, (int32_t)(pl->x_q8 >> 8), (int32_t)(pl->y_q8 >> 8), bn_player_eye_z(pl));
        } else if (sec->lotag == BN_ST_EXIT && !g->level_done) {
            g->level_done = g->tick + 1;
            bn_g_message(g, BN_MSG_LEVEL_DONE, -1);
            bn_g_sound_at(g, BN_SND_LEVEL_DONE, (int32_t)(pl->x_q8 >> 8), (int32_t)(pl->y_q8 >> 8), bn_player_eye_z(pl));
        } else if (sec->lotag >= BN_ST_SOUND_FIRST && sec->lotag <= BN_ST_SOUND_LAST) {
            const int32_t snd = sec->lotag - BN_ST_SOUND_FIRST;
            sec->lotag = 0;
            if (snd > 0 && snd < BN_SND_COUNT)
                bn_g_sound_at(g, (uint16_t)snd, (int32_t)(pl->x_q8 >> 8), (int32_t)(pl->y_q8 >> 8), bn_player_eye_z(pl));
        }
    }

    /* телепорт и вода */
    const int32_t tf = teleport_fx_in(g, here);
    if (tf < 0 || g->fx[tf].link < 0) return;
    /* «только что прибыл» мешает только телепорту «вошёл — перенёсся»; вода — по кнопкам */
    if (pg->tp_lock == here && sec->lotag != BN_ST_WATER_SURFACE && sec->lotag != BN_ST_UNDERWATER) return;
    const bn_fx *src = &g->fx[tf], *dst = &g->fx[src->link];
    if (src->flags & BN_FXF_ONEWAY) return;
    const bn_sprite *ss = &w->sprites[src->sprite], *ds = &w->sprites[dst->sprite];
    const int32_t dsec = dst->sector;
    const int64_t ox = bn_shl64((int64_t)ds->x - ss->x, 8), oy = bn_shl64((int64_t)ds->y - ss->y, 8);
    if (sec->lotag == BN_ST_WATER_SURFACE) {
        /* нырнуть: присесть, стоя на воде */
        if (!(buttons & BN_BTN_CROUCH) || !(pl->flags & BN_PL_ON_GROUND)) return;
        const int64_t feet = bn_shl64((int64_t)w->sectors[dsec].ceiling.z + pl->height + Z16(16), 8);
        if (!bn_inside(w, (bn_coord)((pl->x_q8 + ox) >> 8), (bn_coord)((pl->y_q8 + oy) >> 8), dsec)) return;
        player_teleport(s, p, pl->x_q8 + ox, pl->y_q8 + oy, feet, dsec);
        pl->vz_q8 = bn_shl64(Z16(2), 8);
        pl->flags &= ~BN_PL_ON_GROUND;
        bn_g_sound_at(g, BN_SND_SPLASH, ds->x, ds->y, w->sectors[dsec].ceiling.z);
    } else if (sec->lotag == BN_ST_UNDERWATER) {
        /* всплыть: вверх у самой поверхности */
        if (!(buttons & BN_BTN_JUMP)) return;
        const int32_t top = (int32_t)(pl->z_q8 >> 8) - pl->height;
        if (top > sec->ceiling.z + Z16(48)) return;
        /* всплыть можно только там, где над тобой парный бассейн */
        if (!bn_inside(w, (bn_coord)((pl->x_q8 + ox) >> 8), (bn_coord)((pl->y_q8 + oy) >> 8), dsec)) return;
        player_teleport(s, p, pl->x_q8 + ox, pl->y_q8 + oy, bn_shl64(w->sectors[dsec].floor.z, 8), dsec);
        pl->vz_q8 = 0;
        pl->flags |= BN_PL_ON_GROUND;
        bn_g_sound_at(g, BN_SND_SPLASH, ds->x, ds->y, w->sectors[dsec].floor.z);
    } else {
        /* обычный телепорт: в точку и с углом партнёра */
        bn_player_spawn(pl, w, &s->tuning, ds->x, ds->y, dsec, ds->ang);
        bn_g_sound_at(g, BN_SND_TELEPORT, ss->x, ss->y, ss->z);
        bn_g_sound_at(g, BN_SND_TELEPORT, ds->x, ds->y, ds->z);
    }
    pg->tp_lock = s->players[p].sector;
}

uint64_t bn_fx_hash(uint64_t h, const bn_game *g)
{
    h = bn_hash_u32(h, (uint32_t)g->nfx);
    for (int32_t i = 0; i < g->nfx; ++i) {
        const bn_fx *f = &g->fx[i];
        h = bn_hash_u32(h, (uint32_t)f->type | ((uint32_t)f->state << 8) | ((uint32_t)f->flags << 16));
        h = bn_hash_u32(h, (uint32_t)(uint16_t)f->channel | ((uint32_t)(uint16_t)f->key << 16));
        h = bn_hash_u32(h, (uint32_t)f->switch_only);
        h = bn_hash_u32(h, (uint32_t)f->sector);
        h = bn_hash_u32(h, (uint32_t)f->sprite);
        h = bn_hash_u32(h, (uint32_t)f->timer);
        h = bn_hash_u32(h, (uint32_t)f->delay);
        h = bn_hash_u32(h, (uint32_t)f->speed);
        h = bn_hash_u32(h, (uint32_t)f->p0);
        h = bn_hash_u32(h, (uint32_t)f->p1);
        h = bn_hash_u32(h, (uint32_t)f->p2);
        h = bn_hash_u32(h, (uint32_t)f->p3);
        h = bn_hash_u32(h, (uint32_t)f->pos);
        h = bn_hash_u32(h, (uint32_t)f->goal);
        h = bn_hash_u32(h, (uint32_t)f->pivot_x);
        h = bn_hash_u32(h, (uint32_t)f->pivot_y);
        h = bn_hash_u32(h, (uint32_t)f->link);
        h = bn_hash_u32(h, (uint32_t)f->dx);
        h = bn_hash_u32(h, (uint32_t)f->dy);
    }
    for (int32_t i = 0; i < BN_GAME_MAX_ANIMS; ++i) {
        const bn_anim *a = &g->anims[i];
        if (a->sector < 0) continue;
        h = bn_hash_u32(h, (uint32_t)i);
        h = bn_hash_u32(h, (uint32_t)a->sector | ((uint32_t)a->plane << 30));
        h = bn_hash_u32(h, (uint32_t)a->goal);
        h = bn_hash_u32(h, (uint32_t)a->vel);
        h = bn_hash_u32(h, (uint32_t)a->fx);
    }
    return h;
}
