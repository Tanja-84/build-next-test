/* bn_walk.c — бот-проходчик (см. bn_walk.h). Целочисленно, детерминированно. */
#include "bn_walk.h"
#include "game_internal.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "world/bn_geom.h"
#include "world/bn_portal.h"
#include "world/bn_ray.h"
#include <string.h>

#define G_(x, y)   { BN_WALK_GOTO, x, y, 0 }
#define USE_(a)    { BN_WALK_USE, 0, 0, a }
#define WAIT_(t)   { BN_WALK_WAIT, 0, 0, t }
#define TP_(x, y)  { BN_WALK_GOTO_TP, x, y, 0 }

static const bn_walk_step k_slice[] = {
    /* бункер: патроны, дверь на север */
    G_(600, 1000), G_(1024, 140), USE_(1536), WAIT_(60),
    /* коридор: пехотинец, аптечка, вторая дверь */
    G_(1024, -400), G_(1024, -1200), G_(1024, -2950), USE_(1536), WAIT_(60),
    /* хаб: патроны, обход колонны и бочки, на восток */
    G_(1024, -3600), G_(300, -3700), G_(900, -4500), G_(2400, -4500), G_(2900, -4864), G_(3700, -4864),
    /* нижний зал → платформа вверх → балкон: ракетница, патроны, рычаг */
    G_(4352, -5000), G_(4352, -5760), USE_(1536), WAIT_(70),
    G_(4352, -6300), G_(3800, -6600), G_(4000, -7000), G_(4900, -6600), G_(4288, -7000), USE_(1536), WAIT_(30),
    /* обратно на платформу и вниз */
    G_(4352, -6050), G_(4352, -5760), USE_(1536), WAIT_(70),
    G_(4352, -5300), G_(3700, -4864), G_(2900, -4864), G_(2400, -4500), G_(900, -4500), G_(300, -4992),
    /* ворота открыты рычагом → бассейн → нырнуть, тоннель, всплыть в хранилище */
    G_(-128, -4992), G_(-800, -4992), G_(-600, -5400), G_(-1792, -4608),
    { BN_WALK_DIVE, 0, 0, 0 }, G_(-7680, -5600), G_(-7680, -8192), { BN_WALK_SURFACE, 0, 0, 0 },
    /* хранилище: ключ, аптечка, телепорт в хаб */
    G_(-1536, -8960), G_(-3000, -8960), G_(-2000, -7400), TP_(-1536, -7424),
    /* хаб: аптечка, красная дверь */
    G_(2600, -5200), G_(2800, -6000), G_(1536, -6250), USE_(1536), WAIT_(60),
    /* зал выхода: конвейер и выход */
    G_(1536, -6900), G_(1536, -7400), G_(1536, -9500),
    { BN_WALK_END, 0, 0, 0 },
};

const bn_walk_step *bn_walk_route_slice(int32_t *n)
{
    *n = (int32_t)(sizeof k_slice / sizeof k_slice[0]);
    return k_slice;
}

/* M8: экскурсия по карте порталов. Точки — в пространстве своего сектора: бот идёт к видимому
 * положению, поэтому «войти в будку» — это точка в тамбуре V далеко на западе. */
static const bn_walk_step k_portals[] = {
    /* будка: на север в южную грань — тамбур V и зал L (поворот 180°); обратно тем же путём */
    G_(-2560, 2400), G_(-14336, -1280), G_(-14336, -600), G_(-14336, 600), WAIT_(30),
    G_(-14336, -1280), G_(-2560, 2400),
    /* петля: J → A1 → CA → B1 → CB → C1 → южная стена C1 (портал, поворот 90°) → снова J */
    G_(-1800, 2000), G_(-1280, 600), G_(-1280, -256), G_(-1280, -1536), G_(-1280, -2816), G_(0, -2720),
    G_(1280, -2816), G_(1280, -1536), G_(-1280, -256), G_(-1280, 600),
    /* здание: D → этаж 1 → пандус R → этаж 2 → пандус N → этаж 3 → атриум: падение на этаж 1 */
    G_(-1024, 2560), G_(-256, 2560), G_(1024, 2560), G_(4608, 4864), G_(5376, 4864), G_(5376, 256),
    G_(4608, 256), G_(256, 256), G_(256, -256), G_(4864, -256), G_(4864, 512), G_(4864, 2560),
    G_(2560, 2560), WAIT_(120),
    G_(1024, 2560), G_(-256, 2560), G_(-1024, 2560),
    /* бассейн: по колено в воде, нырнуть, проплыть, всплыть, выйти */
    G_(-2560, 4600), G_(-2560, 5376), G_(-2560, 6144), WAIT_(30),
    { BN_WALK_DIVE, 0, 0, 0 }, G_(-2048, 6144), { BN_WALK_SURFACE, 0, 0, 0 },
    G_(-2560, 5376), G_(-2560, 4400),
    { BN_WALK_END, 0, 0, 0 },
};

const bn_walk_step *bn_walk_route_portals(int32_t *n)
{
    *n = (int32_t)(sizeof k_portals / sizeof k_portals[0]);
    return k_portals;
}

int bn_walker_route_done(const bn_walker *wk)
{
    return wk->cur >= wk->nsteps || wk->steps[wk->cur].op == BN_WALK_END;
}

/* M8: видимое положение точки (x, y) для игрока в секторе psec — обход в ширину от psec по
 * обычным стенам и порталам: первый сектор, содержащий точку (в своём пространстве), даёт
 * преобразование. 0 — найдено (*ax, *ay — в пространстве psec), −1 — точка вне досягаемости. */
static int apparent_point(const bn_world *w, int32_t psec, bn_coord x, bn_coord y, bn_coord *ax, bn_coord *ay)
{
    static uint8_t seen[(BN_MAXSECTORS + 7) / 8];
    static int32_t queue[BN_ACT_PORTAL_SEARCH];
    static bn_xform xf[BN_ACT_PORTAL_SEARCH];            /* psec → сектор очереди */
    if (psec < 0 || psec >= w->numsectors) return -1;
    memset(seen, 0, (size_t)((w->numsectors + 7) / 8));
    int32_t qh = 0, qt = 0;
    seen[psec >> 3] |= (uint8_t)(1u << (psec & 7));
    queue[qt] = psec;
    bn_xform_identity(&xf[qt]);
    qt++;
    while (qh < qt) {
        const int32_t s = queue[qh];
        const bn_xform cur = xf[qh];
        qh++;
        if (bn_inside(w, x, y, s)) {
            bn_xform inv;
            bn_xform_invert(&cur, &inv);
            bn_xform_xy(&inv, x, y, ax, ay);
            return 0;
        }
        const bn_sector *sec = &w->sectors[s];
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum + 2; ++i) {
            int32_t nb = -1;
            bn_xform t;
            bn_xform_identity(&t);
            const bn_portal *p = NULL;
            if (i < sec->wallptr + sec->wallnum) {
                nb = w->walls[i].nextsector;
                if (nb < 0) p = bn_wall_xportal(w, i);
            } else {
                p = bn_plane_xportal(w, s, i == sec->wallptr + sec->wallnum);
            }
            if (p) { nb = p->dst_sector; bn_xform_of_portal(p, &t); }
            if (nb < 0 || nb >= w->numsectors || (seen[nb >> 3] & (1u << (nb & 7))) || qt >= BN_ACT_PORTAL_SEARCH) continue;
            seen[nb >> 3] |= (uint8_t)(1u << (nb & 7));
            queue[qt] = nb;
            bn_xform_then(&cur, &t, &xf[qt]);
            qt++;
        }
    }
    return -1;
}

void bn_walker_init(bn_walker *wk, const bn_walk_step *steps, int32_t n)
{
    memset(wk, 0, sizeof *wk);
    wk->steps = steps;
    wk->nsteps = n;
}

/* Ближайший видимый бодрствующий враг в 6000 единиц, −1 — нет. */
static int32_t visible_enemy(const bn_sim_state *s, int32_t p, bn_coord *aim_x, bn_coord *aim_y)
{
    const bn_world *w = s->world;
    const bn_player *pl = &s->players[p];
    const int32_t ex = (int32_t)(pl->x_q8 >> 8), ey = (int32_t)(pl->y_q8 >> 8), ez = bn_player_eye_z(pl);
    int32_t best = -1;
    int64_t bd = (int64_t)6000 * 6000;
    for (int32_t j = w->head_stat[BN_STAT_ACTOR]; j >= 0; j = w->next_stat[j]) {
        const bn_sprite *sp = &w->sprites[j];
        if (!(sp->cstat & BN_SPR_HITSCAN)) continue;
        bn_coord sx = sp->x, sy = sp->y;
        int32_t sz = sp->z - (int32_t)sp->yrepeat * 128;
        if (w->numportals > 0) {                          /* M8: враг за порталом — по видимому положению */
            bn_xform t;
            if (bn_portal_path(w, sp->sectnum, pl->sector, BN_ACT_PORTAL_SEARCH, &t) != 0) continue;
            bn_xform_xy(&t, sp->x, sp->y, &sx, &sy);
            sz += t.dz;
        }
        const int64_t dx = sx - ex, dy = sy - ey, d2 = dx * dx + dy * dy;
        if (d2 >= bd) continue;
        if (!bn_cansee(w, ex, ey, ez, pl->sector, sx, sy, sz, sp->sectnum)) continue;
        best = j;
        bd = d2;
        if (aim_x) { *aim_x = sx; *aim_y = sy; }
    }
    return best;
}

void bn_walker_input(bn_walker *wk, const bn_sim_state *s, int32_t p, bn_input *out)
{
    const bn_player *pl = &s->players[p];
    const bn_pgame *pg = &s->game.pl[p];
    const bn_world *w = s->world;
    memset(out, 0, sizeof *out);
    out->ang = (uint16_t)(pl->ang >> 16);
    if (wk->cur >= wk->nsteps || pg->dead) return;
    const bn_walk_step *st = &wk->steps[wk->cur];
    const int in_water = pl->sector >= 0 && w->sectors[pl->sector].lotag == BN_LOTAG_WATER;

    /* бой: пистолет, лицом к врагу */
    bn_coord fx = 0, fy = 0;
    const int32_t foe = (st->op == BN_WALK_DIVE || st->op == BN_WALK_SURFACE || in_water) ? -1 : visible_enemy(s, p, &fx, &fy);
    if (foe >= 0) {
        out->ang = (uint16_t)(bn_atan2((int64_t)fy - (pl->y_q8 >> 8), (int64_t)fx - (pl->x_q8 >> 8)) >> 16);
        if (pg->weapon != BN_WPN_PISTOL) out->buttons |= BN_BTN_WEAPON1;
        else out->buttons |= BN_BTN_FIRE;
        wk->prev_buttons = out->buttons;
        return;
    }

    const int64_t px = pl->x_q8 >> 8, py = pl->y_q8 >> 8;
    switch (st->op) {
    case BN_WALK_GOTO:
    case BN_WALK_GOTO_TP: {
        if (st->op == BN_WALK_GOTO_TP && wk->timer == 0) wk->tp0 = pl->teleports;
        if (st->op == BN_WALK_GOTO_TP && pl->teleports != wk->tp0) { wk->cur++; wk->timer = 0; break; }
        bn_coord tx = st->x, ty = st->y;
        if (w->numportals > 0) apparent_point(w, pl->sector, st->x, st->y, &tx, &ty);   /* M8 */
        const int64_t dx = tx - px, dy = ty - py, d2 = dx * dx + dy * dy;
        if (st->op == BN_WALK_GOTO && d2 < 48 * 48) { wk->cur++; wk->timer = 0; wk->stuck_ticks = 0; break; }
        out->ang = (uint16_t)(bn_atan2(dy, dx) >> 16);
        out->fvel = d2 < 160 * 160 ? BN_INPUT_MAX / 3 : BN_INPUT_MAX;
        /* застрял: полсекунды почти на месте — шаг в сторону */
        if ((wk->timer & 31) == 0) {
            const int64_t mx = px - wk->last_x, my = py - wk->last_y;
            wk->stuck_ticks = (mx * mx + my * my < 16 * 16 && !in_water) ? wk->stuck_ticks + 32 : 0;
            wk->last_x = px;
            wk->last_y = py;
            if (wk->stuck_ticks >= 64) wk->strafe = 24;
        }
        if (wk->strafe > 0) { wk->strafe--; out->svel = ((wk->timer / 64) & 1) ? BN_INPUT_MAX : -BN_INPUT_MAX; }
        if (++wk->timer > 60 * 60) wk->failed = 1;
        break;
    }
    case BN_WALK_USE:
        out->ang = (uint16_t)(bn_angle_from_build(st->arg) >> 16);
        if (wk->timer++ == 1) out->buttons |= BN_BTN_USE;
        if (wk->timer > 2) { wk->cur++; wk->timer = 0; }
        break;
    case BN_WALK_WAIT:
        if (++wk->timer >= st->arg) { wk->cur++; wk->timer = 0; }
        break;
    case BN_WALK_DIVE:
        out->buttons |= BN_BTN_CROUCH;
        if (in_water) { wk->cur++; wk->timer = 0; }
        else if (++wk->timer > 180) wk->failed = 1;
        break;
    case BN_WALK_SURFACE:
        out->buttons |= BN_BTN_JUMP;
        if (!in_water) { wk->cur++; wk->timer = 0; }       /* над водой (M8: и через пол-портал WATER) */
        else if (++wk->timer > 60 * 20) wk->failed = 1;
        break;
    default:
        break;
    }
    wk->prev_buttons = out->buttons;
}

uint64_t bn_walkthrough_route(bn_sim_state *s, const bn_world *map, const bn_walk_step *route, int32_t n, uint64_t seed,
                              uint32_t max_ticks, bn_demo *rec, uint64_t *per_tick, bn_walk_result *res,
                              bn_replay_check_fn check, void *ctx)
{
    static bn_walker wk;
    bn_input in[BN_MAX_PLAYERS];
    memset(res, 0, sizeof *res);
    bn_world *w = bn_demo_work_world(map);
    if (!w) return 0;
    bn_sim_init(s, seed, 1);
    bn_sim_attach_world(s, w, NULL);
    bn_walker_init(&wk, route, n);
    uint64_t fold = BN_HASH_INIT;
    uint32_t t = 0;
    for (; t < max_ticks; ++t) {
        memset(in, 0, sizeof in);
        bn_walker_input(&wk, s, 0, &in[0]);
        if (rec) bn_demo_append(rec, in);
        bn_sim_tick(s, in);
        const uint64_t h = bn_sim_hash(s);
        if (per_tick) per_tick[t] = h;
        fold = bn_hash_u64(fold, h);
        if (check) check(ctx, s, t);
        if (s->game.level_done || s->game.pl[0].dead || wk.failed || bn_walker_route_done(&wk)) { ++t; break; }
    }
    res->ticks = t;
    res->level_done = s->game.level_done != 0;
    res->dead = s->game.pl[0].dead != 0;
    res->step = wk.cur;
    res->failed = wk.failed;
    res->route_done = bn_walker_route_done(&wk);
    res->kills = s->game.pl[0].kills;
    res->kills_total = s->game.kills_total;
    res->health = s->game.pl[0].health;
    res->secrets = s->game.pl[0].secrets;
    return fold;
}

uint64_t bn_walkthrough_run(bn_sim_state *s, const bn_world *map, uint64_t seed, uint32_t max_ticks,
                            bn_demo *rec, uint64_t *per_tick, bn_walk_result *res)
{
    int32_t n = 0;
    const bn_walk_step *route = bn_walk_route_slice(&n);
    return bn_walkthrough_route(s, map, route, n, seed, max_ticks, rec, per_tick, res, NULL, NULL);
}
