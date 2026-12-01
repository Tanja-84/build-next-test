/* ray.c — bn_hitscan / bn_cansee / bn_neartag (см. bn_ray.h). Целочисленно. */
#include "bn_ray.h"
#include "bn_geom.h"
#include "core/bn_fixed.h"
#include <string.h>

#define MAX_SECTORS_PER_RAY 4096
#define T_INF INT64_MAX
#define SPRITE_H_PER_REPEAT 256     /* как в clip.c: тайл 64 текселя */

enum { MODE_HITSCAN, MODE_CANSEE, MODE_NEARTAG };

typedef struct {
    int64_t x0, y0, z0, vx, vy, vz, tmax;
    int32_t ignore;             /* спрайт, в который луч не попадает (стрелок), −1 */
} ray_t;

static int64_t rx_at(const ray_t *r, int64_t t) { return r->x0 + bn_muldiv64(r->vx, t, 65536); }
static int64_t ry_at(const ray_t *r, int64_t t) { return r->y0 + bn_muldiv64(r->vy, t, 65536); }
static int64_t rz_at(const ray_t *r, int64_t t) { return r->z0 + bn_muldiv64(r->vz, t, 65536); }

/* t (Q16), когда луч достигнет плоскости, начиная с tcur; tcur — если уже по ту сторону. */
static int64_t plane_t(const bn_world *w, int32_t s, const bn_plane *pl, int is_floor, const ray_t *r, int64_t tcur)
{
    const int64_t px = rx_at(r, tcur), py = ry_at(r, tcur), zr = rz_at(r, tcur);
    const int64_t zp = bn_plane_z_at(w, s, pl, (bn_coord)px, (bn_coord)py);
    if (is_floor ? zr > zp : zr < zp) return tcur;            /* уже за плоскостью */
    /* скорость плоскости вдоль луча: heinum·cross(e1, v) / (len·256) Z на единицу t */
    int64_t len = 1, hc = 0;
    if ((pl->stat & BN_PLANE_SLOPED) && pl->heinum != 0) {
        const bn_sector *sec = &w->sectors[s];
        const bn_wall *a = &w->walls[sec->wallptr], *b = &w->walls[a->point2];
        const int64_t ex = (int64_t)b->x - a->x, ey = (int64_t)b->y - a->y;
        len = (int64_t)bn_isqrt64((uint64_t)(ex * ex + ey * ey));
        if (len == 0) len = 1;
        else hc = (int64_t)pl->heinum * (ex * r->vy - ey * r->vx);
    }
    const int64_t den = r->vz * len * 256 - hc;               /* (vz − K)·len·256 */
    if (is_floor ? den <= 0 : den >= 0) return T_INF;          /* не сближаемся */
    return tcur + bn_muldiv64(zp - zr, len * 256 * 65536, den);
}

/* Стена, через которую луч выходит из сектора s не раньше tcur. */
static int32_t exit_wall(const bn_world *w, int32_t s, const ray_t *r, int64_t tcur, int64_t *t_out)
{
    const bn_sector *sec = &w->sectors[s];
    int32_t best = -1;
    int64_t bt = T_INF;
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
        const int64_t ex = (int64_t)b->x - a->x, ey = (int64_t)b->y - a->y;
        const int64_t D = ex * r->vy - ey * r->vx;           /* cross(e, v) < 0 — выход наружу */
        if (D >= 0) continue;
        const int64_t qx = (int64_t)a->x - r->x0, qy = (int64_t)a->y - r->y0;
        const int64_t un = r->vx * qy - r->vy * qx;           /* u = un / D ∈ [0, 1] */
        if (un > 0 || un < D) continue;
        const int64_t t = bn_muldiv64(ex * qy - ey * qx, 65536, D);
        if (t < tcur || t >= bt) continue;
        bt = t;
        best = i;
    }
    *t_out = bt;
    return best;
}

static int has_tags16(int16_t lo, int16_t hi) { return lo != 0 || hi != 0; }

/* Ближайший спрайт с HITSCAN в секторе s на [tcur, tlim]. */
static int32_t sprite_hit(const bn_world *w, int32_t s, const ray_t *r, int64_t tcur, int64_t tlim, int64_t *t_out)
{
    int32_t best = -1;
    int64_t bt = tlim;
    const int64_t vv = r->vx * r->vx + r->vy * r->vy;
    for (int32_t j = w->head_sect[s]; j >= 0; j = w->next_sect[j]) {
        const bn_sprite *sp = &w->sprites[j];
        if (!(sp->cstat & BN_SPR_HITSCAN) || (sp->cstat & BN_SPR_INVISIBLE) || j == r->ignore) continue;
        const int64_t h = (int64_t)sp->yrepeat * SPRITE_H_PER_REPEAT;
        const int64_t zb = sp->z + ((sp->cstat & BN_SPR_CENTER) ? h / 2 : 0), zt = zb - h;
        const int64_t half = (int64_t)sp->xrepeat * 8;        /* полуширина тайла 64 */
        int64_t t = T_INF;
        const uint16_t type = sp->cstat & BN_SPR_TYPE_MASK;
        if (type == BN_SPR_TYPE_FLOOR) {
            if (r->vz == 0) continue;
            t = bn_muldiv64((int64_t)sp->z - r->z0, 65536, r->vz);
            if (t < tcur || t > bt) continue;
            const int64_t dx = rx_at(r, t) - sp->x, dy = ry_at(r, t) - sp->y;
            const int64_t ca = bn_cos_lerp(sp->ang) >> 14, sa = bn_sin_lerp(sp->ang) >> 14;
            const int64_t lu = (-dx * sa + dy * ca) >> 16, lv = (dx * ca + dy * sa) >> 16;
            if (lu < -half || lu > half || lv < -(int64_t)sp->yrepeat * 8 || lv > (int64_t)sp->yrepeat * 8) continue;
        } else if (type == BN_SPR_TYPE_WALL) {
            const int64_t ca = bn_cos_lerp(sp->ang), sa = bn_sin_lerp(sp->ang);
            const int64_t ex = (sa * half) >> 29, ey = (-ca * half) >> 29;     /* полный отрезок 2·half */
            const int64_t ax = sp->x - ex / 2, ay = sp->y - ey / 2;
            const int64_t D = ex * r->vy - ey * r->vx;
            if (D == 0) continue;
            const int64_t qx = ax - r->x0, qy = ay - r->y0;
            const int64_t un = r->vx * qy - r->vy * qx;
            if (D < 0 ? (un > 0 || un < D) : (un < 0 || un > D)) continue;
            t = bn_muldiv64(ex * qy - ey * qx, 65536, D);
            if (t < tcur || t > bt) continue;
        } else {
            /* FACE: «щит» через центр перпендикулярно лучу, ширина 2·half. У блокирующих
             * спрайтов (тела, M5) — тот же круг clipdist·4, что в физике. */
            if (vv == 0) continue;
            const int64_t hf = ((sp->cstat & BN_SPR_BLOCK) && sp->clipdist) ? (int64_t)sp->clipdist * 4 : half;
            const int64_t cx = sp->x - r->x0, cy = sp->y - r->y0;
            t = bn_muldiv64(cx * r->vx + cy * r->vy, 65536, vv);
            if (t < tcur || t > bt) continue;
            const int64_t dx = rx_at(r, t) - sp->x, dy = ry_at(r, t) - sp->y;
            if (dx * dx + dy * dy > hf * hf) continue;
        }
        const int64_t z = rz_at(r, t);
        if (type != BN_SPR_TYPE_FLOOR && (z < zt || z > zb)) continue;
        bt = t;
        best = j;
    }
    *t_out = bt;
    return best;
}

static void fill_point(bn_rayhit *h, const ray_t *r, int64_t t)
{
    h->t_q16 = t;
    h->x = (bn_coord)rx_at(r, t);
    h->y = (bn_coord)ry_at(r, t);
    h->z = (bn_coord)rz_at(r, t);
}

/* M8: луч за порталом — то же уравнение в пространстве за ним: начало переносится, направление
 * поворачивается (преобразование аффинное и сохраняет длины), параметр t тот же. */
static void ray_through(ray_t *r, const bn_portal *pt, bn_xform *acc)
{
    bn_xform t;
    bn_xform_of_portal(pt, &t);
    int64_t rx, ry;
    bn_xform_rotate(t.q, r->x0, r->y0, &rx, &ry);
    r->x0 = rx + t.dx;
    r->y0 = ry + t.dy;
    r->z0 += t.dz;
    bn_xform_rotate(t.q, r->vx, r->vy, &r->vx, &r->vy);
    bn_xform_then(acc, &t, acc);
}

static const bn_portal *ray_portal(const bn_world *w, const bn_portal *pt)
{
    if (!pt || (pt->flags & BN_PORTAL_BLOCK) || pt->dst_sector < 0 || pt->dst_sector >= w->numsectors) return NULL;
    return pt;
}

static int32_t march(const bn_world *w, const ray_t *r0, int32_t s, int mode, uint32_t mask,
                     bn_rayhit *hit, bn_neartag_result *nt)
{
    memset(hit, 0, sizeof *hit);
    hit->wall = hit->sprite = -1;
    hit->sector = s;
    bn_xform_identity(&hit->xf);
    ray_t rr = *r0;
    ray_t *const r = &rr;
    if (s < 0 || s >= w->numsectors) return BN_HIT_NONE;
    int64_t tcur = 0;
    int32_t entered = BN_PLANE_NONE;                   /* M8: плоскость, через которую луч только что вошёл */
    for (int32_t step = 0; step < MAX_SECTORS_PER_RAY; ++step) {
        hit->sector = s;
        const bn_sector *sec = &w->sectors[s];
        int64_t tw;
        const int32_t wi = exit_wall(w, s, r, tcur, &tw);
        int64_t tlim = tw < r->tmax ? tw : r->tmax;
        int32_t plane = BN_PLANE_NONE;
        int64_t tp = T_INF;
        if (mode != MODE_NEARTAG) {
            int64_t tc = plane_t(w, s, &sec->ceiling, 0, r, tcur), tf = plane_t(w, s, &sec->floor, 1, r, tcur);
            if (entered == BN_PLANE_CEIL && tc == tcur) tc = T_INF;       /* та же плоскость с той стороны */
            if (entered == BN_PLANE_FLOOR && tf == tcur) tf = T_INF;
            if (tc <= tf) { tp = tc; plane = BN_PLANE_CEIL; } else { tp = tf; plane = BN_PLANE_FLOOR; }
            /* видимость: касание плоскости в самом конце отрезка не мешает */
            if (mode == MODE_CANSEE && tp >= r->tmax - 1) tp = T_INF;
        }
        int64_t ts = T_INF;
        int32_t spr = -1;
        if (mode == MODE_HITSCAN && (mask & BN_RAY_SPRITES))
            spr = sprite_hit(w, s, r, tcur, tp < tlim ? tp : tlim, &ts);
        if (mode == MODE_NEARTAG) {
            const int64_t vv = r->vx * r->vx + r->vy * r->vy, vl = (int64_t)bn_isqrt64((uint64_t)vv);
            for (int32_t j = w->head_sect[s]; j >= 0 && vv > 0; j = w->next_sect[j]) {
                const bn_sprite *sp = &w->sprites[j];
                if (!has_tags16(sp->lotag, sp->hitag)) continue;
                const int64_t cx = sp->x - r->x0, cy = sp->y - r->y0;
                const int64_t t = bn_muldiv64(cx * r->vx + cy * r->vy, 65536, vv);
                if (t < 0 || t > tlim) continue;
                const int64_t dx = rx_at(r, t) - sp->x, dy = ry_at(r, t) - sp->y;
                const int64_t rad = sp->clipdist * 4 > 32 ? sp->clipdist * 4 : 32;
                if (dx * dx + dy * dy > rad * rad) continue;
                const int32_t dist = (int32_t)bn_muldiv64(t, vl, 65536);
                if (nt->sprite < 0 || dist < nt->sprite_dist) { nt->sprite = j; nt->sprite_dist = dist; }
            }
        }
        if (spr >= 0 && ts <= tp && ts <= tlim) {
            hit->type = BN_HIT_SPRITE;
            hit->sprite = spr;
            fill_point(hit, r, ts);
            return hit->type;
        }
        if (plane != BN_PLANE_NONE && tp <= tlim) {
            const bn_portal *pp = ray_portal(w, bn_plane_xportal(w, s, plane == BN_PLANE_FLOOR));
            if (pp) {                                  /* M8: сквозь пол или потолок-портал */
                ray_through(r, pp, &hit->xf);
                s = pp->dst_sector;
                tcur = tp;
                entered = plane == BN_PLANE_FLOOR ? BN_PLANE_CEIL : BN_PLANE_FLOOR;
                continue;
            }
            hit->type = BN_HIT_SECTOR;
            hit->plane = plane;
            hit->sky = ((plane == BN_PLANE_CEIL ? sec->ceiling.stat : sec->floor.stat) & BN_PLANE_PARALLAX) != 0;
            fill_point(hit, r, tp);
            return hit->type;
        }
        if (wi < 0 || tw > r->tmax) {                      /* дошли до предела */
            hit->type = BN_HIT_NONE;
            fill_point(hit, r, r->tmax < T_INF ? r->tmax : tcur);
            return hit->type;
        }
        const bn_wall *wl = &w->walls[wi];
        const int64_t hx = rx_at(r, tw), hy = ry_at(r, tw), hz = rz_at(r, tw);
        if (mode == MODE_NEARTAG && has_tags16(wl->lotag, wl->hitag) && nt->wall < 0) {
            const int64_t vl = (int64_t)bn_isqrt64((uint64_t)(r->vx * r->vx + r->vy * r->vy));
            nt->wall = wi;
            nt->wall_dist = (int32_t)bn_muldiv64(tw, vl, 65536);
        }
        if (wl->nextsector < 0) {
            const bn_portal *wp = ray_portal(w, bn_wall_xportal(w, wi));
            if (wp && wp->dst_wall >= 0) {             /* M8: сквозь стену-портал */
                ray_through(r, wp, &hit->xf);
                s = wp->dst_sector;
                tcur = tw;
                entered = BN_PLANE_NONE;
                continue;
            }
        }
        int blocked = wl->nextsector < 0 || ((mask & BN_RAY_MASKED) && (wl->cstat & BN_WALL_HITSCAN));
        if (!blocked) {
            const int32_t n = wl->nextsector;
            const bn_sector *ns = &w->sectors[n];
            const int64_t nc = bn_plane_z_at(w, n, &ns->ceiling, (bn_coord)hx, (bn_coord)hy);
            const int64_t nf = bn_plane_z_at(w, n, &ns->floor, (bn_coord)hx, (bn_coord)hy);
            if (mode == MODE_NEARTAG && nt->sector < 0 && has_tags16(ns->lotag, ns->hitag)) nt->sector = n;
            if (hz < nc || hz > nf) blocked = 1;            /* ступенька */
        }
        if (blocked) {
            hit->type = BN_HIT_WALL;
            hit->wall = wi;
            fill_point(hit, r, tw);
            return hit->type;
        }
        s = wl->nextsector;
        tcur = tw;
        entered = BN_PLANE_NONE;
    }
    hit->type = BN_HIT_NONE;
    return hit->type;
}

static void ray_init(ray_t *r, bn_coord x, bn_coord y, bn_coord z, int64_t vx, int64_t vy, int64_t vz, int32_t range)
{
    r->x0 = x; r->y0 = y; r->z0 = z;
    r->vx = vx; r->vy = vy; r->vz = vz;
    const int64_t vl = (int64_t)bn_isqrt64((uint64_t)(vx * vx + vy * vy));
    r->tmax = (range > 0 && vl > 0) ? bn_muldiv64(range, 65536, vl) : T_INF / 2;
    r->ignore = -1;
}

int32_t bn_hitscan(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t sect,
                   int32_t vx, int32_t vy, int32_t vz, uint32_t mask, int32_t range, bn_rayhit *hit)
{
    return bn_hitscan_ex(w, x, y, z, sect, vx, vy, vz, mask, range, -1, hit);
}

int32_t bn_hitscan_ex(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t sect,
                      int32_t vx, int32_t vy, int32_t vz, uint32_t mask, int32_t range, int32_t ignore_sprite,
                      bn_rayhit *hit)
{
    ray_t r;
    ray_init(&r, x, y, z, vx, vy, vz, range);
    r.ignore = ignore_sprite;
    return march(w, &r, sect, MODE_HITSCAN, mask, hit, NULL);
}

int bn_cansee(const bn_world *w, bn_coord x1, bn_coord y1, bn_coord z1, int32_t s1,
              bn_coord x2, bn_coord y2, bn_coord z2, int32_t s2)
{
    ray_t r;
    ray_init(&r, x1, y1, z1, (int64_t)x2 - x1, (int64_t)y2 - y1, (int64_t)z2 - z1, 0);
    r.tmax = 65536;
    bn_rayhit h;
    if (march(w, &r, s1, MODE_CANSEE, 0, &h, NULL) != BN_HIT_NONE) return 0;
    return s2 < 0 || h.sector == s2;
}

void bn_neartag(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t sect, bn_angle ang,
                int32_t range, bn_neartag_result *out)
{
    out->wall = out->sector = out->sprite = -1;
    out->wall_dist = out->sprite_dist = 0;
    ray_t r;
    ray_init(&r, x, y, z, bn_cos_lerp(ang) >> 16, bn_sin_lerp(ang) >> 16, 0, range);
    bn_rayhit h;
    march(w, &r, sect, MODE_NEARTAG, 0, &h, out);
    if (out->sector < 0 && sect >= 0 && sect < w->numsectors && has_tags16(w->sectors[sect].lotag, w->sectors[sect].hitag))
        out->sector = sect;
}
