#include "bn_map_builder.h"
#include "bn_geom.h"
#include "bn_portal.h"
#include "core/bn_fixed.h"
#include <stdlib.h>
#include <string.h>

static void default_plane(bn_plane *p, bn_coord z)
{
    memset(p, 0, sizeof *p);
    p->z = z;
    p->portal = -1;
}

int32_t bn_mb_begin_sector(bn_world *w, bn_coord ceilz, bn_coord floorz)
{
    if (w->numsectors >= BN_MAXSECTORS) return -1;
    int32_t s = w->numsectors++;
    bn_sector *sec = &w->sectors[s];
    memset(sec, 0, sizeof *sec);
    sec->wallptr = w->numwalls;
    sec->wallnum = 0;
    default_plane(&sec->ceiling, ceilz);
    default_plane(&sec->floor, floorz);
    w->derived_ok = 0;
    return s;
}

int bn_mb_add_loop(bn_world *w, const bn_point *pts, int32_t n)
{
    if (w->numsectors == 0 || n < 3 || w->numwalls + n > BN_MAXWALLS) return -1;
    bn_sector *sec = &w->sectors[w->numsectors - 1];
    if (sec->wallptr + sec->wallnum != w->numwalls) return -1;   /* стены сектора — последние */
    int is_outer = sec->wallnum == 0;

    int64_t area2 = 0;
    for (int32_t i = 0; i < n; ++i) {
        const bn_point *p = &pts[i], *q = &pts[(i + 1) % n];
        area2 += (int64_t)p->x * q->y - (int64_t)q->x * p->y;
    }
    if (area2 == 0) return -1;
    int reverse = is_outer ? (area2 < 0) : (area2 > 0);

    int32_t first = w->numwalls;
    for (int32_t k = 0; k < n; ++k) {
        const bn_point *p = &pts[reverse ? (n - 1 - k) : k];
        bn_wall *wl = &w->walls[first + k];
        memset(wl, 0, sizeof *wl);
        wl->x = p->x;
        wl->y = p->y;
        wl->point2 = k + 1 < n ? first + k + 1 : first;
        wl->nextwall = wl->nextsector = -1;
        wl->portal = -1;
        wl->yrepeat = 8;
    }
    /* xrepeat по длине стены: xrepeat·8 текселей на стену → 8 единиц на тексель, как
     * при yrepeat 8 по вертикали (квадратные тексели; M2, sw8_render.c). */
    for (int32_t k = 0; k < n; ++k) {
        bn_wall *wl = &w->walls[first + k];
        const bn_wall *nx = &w->walls[wl->point2];
        int32_t len = bn_length2d(nx->x - wl->x, nx->y - wl->y);
        wl->xrepeat = (uint8_t)bn_clamp32((len + 32) / 64, 1, 255);
    }
    w->numwalls += n;
    sec->wallnum += n;
    w->derived_ok = 0;
    return 0;
}

int bn_mb_add_rect(bn_world *w, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1)
{
    bn_point p[4] = { {x0, y0}, {x1, y0}, {x1, y1}, {x0, y1} };
    return bn_mb_add_loop(w, p, 4);
}

typedef struct { bn_coord x1, y1, x2, y2; int32_t wall; } edge_key;

static int cmp_edge(const void *a, const void *b)
{
    const edge_key *p = (const edge_key *)a, *q = (const edge_key *)b;
    if (p->x1 != q->x1) return p->x1 < q->x1 ? -1 : 1;
    if (p->y1 != q->y1) return p->y1 < q->y1 ? -1 : 1;
    if (p->x2 != q->x2) return p->x2 < q->x2 ? -1 : 1;
    if (p->y2 != q->y2) return p->y2 < q->y2 ? -1 : 1;
    return p->wall < q->wall ? -1 : (p->wall > q->wall);   /* полный порядок → детерминизм qsort */
}

/* Первый индекс в отсортированном массиве с ключом >= (x1,y1,x2,y2). */
static int32_t lower_bound(const edge_key *e, int32_t n, bn_coord x1, bn_coord y1, bn_coord x2, bn_coord y2)
{
    edge_key k = { x1, y1, x2, y2, INT32_MIN };
    int32_t lo = 0, hi = n;
    while (lo < hi) {
        int32_t mid = lo + (hi - lo) / 2;
        if (cmp_edge(&e[mid], &k) < 0) lo = mid + 1; else hi = mid;
    }
    return lo;
}

int32_t bn_mb_link_portals(bn_world *w, int32_t *ambiguous)
{
    int32_t n = w->numwalls, linked = 0, amb = 0;
    if (ambiguous) *ambiguous = 0;
    if (n == 0) return 0;
    int32_t *sect_of = (int32_t *)malloc((size_t)n * sizeof(int32_t));
    edge_key *e = (edge_key *)malloc((size_t)n * sizeof(edge_key));
    if (!sect_of || !e) { free(sect_of); free(e); return -1; }
    for (int32_t s = 0; s < w->numsectors; ++s)
        for (int32_t i = w->sectors[s].wallptr; i < w->sectors[s].wallptr + w->sectors[s].wallnum; ++i)
            sect_of[i] = s;
    for (int32_t i = 0; i < n; ++i) {
        const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
        edge_key k = { a->x, a->y, b->x, b->y, i };
        e[i] = k;
    }
    qsort(e, (size_t)n, sizeof *e, cmp_edge);

    for (int32_t i = 0; i < n; ++i) {
        bn_wall *a = &w->walls[i];
        const bn_wall *b = &w->walls[a->point2];
        /* ищем обратное ребро b→a в другом секторе */
        int32_t k = lower_bound(e, n, b->x, b->y, a->x, a->y);
        int32_t found = -1, candidates = 0;
        for (; k < n && e[k].x1 == b->x && e[k].y1 == b->y && e[k].x2 == a->x && e[k].y2 == a->y; ++k) {
            int32_t j = e[k].wall;
            if (sect_of[j] == sect_of[i]) continue;
            candidates++;
            if (found < 0 && w->walls[j].nextwall < 0) found = j;
        }
        if (candidates > 1) amb++;          /* считаем и для уже связанных стен */
        if (a->nextwall < 0 && found >= 0) {
            a->nextwall = found;
            a->nextsector = sect_of[found];
            w->walls[found].nextwall = i;
            w->walls[found].nextsector = sect_of[i];
            linked++;
        }
    }
    free(sect_of);
    free(e);
    if (ambiguous) *ambiguous = amb;
    return linked;
}

/* ---- M8: порталы (ADR-0009) ---- */

static int32_t mb_sector_of_wall(const bn_world *w, int32_t wall)
{
    for (int32_t s = 0; s < w->numsectors; ++s)
        if (wall >= w->sectors[s].wallptr && wall < w->sectors[s].wallptr + w->sectors[s].wallnum) return s;
    return -1;
}

static int mb_add_pair(bn_world *w, const bn_xform *t, int32_t sa, int32_t wa, int32_t sb, int32_t wb, uint16_t flags,
                       int32_t *pa, int32_t *pb)
{
    if (w->numportals + 2 > BN_MAXPORTALS) return -1;
    bn_xform inv;
    bn_xform_invert(t, &inv);
    bn_portal *f = &w->portals[w->numportals], *r = &w->portals[w->numportals + 1];
    f->dst_sector = sb; f->dst_wall = wb;
    f->dx = t->dx; f->dy = t->dy; f->dz = t->dz; f->rot = (bn_angle)t->q * BN_ANG_QUARTER; f->flags = flags;
    r->dst_sector = sa; r->dst_wall = wa;
    r->dx = inv.dx; r->dy = inv.dy; r->dz = inv.dz; r->rot = (bn_angle)inv.q * BN_ANG_QUARTER; r->flags = flags;
    *pa = w->numportals;
    *pb = w->numportals + 1;
    w->numportals += 2;
    return 0;
}

int bn_mb_link_wall_portal(bn_world *w, int32_t wall_a, int32_t wall_b, uint16_t flags)
{
    if (wall_a < 0 || wall_a >= w->numwalls || wall_b < 0 || wall_b >= w->numwalls || wall_a == wall_b) return -1;
    const int32_t sa = mb_sector_of_wall(w, wall_a), sb = mb_sector_of_wall(w, wall_b);
    const bn_wall *a0 = &w->walls[wall_a], *a1 = &w->walls[a0->point2];
    const bn_wall *b0 = &w->walls[wall_b], *b1 = &w->walls[b0->point2];
    for (int32_t q = 0; q < 4; ++q) {
        int64_t rx, ry, ex, ey;
        bn_xform_rotate(q, (int64_t)a1->x - a0->x, (int64_t)a1->y - a0->y, &ex, &ey);
        if (ex != (int64_t)b0->x - b1->x || ey != (int64_t)b0->y - b1->y) continue;
        bn_xform_rotate(q, a0->x, a0->y, &rx, &ry);
        bn_xform t;
        t.q = q;
        t.dx = (bn_coord)((int64_t)b1->x - rx);
        t.dy = (bn_coord)((int64_t)b1->y - ry);
        t.dz = w->sectors[sb].floor.z - w->sectors[sa].floor.z;
        int32_t pa, pb;
        if (mb_add_pair(w, &t, sa, wall_a, sb, wall_b, flags, &pa, &pb)) return -1;
        w->walls[wall_a].portal = pa;
        w->walls[wall_b].portal = pb;
        return 0;
    }
    return -1;
}

int bn_mb_link_plane_portal(bn_world *w, int32_t upper, int32_t lower, uint16_t flags)
{
    if (upper < 0 || upper >= w->numsectors || lower < 0 || lower >= w->numsectors || upper == lower) return -1;
    const bn_sector *su = &w->sectors[upper], *sl = &w->sectors[lower];
    /* внешние контуры: первый контур сектора (так строит bn_mb_add_loop) */
    int32_t nu = 0, nl = 0;
    bn_loop_area2(w, su->wallptr, &nu);
    bn_loop_area2(w, sl->wallptr, &nl);
    if (nu != nl || nu < 3) return -1;
    for (int32_t q = 0; q < 4; ++q) {
        for (int32_t k = 0; k < nl; ++k) {
            int64_t rx, ry;
            bn_xform_rotate(q, w->walls[su->wallptr].x, w->walls[su->wallptr].y, &rx, &ry);
            bn_xform t;
            t.q = q;
            t.dx = (bn_coord)((int64_t)w->walls[sl->wallptr + k].x - rx);
            t.dy = (bn_coord)((int64_t)w->walls[sl->wallptr + k].y - ry);
            t.dz = sl->ceiling.z - su->floor.z;
            int ok = 1;
            for (int32_t i = 0; i < nu && ok; ++i) {
                bn_coord x, y;
                bn_xform_xy(&t, w->walls[su->wallptr + i].x, w->walls[su->wallptr + i].y, &x, &y);
                const bn_wall *o = &w->walls[sl->wallptr + (k + i) % nl];
                ok = o->x == x && o->y == y;
            }
            if (!ok) continue;
            int32_t pa, pb;
            if (mb_add_pair(w, &t, upper, -1, lower, -1, flags, &pa, &pb)) return -1;
            w->sectors[upper].floor.portal = pa;
            w->sectors[lower].ceiling.portal = pb;
            return 0;
        }
    }
    return -1;
}
