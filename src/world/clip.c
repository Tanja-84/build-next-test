/* clip.c — bn_clipmove / bn_pushmove / bn_getzrange (см. bn_clip.h). Целочисленно. */
#include "bn_clip.h"
#include "bn_geom.h"
#include "bn_portal.h"
#include "core/bn_fixed.h"
#include <string.h>

#define MAX_SEGS   1024
#define MAX_XP     16          /* M8: проходимых стен-порталов в коробке */
#define MAX_CIRCS  256
#define MAX_QUEUE  512
#define BOX_MARGIN 64          /* запас коробки сверх радиуса, единицы XY */
#define SPRITE_H_PER_REPEAT 256 /* высота спрайта в Z на единицу yrepeat (тайл 64 текселя) */

typedef struct {
    int64_t ax, ay, bx, by;    /* мир, Q8 (обрезано коробкой) */
    int32_t oneside;           /* действует, только если тело справа от A→B (сторона сектора) */
    int32_t type, index;
    int32_t far;               /* M8: стена из пространства за порталом (перенесена в пространство тела) */
} seg_t;

typedef struct {               /* M8: проходимая стена-портал в пространстве тела */
    int32_t wall;
    int64_t ax, ay, bx, by;    /* Q8 */
} xp_t;

typedef struct {
    int64_t x, y;              /* мир, Q8 */
    int32_t r;                 /* радиус препятствия, единицы XY */
    int32_t index;
} circ_t;

typedef struct {
    seg_t   seg[MAX_SEGS];
    circ_t  circ[MAX_CIRCS];
    xp_t    xp[MAX_XP];
    int32_t nseg, ncirc, nxp, overflow;
} obstacles;

typedef struct { int64_t x0, y0, x1, y1; } box_q8;

/* ---- сбор препятствий ---- */

static int64_t q8(bn_coord v) { return bn_shl64(v, 8); }

/* Высоты соседа на стене: самая высокая точка пола и самая низкая точка потолка на концах. */
static void neighbor_heights(const bn_world *w, int32_t wi, bn_coord *nf, bn_coord *nc)
{
    const bn_wall *a = &w->walls[wi], *b = &w->walls[a->point2];
    const int32_t n = a->nextsector;
    const bn_sector *ns = &w->sectors[n];
    bn_coord f1 = bn_plane_z_at(w, n, &ns->floor, a->x, a->y), f2 = bn_plane_z_at(w, n, &ns->floor, b->x, b->y);
    bn_coord c1 = bn_plane_z_at(w, n, &ns->ceiling, a->x, a->y), c2 = bn_plane_z_at(w, n, &ns->ceiling, b->x, b->y);
    *nf = f1 < f2 ? f1 : f2;
    *nc = c1 > c2 ? c1 : c2;
}

/* 0 — проходима, 1 — блокирует с этой стороны (ступенька, низкий потолок), 2 — с обеих. */
static int wall_blocks(const bn_world *w, int32_t wi, const bn_body_pos *p, const bn_body *b)
{
    const bn_wall *wl = &w->walls[wi];
    if (wl->nextsector < 0) return 2;
    if ((b->mask & BN_CLIP_BLOCK) && (wl->cstat & BN_WALL_BLOCK)) return 2;
    bn_coord nf, nc;
    neighbor_heights(w, wi, &nf, &nc);
    if (nf < p->zbot - b->step) return 1;                      /* ступенька выше допустимой */
    const int32_t lift = p->zbot > nf ? p->zbot - nf : 0;     /* подъём на ступеньку */
    if (nc > p->ztop - lift) return 1;                         /* голова не проходит */
    return 0;
}

static int box_hits_seg(const box_q8 *bx, int64_t ax, int64_t ay, int64_t bx2, int64_t by2)
{
    return !((ax < bx->x0 && bx2 < bx->x0) || (ax > bx->x1 && bx2 > bx->x1) ||
             (ay < bx->y0 && by2 < bx->y0) || (ay > bx->y1 && by2 > bx->y1));
}

/* Обрезать отрезок коробкой (Лян — Барски, параметр Q16). 0 — снаружи. Концы за коробкой
 * недостижимы телом (коробка шире хода + радиуса), поэтому обрезка безопасна. */
static int clip_seg(const box_q8 *bx, int64_t *ax, int64_t *ay, int64_t *bx2, int64_t *by2)
{
    const int64_t dx = *bx2 - *ax, dy = *by2 - *ay;
    int64_t t0 = 0, t1 = 65536;
    const int64_t p[4] = { -dx, dx, -dy, dy };
    const int64_t q[4] = { *ax - bx->x0, bx->x1 - *ax, *ay - bx->y0, bx->y1 - *ay };
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) { if (q[i] < 0) return 0; continue; }
        int64_t t = bn_muldiv64(q[i], 65536, p[i]);
        if (p[i] < 0) { if (t > t1) return 0; if (t > t0) t0 = t; }
        else          { if (t < t0) return 0; if (t < t1) t1 = t; }
    }
    const int64_t x0 = *ax, y0 = *ay;
    if (t1 < 65536) { *bx2 = x0 + ((dx * t1) >> 16); *by2 = y0 + ((dy * t1) >> 16); }
    if (t0 > 0)     { *ax = x0 + ((dx * t0) >> 16); *ay = y0 + ((dy * t0) >> 16); }
    return 1;
}

static void add_seg(obstacles *o, const box_q8 *bx, int64_t ax, int64_t ay, int64_t bx2, int64_t by2,
                    int32_t oneside, int32_t type, int32_t index)
{
    if (!clip_seg(bx, &ax, &ay, &bx2, &by2)) return;
    if (o->nseg >= MAX_SEGS) { o->overflow = 1; return; }
    seg_t *s = &o->seg[o->nseg++];
    s->ax = ax; s->ay = ay; s->bx = bx2; s->by = by2;
    s->oneside = oneside;
    s->type = type;
    s->index = index;
    s->far = 0;
}

/* M8: отрезок (p, q) целиком позади стены (a → b) — по ту сторону от её сектора (или на прямой),
 * в полосе напротив стены. Такая геометрия «за порталом» тела не касается: там другое
 * пространство. */
static int behind_line(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t px, int64_t py, int64_t qx, int64_t qy)
{
    const int64_t ex = bx - ax, ey = by - ay, l2 = ex * ex + ey * ey;
    if (l2 == 0) return 0;
    /* стороны в Q4 (координаты Q8 → произведения могут не влезть) */
    const int64_t sp = ((ex >> 4) * ((py - ay) >> 4)) - ((ey >> 4) * ((px - ax) >> 4));
    const int64_t sq = ((ex >> 4) * ((qy - ay) >> 4)) - ((ey >> 4) * ((qx - ax) >> 4));
    if (sp > 0 || sq > 0 || (sp == 0 && sq == 0)) return 0;
    const int64_t up = ((px - ax) >> 4) * (ex >> 4) + ((py - ay) >> 4) * (ey >> 4);
    const int64_t uq = ((qx - ax) >> 4) * (ex >> 4) + ((qy - ay) >> 4) * (ey >> 4);
    const int64_t ll = (ex >> 4) * (ex >> 4) + (ey >> 4) * (ey >> 4);
    return up >= 0 && up <= ll && uq >= 0 && uq <= ll;
}

/* Проходимый стеновой портал (для тел). */
static const bn_portal *passable_xportal(const bn_world *w, int32_t wall)
{
    const bn_portal *pt = bn_wall_xportal(w, wall);
    if (!pt || (pt->flags & BN_PORTAL_BLOCK) || w->walls[wall].nextsector >= 0) return NULL;
    if (pt->dst_sector < 0 || pt->dst_sector >= w->numsectors || pt->dst_wall < 0 || pt->dst_wall >= w->numwalls) return NULL;
    return pt;
}

static void sprite_z_extent(const bn_sprite *sp, int32_t *top, int32_t *bot)
{
    const int32_t h = (int32_t)sp->yrepeat * SPRITE_H_PER_REPEAT;
    int32_t b = sp->z;
    if (sp->cstat & BN_SPR_CENTER) b += h / 2;
    *bot = b;
    *top = b - h;
}

/* Сбор препятствий в коробке. Обход секторов — через обычные порталы; с portals = 1 (M8) и
 * через проходимые стены-порталы: стены пространства за порталом переносятся в пространство
 * тела, сам портал препятствием не считается (тело переходит его, move_once), а стены своего
 * пространства позади портала (стенки будки за дверью-порталом) отбрасываются. */
typedef struct {
    int32_t  sector;
    bn_xform m;               /* пространство сектора → пространство тела */
    int32_t  entry;           /* стена-портал, через которую вошли в это пространство, −1 — своё */
} qent;

static void xf_q8(const bn_xform *m, int64_t x, int64_t y, int64_t *ox, int64_t *oy)
{
    if (bn_xform_is_identity(m)) { *ox = x; *oy = y; return; }
    bn_xform_q8(m, x, y, ox, oy);
}

static void gather(const bn_world *w, const bn_body_pos *p, const bn_body *b, const box_q8 *bx, obstacles *o, int portals)
{
    static qent queue[MAX_QUEUE];
    uint8_t visited[(BN_MAXSECTORS + 7) / 8];        /* только для своего пространства */
    int32_t qh = 0, qt = 0;
    o->nseg = o->ncirc = o->nxp = o->overflow = 0;
    if (p->sector < 0 || p->sector >= w->numsectors) { o->overflow = 1; return; }
    memset(visited, 0, (size_t)((w->numsectors + 7) / 8));
    visited[p->sector >> 3] |= (uint8_t)(1u << (p->sector & 7));
    queue[qt].sector = p->sector;
    bn_xform_identity(&queue[qt].m);
    queue[qt].entry = -1;
    qt++;
    while (qh < qt) {
        const qent e = queue[qh++];
        const int32_t s = e.sector;
        const int own = bn_xform_is_identity(&e.m) && e.entry < 0;
        bn_body_pos lp = *p;                          /* высоты тела в пространстве сектора */
        lp.ztop -= e.m.dz;
        lp.zbot -= e.m.dz;
        const bn_sector *sec = &w->sectors[s];
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
            const bn_wall *a = &w->walls[i], *c = &w->walls[a->point2];
            int64_t ax, ay, cx, cy;
            xf_q8(&e.m, q8(a->x), q8(a->y), &ax, &ay);
            xf_q8(&e.m, q8(c->x), q8(c->y), &cx, &cy);
            if (!box_hits_seg(bx, ax, ay, cx, cy)) continue;
            if (e.entry >= 0) {                       /* в чужом пространстве — не то, что позади входа */
                const bn_wall *ea = &w->walls[e.entry], *eb = &w->walls[ea->point2];
                if (i == e.entry || behind_line(q8(ea->x), q8(ea->y), q8(eb->x), q8(eb->y), q8(a->x), q8(a->y), q8(c->x), q8(c->y))) continue;
            }
            const bn_portal *pt = portals ? passable_xportal(w, i) : NULL;
            if (pt) {
                if (own && o->nxp < MAX_XP) {
                    xp_t *x = &o->xp[o->nxp++];
                    x->wall = i; x->ax = ax; x->ay = ay; x->bx = cx; x->by = cy;
                }
                bn_xform pf, pinv, nm;
                bn_xform_of_portal(pt, &pf);
                bn_xform_invert(&pf, &pinv);
                bn_xform_then(&pinv, &e.m, &nm);
                int seen = 0;
                for (int32_t k = 0; k < qt && !seen; ++k) seen = queue[k].sector == pt->dst_sector && bn_xform_equal(&queue[k].m, &nm);
                if (seen) continue;
                if (qt >= MAX_QUEUE) { o->overflow = 1; return; }
                queue[qt].sector = pt->dst_sector;
                queue[qt].m = nm;
                queue[qt].entry = pt->dst_wall;
                qt++;
                continue;
            }
            const int blk = wall_blocks(w, i, &lp, b);
            if (blk) {
                const int32_t before = o->nseg;
                add_seg(o, bx, ax, ay, cx, cy, blk == 1, BN_HIT_WALL, i);
                if (o->nseg > before) o->seg[o->nseg - 1].far = !own;
                continue;
            }
            const int32_t n = a->nextsector;
            if (own) {
                if (visited[n >> 3] & (1u << (n & 7))) continue;
                visited[n >> 3] |= (uint8_t)(1u << (n & 7));
            } else {
                int seen = 0;
                for (int32_t k = 0; k < qt && !seen; ++k) seen = queue[k].sector == n && bn_xform_equal(&queue[k].m, &e.m);
                if (seen) continue;
            }
            if (qt >= MAX_QUEUE) { o->overflow = 1; return; }
            queue[qt].sector = n;
            queue[qt].m = e.m;
            queue[qt].entry = e.entry;
            qt++;
        }
        if (!(b->mask & BN_CLIP_SPRITES)) continue;
        for (int32_t j = w->head_sect[s]; j >= 0; j = w->next_sect[j]) {
            const bn_sprite *sp = &w->sprites[j];
            if (j == b->ignore_sprite || !(b->mask & BN_CLIP_BLOCK) || !(sp->cstat & BN_SPR_BLOCK)) continue;
            int32_t st, sb;
            sprite_z_extent(sp, &st, &sb);
            if (sb <= lp.ztop || st >= lp.zbot) continue;           /* не пересекаются по высоте */
            const uint16_t type = sp->cstat & BN_SPR_TYPE_MASK;
            if (type == BN_SPR_TYPE_FLOOR) continue;                  /* мосты — в getzrange */
            if (type == BN_SPR_TYPE_WALL) {
                /* отрезок вдоль (sin a, −cos a), ширина 64·xrepeat/4 (тайл 64 текселя) */
                const int64_t ca = bn_cos_lerp(sp->ang), sa = bn_sin_lerp(sp->ang);
                const int64_t half = (int64_t)sp->xrepeat * 8;        /* единицы XY */
                const int64_t ex = (sa * half) >> 22, ey = (-ca * half) >> 22;   /* Q8 */
                int64_t ax, ay, cx, cy;
                xf_q8(&e.m, q8(sp->x) - ex, q8(sp->y) - ey, &ax, &ay);
                xf_q8(&e.m, q8(sp->x) + ex, q8(sp->y) + ey, &cx, &cy);
                add_seg(o, bx, ax, ay, cx, cy, 0, BN_HIT_SPRITE, j);
                continue;
            }
            const int32_t r = (int32_t)sp->clipdist * 4;
            int64_t sx, sy;
            xf_q8(&e.m, q8(sp->x), q8(sp->y), &sx, &sy);
            const int64_t rq = bn_shl64(r, 8);
            if (sx + rq < bx->x0 || sx - rq > bx->x1 || sy + rq < bx->y0 || sy - rq > bx->y1) continue;
            if (o->ncirc >= MAX_CIRCS) { o->overflow = 1; return; }
            circ_t *ci = &o->circ[o->ncirc++];
            ci->x = sx; ci->y = sy; ci->r = r; ci->index = j;
        }
    }
    /* стены своего пространства позади проходимых порталов — не препятствия */
    if (o->nxp) {
        int32_t k = 0;
        for (int32_t i = 0; i < o->nseg; ++i) {
            const seg_t *sg = &o->seg[i];
            int drop = 0;
            for (int32_t x = 0; x < o->nxp && !drop && !sg->far; ++x)
                drop = behind_line(o->xp[x].ax, o->xp[x].ay, o->xp[x].bx, o->xp[x].by, sg->ax, sg->ay, sg->bx, sg->by);
            if (!drop) o->seg[k++] = *sg;
        }
        o->nseg = k;
    }
}

/* ---- время касания (Q4 относительно тела) ---- */

typedef struct { int32_t t; int64_t nx, ny; } contact;

static int64_t isqrt64s(int64_t v) { return v <= 0 ? 0 : (int64_t)bn_isqrt64((uint64_t)v); }

/* Касание движущейся точки t·r (t ∈ [0, 1]) с кругом (q, rad). */
static int toi_circle(int64_t qx, int64_t qy, int64_t rad, int64_t rx, int64_t ry, int64_t rlen, contact *c)
{
    const int64_t qq = qx * qx + qy * qy, rr = rad * rad, bdot = rx * qx + ry * qy;
    if (qq <= rr) {                                  /* уже внутри: мешает, только если идём внутрь */
        const int64_t ql = isqrt64s(qq);
        if (bdot * 64 > rlen * ql) {
            c->t = 0;
            c->nx = -qx; c->ny = -qy;
            if (c->nx == 0 && c->ny == 0) { c->nx = -rx; c->ny = -ry; }
            return 1;
        }
        return 0;
    }
    if (bdot <= 0) return 0;
    const int64_t a = rx * rx + ry * ry;
    if (a == 0) return 0;
    const int64_t disc = bdot * bdot - a * (qq - rr);
    if (disc < 0) return 0;
    int64_t tn = bdot - isqrt64s(disc);
    if (tn < 0) tn = 0;
    if (tn > a) return 0;
    c->t = (int32_t)bn_muldiv64(tn, 65536, a);
    c->nx = bn_muldiv64(rx, tn, a) - qx;
    c->ny = bn_muldiv64(ry, tn, a) - qy;
    return 1;
}

/* Касание с линейной частью капсулы (отрезок A–B, раздутый на rad). Концы — toi_circle. */
static int toi_line(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t rad,
                    int64_t rx, int64_t ry, int64_t rlen, contact *c)
{
    int64_t ex = bx - ax, ey = by - ay;
    const int64_t len2 = ex * ex + ey * ey;
    if (len2 == 0) return 0;
    int64_t c0 = ey * ax - ex * ay;                  /* cross(e, O − A), O — тело */
    if (c0 < 0) { ex = -ex; ey = -ey; c0 = -c0; int64_t t; t = ax; ax = bx; bx = t; t = ay; ay = by; by = t; }
    const int64_t len = isqrt64s(len2);
    const int64_t rl = rad * len, cr = ex * ry - ey * rx;
    if (c0 >= rl) {
        if (cr >= 0) return 0;
        const int64_t tn = c0 - rl, td = -cr;
        if (tn > td) return 0;
        const int64_t px = bn_muldiv64(rx, tn, td), py = bn_muldiv64(ry, tn, td);
        const int64_t u = (px - ax) * ex + (py - ay) * ey;
        if (u < 0 || u > len2) return 0;
        c->t = (int32_t)bn_muldiv64(tn, 65536, td);
        c->nx = -ey; c->ny = ex;
        return 1;
    }
    const int64_t u0 = -ax * ex - ay * ey;
    if (u0 < 0 || u0 > len2) return 0;
    if (cr * 64 < -(rlen * len)) {                   /* идём внутрь заметно (не скольжение) */
        c->t = 0;
        c->nx = -ey; c->ny = ex;
        return 1;
    }
    return 0;
}

static int seg_active(const seg_t *s, int64_t px, int64_t py)
{
    if (!s->oneside) return 1;
    /* тело справа от A→B (сторона сектора) или на прямой; Q4 — с запасом от переполнения */
    const int64_t ex = (s->bx - s->ax) >> 4, ey = (s->by - s->ay) >> 4;
    const int64_t qx = (px - s->ax) >> 4, qy = (py - s->ay) >> 4;
    return ex * qy - ey * qx >= 0;
}

/* Ближайшее касание за ход r (Q8). 0 — касаний нет. */
static int earliest(const obstacles *o, int64_t px, int64_t py, int64_t rx, int64_t ry, int32_t radius,
                    contact *best, int32_t *btype, int32_t *bindex)
{
    const int64_t rx4 = (rx + 8) >> 4, ry4 = (ry + 8) >> 4;
    const int64_t rlen = isqrt64s(rx4 * rx4 + ry4 * ry4);
    const int64_t R = (int64_t)radius * 16;
    int found = 0;
    best->t = 65537;
    for (int32_t i = 0; i < o->nseg; ++i) {
        const seg_t *s = &o->seg[i];
        if (!seg_active(s, px, py)) continue;
        const int64_t ax = (s->ax - px) >> 4, ay = (s->ay - py) >> 4, bx = (s->bx - px) >> 4, by = (s->by - py) >> 4;
        contact c = { 0, 0, 0 };
        if (toi_line(ax, ay, bx, by, R, rx4, ry4, rlen, &c) && c.t < best->t) { *best = c; *btype = s->type; *bindex = s->index; found = 1; }
        if (toi_circle(ax, ay, R, rx4, ry4, rlen, &c) && c.t < best->t) { *best = c; *btype = s->type; *bindex = s->index; found = 1; }
        if (toi_circle(bx, by, R, rx4, ry4, rlen, &c) && c.t < best->t) { *best = c; *btype = s->type; *bindex = s->index; found = 1; }
    }
    for (int32_t i = 0; i < o->ncirc; ++i) {
        const circ_t *ci = &o->circ[i];
        contact c = { 0, 0, 0 };
        if (toi_circle((ci->x - px) >> 4, (ci->y - py) >> 4, R + (int64_t)ci->r * 16, rx4, ry4, rlen, &c) && c.t < best->t) {
            *best = c; *btype = BN_HIT_SPRITE; *bindex = ci->index; found = 1;
        }
    }
    return found;
}

/* ---- выталкивание ---- */

/* Сдвиг на вектор n (произвольный масштаб) длиной len_q8. */
static void push_along(int64_t *px, int64_t *py, int64_t nx, int64_t ny, int64_t len_q8)
{
    const int64_t nl = isqrt64s(nx * nx + ny * ny);
    if (nl == 0) return;
    *px += bn_muldiv64(nx, len_q8, nl);
    *py += bn_muldiv64(ny, len_q8, nl);
}

/* Сдвиг выталкивания из одного препятствия (Q8) или 0, если пересечения нет. */
static int seg_push(const seg_t *s, int64_t px, int64_t py, int64_t R, int64_t *ox, int64_t *oy)
{
    const int64_t ax = (s->ax - px) >> 4, ay = (s->ay - py) >> 4, bx = (s->bx - px) >> 4, by = (s->by - py) >> 4;
    const int64_t ex = bx - ax, ey = by - ay, len2 = ex * ex + ey * ey;
    int64_t cx = ax, cy = ay;                        /* ближайшая точка отрезка к телу */
    if (len2 > 0) {
        int64_t u = -ax * ex - ay * ey;
        if (u < 0) u = 0;
        if (u > len2) u = len2;
        cx = ax + bn_muldiv64(ex, u, len2);
        cy = ay + bn_muldiv64(ey, u, len2);
    }
    const int64_t d2 = cx * cx + cy * cy;
    if (d2 >= R * R) return 0;
    const int64_t d = isqrt64s(d2);
    int64_t nx = -cx, ny = -cy;                      /* от стены к телу */
    if (d == 0) { nx = -ey; ny = ex; if (ey * ax - ex * ay < 0) { nx = -nx; ny = -ny; } }
    *ox = 0; *oy = 0;
    push_along(ox, oy, nx, ny, (R - d) * 16 + BN_CLIP_EPS_Q8);
    return 1;
}

static int circ_push(const circ_t *ci, int64_t px, int64_t py, int64_t R, int64_t *ox, int64_t *oy)
{
    const int64_t qx = (ci->x - px) >> 4, qy = (ci->y - py) >> 4, rr = R + (int64_t)ci->r * 16;
    const int64_t d2 = qx * qx + qy * qy;
    if (d2 >= rr * rr) return 0;
    const int64_t d = isqrt64s(d2);
    *ox = 0; *oy = 0;
    push_along(ox, oy, d ? -qx : 1, d ? -qy : 0, (rr - d) * 16 + BN_CLIP_EPS_Q8);
    return 1;
}

/* Вытолкнуть тело из препятствий. За проход берутся два самых глубоких пересечения и
 * сдвиг ищется ТОЧНО, из условий n1·Δ = p1, n2·Δ = p2 (n — направление выталкивания,
 * p — нужная глубина): в остром клине это выход вдоль его оси (сдвиг ≈ p / sin угла), в
 * углу — диагональ. Поочерёдные толчки в клине сходились бы очень медленно. Одно
 * пересечение — простой сдвиг. До 8 проходов; 1 — пересечений не осталось.
 *
 * Стены — жёсткое ограничение, круги спрайтов (тела, бочки) — мягкое (M5): если решения нет
 * (тело зажато между стеной и другим телом), побеждает стена; из кругов за вызов тело
 * сдвигается не больше чем на R/4 (меньше запаса коробки BOX_MARGIN, все стены рядом
 * собраны), а в конце идёт проход только по стенам. Иначе тела, вошедшие друг в друга
 * (прыжок под летящего на джетпаке), «выстреливали» за пределы собранных стен. */
static int pushout_pass(const obstacles *o, int64_t *px, int64_t *py, int32_t radius, int with_circles)
{
    const int64_t R = (int64_t)radius * 16;          /* Q4 */
    for (int pass = 0; pass < 8; ++pass) {
        int64_t vx[2] = { 0, 0 }, vy[2] = { 0, 0 }, vd[2] = { 0, 0 }, dx = 0, dy = 0;
        int seg[2] = { 0, 0 };
        int n = 0;
        const int32_t total = o->nseg + (with_circles ? o->ncirc : 0);
        for (int32_t i = 0; i < total; ++i) {
            int hit = i < o->nseg ? (seg_active(&o->seg[i], *px, *py) && seg_push(&o->seg[i], *px, *py, R, &dx, &dy))
                                  : circ_push(&o->circ[i - o->nseg], *px, *py, R, &dx, &dy);
            if (!hit) continue;
            const int64_t d = isqrt64s(dx * dx + dy * dy);
            if (n < 2) { vx[n] = dx; vy[n] = dy; vd[n] = d; seg[n] = i < o->nseg; ++n; }
            else if (d > vd[1]) { vx[1] = dx; vy[1] = dy; vd[1] = d; seg[1] = i < o->nseg; }
            if (n == 2 && vd[1] > vd[0]) {
                int64_t t;
                int u;
                t = vx[0]; vx[0] = vx[1]; vx[1] = t;
                t = vy[0]; vy[0] = vy[1]; vy[1] = t;
                t = vd[0]; vd[0] = vd[1]; vd[1] = t;
                u = seg[0]; seg[0] = seg[1]; seg[1] = u;
            }
        }
        if (n == 0) return 1;
        if (n == 1 || vd[1] == 0) { *px += vx[0]; *py += vy[0]; continue; }
        /* направления в Q16 и решение 2×2 */
        const int64_t ax = bn_muldiv64(vx[0], 65536, vd[0]), ay = bn_muldiv64(vy[0], 65536, vd[0]);
        const int64_t bx = bn_muldiv64(vx[1], 65536, vd[1]), by = bn_muldiv64(vy[1], 65536, vd[1]);
        const int64_t det = ax * by - ay * bx;                             /* Q32 */
        const int64_t tiny = INT64_C(1) << 26;                             /* ≈ 0,9° */
        if (det < tiny && det > -tiny) {
            /* почти параллельно: в одну сторону — большее; навстречу места нет — стена важнее
             * круга, иначе глубже */
            const int k = (seg[1] && !seg[0]) ? 1 : 0;
            *px += vx[k];
            *py += vy[k];
            continue;
        }
        int64_t sx = bn_muldiv64(vd[0] * by - ay * vd[1], 65536, det);
        int64_t sy = bn_muldiv64(ax * vd[1] - vd[0] * bx, 65536, det);
        const int64_t sl = isqrt64s(sx * sx + sy * sy), cap = R * 64;      /* не дальше 4R за проход */
        if (sl > cap) { sx = bn_muldiv64(sx, cap, sl); sy = bn_muldiv64(sy, cap, sl); }
        *px += sx;
        *py += sy;
    }
    return 0;
}

static int pushout(const obstacles *o, int64_t *px, int64_t *py, int32_t radius)
{
    if (o->ncirc == 0) return pushout_pass(o, px, py, radius, 0);
    /* с кругами: сдвиг за вызов не больше R/4 (тела расходятся плавно), потом — стены */
    const int64_t x0 = *px, y0 = *py, cap = bn_shl64(radius, 8) / 4;
    int all = pushout_pass(o, px, py, radius, 1);
    const int64_t mx = *px - x0, my = *py - y0, ml = isqrt64s(mx * mx + my * my);
    if (ml > cap) { *px = x0 + bn_muldiv64(mx, cap, ml); *py = y0 + bn_muldiv64(my, cap, ml); all = 0; }
    const int walls = pushout_pass(o, px, py, radius, 0);
    return all && walls;
}

static void make_box(const bn_body_pos *p, int64_t dx, int64_t dy, int32_t radius, box_q8 *bx)
{
    const int64_t m = bn_shl64((int64_t)radius + BOX_MARGIN, 8);
    const int64_t ex = p->x_q8 + dx, ey = p->y_q8 + dy;
    bx->x0 = (p->x_q8 < ex ? p->x_q8 : ex) - m;
    bx->x1 = (p->x_q8 > ex ? p->x_q8 : ex) + m;
    bx->y0 = (p->y_q8 < ey ? p->y_q8 : ey) - m;
    bx->y1 = (p->y_q8 > ey ? p->y_q8 : ey) + m;
}

/* Сектор после сдвига; −1 — тело оказалось вне карты. */
static int32_t settle_sector(const bn_world *w, const bn_body_pos *p, int32_t hint)
{
    const bn_coord x = (bn_coord)(p->x_q8 >> 8), y = (bn_coord)(p->y_q8 >> 8);
    int32_t s = bn_updatesector_z(w, x, y, (p->ztop + p->zbot) / 2, hint);
    if (s < 0) s = bn_updatesector(w, x, y, hint);
    return s;
}

/* M8: центр тела прошёл через проходимую стену-портал (с её стороны сектора на обратную) на
 * пути start → (x, y)? Индекс в o->xp или −1. */
static int32_t crossed_xportal(const obstacles *o, int64_t sx, int64_t sy, int64_t x, int64_t y)
{
    for (int32_t k = 0; k < o->nxp; ++k) {
        const xp_t *q = &o->xp[k];
        const int64_t ex = (q->bx - q->ax) >> 4, ey = (q->by - q->ay) >> 4;
        const int64_t s0 = ex * ((sy - q->ay) >> 4) - ey * ((sx - q->ax) >> 4);
        const int64_t s1 = ex * ((y - q->ay) >> 4) - ey * ((x - q->ax) >> 4);
        if (!(s0 > 0 && s1 <= 0)) continue;
        /* точка пересечения пути с прямой портала — в пределах стены */
        const int64_t ix = sx + bn_muldiv64(x - sx, s0, s0 - s1), iy = sy + bn_muldiv64(y - sy, s0, s0 - s1);
        const int64_t u = ((ix - q->ax) >> 4) * ex + ((iy - q->ay) >> 4) * ey, ll = ex * ex + ey * ey;
        if (u >= 0 && u <= ll) return k;
    }
    return -1;
}

static int32_t move_once(const bn_world *w, bn_body_pos *p, int64_t dx, int64_t dy, const bn_body *b, bn_cliphit *hit,
                         int portals, bn_xform *xf, int32_t *crossed)
{
    static obstacles o;   /* ~60 КБ: не на стеке (wasm). Не реентерабельно — физика однопоточна. */
    box_q8 bx;
    *crossed = 0;
    make_box(p, dx, dy, b->radius, &bx);
    gather(w, p, b, &bx, &o, portals);
    if (o.overflow) { hit->type = BN_HIT_WALL; hit->index = -1; return hit->type; }
    const bn_body_pos start = *p;
    hit->type = BN_HIT_NONE;
    hit->index = -1;
    int64_t rx = dx, ry = dy;
    for (int iter = 0; iter < 4 && (rx || ry); ++iter) {
        contact c = { 0, 0, 0 };
        int32_t type = 0, index = -1;
        if (!earliest(&o, p->x_q8, p->y_q8, rx, ry, b->radius, &c, &type, &index)) {
            p->x_q8 += rx;
            p->y_q8 += ry;
            rx = ry = 0;
            break;
        }
        const int64_t mvx = bn_muldiv64(rx, c.t, 65536), mvy = bn_muldiv64(ry, c.t, 65536);
        /* остановиться на ε раньше касания — вдоль своего хода: в узком месте отход по
         * нормали толкал бы тело в соседнюю стену */
        const int64_t ml = isqrt64s(mvx * mvx + mvy * mvy);
        if (ml > BN_CLIP_EPS_Q8) {
            p->x_q8 += mvx - bn_muldiv64(mvx, BN_CLIP_EPS_Q8, ml);
            p->y_q8 += mvy - bn_muldiv64(mvy, BN_CLIP_EPS_Q8, ml);
        }
        if (hit->type == BN_HIT_NONE) { hit->type = type; hit->index = index; }
        rx -= mvx;
        ry -= mvy;
        /* скольжение: убрать составляющую вдоль нормали, если она ведёт внутрь */
        const int64_t dot = rx * c.nx + ry * c.ny, nn = c.nx * c.nx + c.ny * c.ny;
        if (dot < 0 && nn > 0) {
            rx -= bn_muldiv64(c.nx, dot, nn);
            ry -= bn_muldiv64(c.ny, dot, nn);
        }
    }
    /* M8: переход через стену-портал — тело в пространство за ним, дальше всё там */
    const int32_t k = portals ? crossed_xportal(&o, start.x_q8, start.y_q8, p->x_q8, p->y_q8) : -1;
    if (k >= 0) {
        const bn_portal *pt = passable_xportal(w, o.xp[k].wall);
        bn_xform t;
        bn_xform_of_portal(pt, &t);
        bn_xform_q8(&t, p->x_q8, p->y_q8, &p->x_q8, &p->y_q8);
        p->ztop += t.dz;
        p->zbot += t.dz;
        p->sector = pt->dst_sector;
        if (xf) bn_xform_then(xf, &t, xf);
        *crossed = 1 + t.q;
        make_box(p, 0, 0, b->radius, &bx);
        gather(w, p, b, &bx, &o, portals);
        if (!o.overflow) pushout(&o, &p->x_q8, &p->y_q8, b->radius);
        const int32_t ns = settle_sector(w, p, pt->dst_sector);
        if (ns >= 0) p->sector = ns;
        return hit->type;
    }
    pushout(&o, &p->x_q8, &p->y_q8, b->radius);
    const int32_t s = settle_sector(w, p, start.sector);
    if (s < 0) {                                   /* за пределы карты не выпускаем */
        *p = start;
        if (hit->type == BN_HIT_NONE) { hit->type = BN_HIT_WALL; hit->index = -1; }
        return hit->type;
    }
    p->sector = s;
    return hit->type;
}

static int32_t clipmove_impl(const bn_world *w, bn_body_pos *p, int64_t dx_q8, int64_t dy_q8, const bn_body *b,
                             bn_cliphit *hit, int portals, bn_xform *xf)
{
    bn_cliphit first = { BN_HIT_NONE, -1 };
    if (xf) bn_xform_identity(xf);
    const int64_t ax = dx_q8 < 0 ? -dx_q8 : dx_q8, ay = dy_q8 < 0 ? -dy_q8 : dy_q8;
    const int64_t maxd = ax > ay ? ax : ay;
    const int64_t nsub = maxd / ((int64_t)BN_CLIP_MAXSTEP << 8) + 1;
    int32_t q = 0;                                  /* поворот после переходов: подшаги — уже там */
    for (int64_t k = 0; k < nsub; ++k) {
        int64_t sx = bn_muldiv64(dx_q8, k + 1, nsub) - bn_muldiv64(dx_q8, k, nsub);
        int64_t sy = bn_muldiv64(dy_q8, k + 1, nsub) - bn_muldiv64(dy_q8, k, nsub);
        if (q) bn_xform_rotate(q, sx, sy, &sx, &sy);
        bn_cliphit h;
        int32_t crossed = 0;
        move_once(w, p, sx, sy, b, &h, portals, xf, &crossed);
        if (crossed) q = (q + crossed - 1) & 3;
        if (first.type == BN_HIT_NONE && h.type != BN_HIT_NONE) first = h;
    }
    if (hit) *hit = first;
    return first.type;
}

int32_t bn_clipmove(const bn_world *w, bn_body_pos *p, int64_t dx_q8, int64_t dy_q8, const bn_body *b, bn_cliphit *hit)
{
    return clipmove_impl(w, p, dx_q8, dy_q8, b, hit, 0, NULL);
}

int32_t bn_clipmove_xf(const bn_world *w, bn_body_pos *p, int64_t dx_q8, int64_t dy_q8, const bn_body *b, bn_cliphit *hit,
                       bn_xform *xf)
{
    return clipmove_impl(w, p, dx_q8, dy_q8, b, hit, 1, xf);
}

int32_t bn_pushmove(const bn_world *w, bn_body_pos *p, const bn_body *b)
{
    static obstacles o;
    box_q8 bx;
    make_box(p, 0, 0, b->radius, &bx);
    gather(w, p, b, &bx, &o, 0);
    if (o.overflow) return -1;
    const bn_body_pos start = *p;
    const int ok = pushout(&o, &p->x_q8, &p->y_q8, b->radius);
    const int32_t s = settle_sector(w, p, start.sector);
    if (s < 0) { *p = start; return -1; }
    p->sector = s;
    return ok ? 0 : -1;
}

/* ---- высоты вокруг тела ---- */

/* Ближайшая точка отрезка стены к точке (Q8) и квадрат расстояния (Q8²). */
static int64_t closest_on_wall(const bn_world *w, int32_t wi, int64_t px, int64_t py, bn_coord *cx, bn_coord *cy)
{
    const bn_wall *a = &w->walls[wi], *b = &w->walls[a->point2];
    const int64_t ax = q8(a->x), ay = q8(a->y);
    const int64_t ex = (int64_t)b->x - a->x, ey = (int64_t)b->y - a->y;    /* единицы */
    const int64_t len2 = ex * ex + ey * ey;
    int64_t qx = px - ax, qy = py - ay;                                     /* Q8 */
    int64_t ox = ax, oy = ay;
    if (len2 > 0) {
        int64_t u = bn_muldiv64(qx, ex, 1) + bn_muldiv64(qy, ey, 1);       /* Q8·единицы */
        if (u < 0) u = 0;
        if (u > bn_shl64(len2, 8)) u = bn_shl64(len2, 8);
        ox = ax + bn_muldiv64(ex, u, len2);
        oy = ay + bn_muldiv64(ey, u, len2);
    }
    if (cx) *cx = (bn_coord)(ox >> 8);
    if (cy) *cy = (bn_coord)(oy >> 8);
    const int64_t dx = (px - ox) >> 4, dy = (py - oy) >> 4;                /* Q4: квадрат влезает */
    return (dx * dx + dy * dy) * 256;
}

int64_t bn_clip_dist2_to_wall(const bn_world *w, int32_t wall, int64_t x_q8, int64_t y_q8)
{
    return closest_on_wall(w, wall, x_q8, y_q8, NULL, NULL);
}

/* M8: высота пола (потолка) сектора s в точке — сквозь проходимые плоскости-порталы: пол этажа
 * ниже (потолок выше), пересчитанный в пространство s. Вода держит на BN_CLIP_WADE под
 * поверхностью, если тело не ныряет. */
static bn_coord plane_through(const bn_world *w, int32_t s, int64_t x_q8, int64_t y_q8, int is_floor, const bn_body *b)
{
    int32_t dz = 0;
    for (int k = 0; k < 8; ++k) {
        bn_coord cz, fz;
        bn_getzsofslope(w, s, (bn_coord)(x_q8 >> 8), (bn_coord)(y_q8 >> 8), &cz, &fz);
        const bn_coord z = is_floor ? fz : cz;
        const bn_portal *pt = bn_plane_xportal(w, s, is_floor);
        if (!pt || (pt->flags & BN_PORTAL_BLOCK) || pt->dst_sector < 0 || pt->dst_sector >= w->numsectors) return z - dz;
        if ((pt->flags & BN_PORTAL_WATER) && is_floor && !(b->mask & BN_CLIP_DIVE)) return z + BN_CLIP_WADE - dz;
        bn_xform t;
        bn_xform_of_portal(pt, &t);
        bn_xform_q8(&t, x_q8, y_q8, &x_q8, &y_q8);
        dz += t.dz;
        s = pt->dst_sector;
    }
    return is_floor ? INT32_MAX / 2 : INT32_MIN / 2;
}

void bn_getzrange(const bn_world *w, const bn_body_pos *p, const bn_body *b, bn_zrange *out)
{
    out->ceilhit.type = out->florhit.type = BN_HIT_SECTOR;
    out->ceilhit.index = out->florhit.index = p->sector;
    if (p->sector < 0 || p->sector >= w->numsectors) {
        out->ceilz = INT32_MIN / 2;
        out->florz = INT32_MAX / 2;
        return;
    }
    out->ceilz = plane_through(w, p->sector, p->x_q8, p->y_q8, 0, b);
    out->florz = plane_through(w, p->sector, p->x_q8, p->y_q8, 1, b);

    /* соседи считаются, если круг заходит на них больше чем на 1 единицу: касание на доли
     * единицы (округление у непроходимой ступеньки) не должно поднимать тело на чужой пол */
    const int64_t rin = b->radius > 1 ? (int64_t)b->radius - 1 : 1;
    const int64_t r2 = rin * rin * 65536;                              /* Q8² */
    uint8_t visited[(BN_MAXSECTORS + 7) / 8];
    int32_t queue[MAX_QUEUE];
    int32_t qh = 0, qt = 0;
    memset(visited, 0, (size_t)((w->numsectors + 7) / 8));
    visited[p->sector >> 3] |= (uint8_t)(1u << (p->sector & 7));
    queue[qt++] = p->sector;
    while (qh < qt) {
        const int32_t s = queue[qh++];
        const bn_sector *sec = &w->sectors[s];
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
            const int32_t n = w->walls[i].nextsector;
            if (n < 0 || (visited[n >> 3] & (1u << (n & 7)))) continue;
            bn_coord ox, oy;
            if (closest_on_wall(w, i, p->x_q8, p->y_q8, &ox, &oy) >= r2) continue;
            const bn_coord nf = plane_through(w, n, bn_shl64(ox, 8), bn_shl64(oy, 8), 1, b);
            const bn_coord nc = plane_through(w, n, bn_shl64(ox, 8), bn_shl64(oy, 8), 0, b);
            /* пол соседа, на который можно встать (не выше ступеньки), и потолок над головой */
            if (nf < out->florz && nf >= p->zbot - b->step) { out->florz = nf; out->florhit.type = BN_HIT_SECTOR; out->florhit.index = n; }
            if (nc > out->ceilz && nc <= p->ztop) { out->ceilz = nc; out->ceilhit.type = BN_HIT_SECTOR; out->ceilhit.index = n; }
            visited[n >> 3] |= (uint8_t)(1u << (n & 7));
            if (qt < MAX_QUEUE) queue[qt++] = n;
        }
        if (!(b->mask & BN_CLIP_SPRITES) || !(b->mask & BN_CLIP_BLOCK)) continue;
        /* FLOOR-спрайты с BLOCK — мосты: прямоугольник 64·repeat/4 (тайл 64), раздутый на радиус */
        for (int32_t j = w->head_sect[s]; j >= 0; j = w->next_sect[j]) {
            const bn_sprite *sp = &w->sprites[j];
            if (j == b->ignore_sprite || !(sp->cstat & BN_SPR_BLOCK) || (sp->cstat & BN_SPR_TYPE_MASK) != BN_SPR_TYPE_FLOOR) continue;
            const int64_t ca = bn_cos_lerp(sp->ang) >> 14, sa = bn_sin_lerp(sp->ang) >> 14;     /* Q16 */
            const int64_t dx = (p->x_q8 - q8(sp->x)) >> 8, dy = (p->y_q8 - q8(sp->y)) >> 8;    /* единицы */
            const int64_t lu = (-dx * sa + dy * ca) >> 16, lv = (dx * ca + dy * sa) >> 16;
            const int64_t hw = (int64_t)sp->xrepeat * 8 + b->radius, hh = (int64_t)sp->yrepeat * 8 + b->radius;
            if (lu < -hw || lu > hw || lv < -hh || lv > hh) continue;
            if (sp->z < out->florz && sp->z >= p->zbot - b->step) { out->florz = sp->z; out->florhit.type = BN_HIT_SPRITE; out->florhit.index = j; }
            if (sp->z > out->ceilz && sp->z <= p->ztop) { out->ceilz = sp->z; out->ceilhit.type = BN_HIT_SPRITE; out->ceilhit.index = j; }
        }
    }
}
