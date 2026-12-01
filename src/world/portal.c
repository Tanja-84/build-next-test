/*
 * portal.c — преобразования порталов и общие запросы (M8, ADR-0009), см. bn_portal.h.
 */
#include "bn_portal.h"
#include <string.h>
#include "bn_geom.h"

void bn_xform_of_portal(const bn_portal *p, bn_xform *t)
{
    t->q = (int32_t)((p->rot >> 30) & 3u);
    t->dx = p->dx;
    t->dy = p->dy;
    t->dz = p->dz;
}

void bn_xform_rotate(int32_t q, int64_t x, int64_t y, int64_t *ox, int64_t *oy)
{
    switch (q & 3) {
    case 1:  *ox = -y; *oy = x;  break;
    case 2:  *ox = -x; *oy = -y; break;
    case 3:  *ox = y;  *oy = -x; break;
    default: *ox = x;  *oy = y;  break;
    }
}

void bn_xform_xy(const bn_xform *t, bn_coord x, bn_coord y, bn_coord *ox, bn_coord *oy)
{
    int64_t rx, ry;
    bn_xform_rotate(t->q, x, y, &rx, &ry);
    *ox = (bn_coord)(rx + t->dx);
    *oy = (bn_coord)(ry + t->dy);
}

void bn_xform_q8(const bn_xform *t, int64_t x_q8, int64_t y_q8, int64_t *ox, int64_t *oy)
{
    int64_t rx, ry;
    bn_xform_rotate(t->q, x_q8, y_q8, &rx, &ry);
    *ox = rx + (int64_t)t->dx * 256;
    *oy = ry + (int64_t)t->dy * 256;
}

void bn_xform_invert(const bn_xform *t, bn_xform *out)
{
    /* p = R·x + d  ⇒  x = R⁻¹·p − R⁻¹·d */
    const int32_t iq = (4 - (t->q & 3)) & 3;
    int64_t rx, ry;
    bn_xform_rotate(iq, t->dx, t->dy, &rx, &ry);
    out->q = iq;
    out->dx = (bn_coord)-rx;
    out->dy = (bn_coord)-ry;
    out->dz = -t->dz;
}

void bn_xform_then(const bn_xform *first, const bn_xform *second, bn_xform *out)
{
    /* second(first(x)) = R2·(R1·x + d1) + d2 = (R2·R1)·x + (R2·d1 + d2) */
    int64_t rx, ry;
    bn_xform_rotate(second->q, first->dx, first->dy, &rx, &ry);
    bn_xform r;
    r.q = (first->q + second->q) & 3;
    r.dx = (bn_coord)(rx + second->dx);
    r.dy = (bn_coord)(ry + second->dy);
    r.dz = first->dz + second->dz;
    *out = r;
}

int bn_xform_equal(const bn_xform *a, const bn_xform *b)
{
    return (a->q & 3) == (b->q & 3) && a->dx == b->dx && a->dy == b->dy && a->dz == b->dz;
}

const bn_portal *bn_wall_xportal(const bn_world *w, int32_t wall)
{
    if (wall < 0 || wall >= w->numwalls) return NULL;
    const int32_t p = w->walls[wall].portal;
    return p >= 0 && p < w->numportals ? &w->portals[p] : NULL;
}

const bn_portal *bn_plane_xportal(const bn_world *w, int32_t sector, int floor)
{
    if (sector < 0 || sector >= w->numsectors) return NULL;
    const int32_t p = floor ? w->sectors[sector].floor.portal : w->sectors[sector].ceiling.portal;
    return p >= 0 && p < w->numportals ? &w->portals[p] : NULL;
}

int32_t bn_portal_settle_z(const bn_world *w, int32_t sector, int64_t *x_q8, int64_t *y_q8, int32_t *z, bn_xform *acc)
{
    if (acc) bn_xform_identity(acc);
    for (int k = 0; k < 8 && sector >= 0 && sector < w->numsectors; ++k) {
        bn_coord cz, fz;
        bn_getzsofslope(w, sector, (bn_coord)(*x_q8 >> 8), (bn_coord)(*y_q8 >> 8), &cz, &fz);
        const bn_portal *p = NULL;
        if (*z > fz) p = bn_plane_xportal(w, sector, 1);
        else if (*z < cz) p = bn_plane_xportal(w, sector, 0);
        if (!p || (p->flags & BN_PORTAL_BLOCK) || p->dst_sector < 0 || p->dst_sector >= w->numsectors) break;
        bn_xform t;
        bn_xform_of_portal(p, &t);
        bn_xform_q8(&t, *x_q8, *y_q8, x_q8, y_q8);
        *z += t.dz;
        if (acc) bn_xform_then(acc, &t, acc);
        sector = p->dst_sector;
    }
    return sector;
}

int bn_portal_path(const bn_world *w, int32_t from, int32_t to, int32_t max_sectors, bn_xform *out)
{
    bn_xform_identity(out);
    if (from < 0 || from >= w->numsectors || to < 0 || to >= w->numsectors) return -1;
    if (from == to) return 0;
    static uint8_t seen[(BN_MAXSECTORS + 7) / 8];
    static int32_t queue[BN_MAXSECTORS];
    static bn_xform xf[BN_MAXSECTORS];       /* преобразование from → сектор очереди */
    memset(seen, 0, (size_t)((w->numsectors + 7) / 8));
    int32_t qh = 0, qt = 0;
    seen[from >> 3] |= (uint8_t)(1u << (from & 7));
    queue[qt] = from;
    bn_xform_identity(&xf[qt]);
    qt++;
    while (qh < qt && qh < max_sectors) {
        const int32_t s = queue[qh];
        const bn_xform cur = xf[qh];
        qh++;
        const bn_sector *sec = &w->sectors[s];
        /* соседи: стены (обычные и порталы), затем пол и потолок */
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum + 2; ++i) {
            int32_t n = -1;
            bn_xform t;
            bn_xform_identity(&t);
            const bn_portal *p = NULL;
            if (i < sec->wallptr + sec->wallnum) {
                n = w->walls[i].nextsector;
                if (n < 0) p = bn_wall_xportal(w, i);
            } else {
                p = bn_plane_xportal(w, s, i == sec->wallptr + sec->wallnum);
            }
            if (p) { n = p->dst_sector; bn_xform_of_portal(p, &t); }
            if (n < 0 || n >= w->numsectors || (seen[n >> 3] & (1u << (n & 7)))) continue;
            bn_xform nt;
            bn_xform_then(&cur, &t, &nt);
            if (n == to) { *out = nt; return 0; }
            if (qt >= BN_MAXSECTORS) continue;
            seen[n >> 3] |= (uint8_t)(1u << (n & 7));
            queue[qt] = n;
            xf[qt] = nt;
            qt++;
        }
    }
    return -1;
}
