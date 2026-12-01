/* mesh.c — сектора, плоскости, части стен и сетка карты (M9, ADR-0010), см. bn_mesh.h. */
#include "bn_mesh.h"
#include <stdlib.h>
#include <string.h>
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "world/bn_geom.h"

static int32_t clamp_i32(int64_t v) { return v > INT32_MAX ? INT32_MAX : (v < INT32_MIN ? INT32_MIN : (int32_t)v); }

/* Контуры сектора: стены подряд, контур кончается, где point2 не следующая стена (HANDBOOK §6). */
static int32_t sector_loops(const bn_world *w, int32_t s, int32_t *loop_start, int32_t max_loops)
{
    const bn_sector *sec = &w->sectors[s];
    int32_t n = 0, a = sec->wallptr;
    const int32_t end = sec->wallptr + sec->wallnum;
    while (a < end) {
        int32_t b = a;
        while (b < end - 1 && w->walls[b].point2 == b + 1) ++b;
        if (n < max_loops) loop_start[n] = a - sec->wallptr;
        ++n;
        a = b + 1;
    }
    return n;
}

int32_t bn_sector_tri_capacity(const bn_world *w, int32_t sector)
{
    if (sector < 0 || sector >= w->numsectors) return 0;
    const int32_t loops = sector_loops(w, sector, NULL, 0);
    const int32_t n = w->sectors[sector].wallnum + 2 * (loops - 1) - 2;
    return n > 0 ? n : 0;
}

/* Рабочие массивы для одного сектора — растут и переиспользуются. */
static bn_point *g_pts;
static int32_t  *g_loops;
static int32_t   g_pts_cap, g_loops_cap;

int32_t bn_sector_triangulate(const bn_world *w, int32_t sector, int32_t *tri, int32_t max_tris)
{
    if (sector < 0 || sector >= w->numsectors) return -1;
    const bn_sector *sec = &w->sectors[sector];
    const int32_t n = sec->wallnum, nl = sector_loops(w, sector, NULL, 0);
    if (n > g_pts_cap) {
        bn_point *p = (bn_point *)realloc(g_pts, (size_t)n * sizeof *p);
        if (!p) return -1;
        g_pts = p;
        g_pts_cap = n;
    }
    if (nl > g_loops_cap) {
        int32_t *l = (int32_t *)realloc(g_loops, (size_t)nl * sizeof *l);
        if (!l) return -1;
        g_loops = l;
        g_loops_cap = nl;
    }
    for (int32_t i = 0; i < n; ++i) {
        g_pts[i].x = w->walls[sec->wallptr + i].x;
        g_pts[i].y = w->walls[sec->wallptr + i].y;
    }
    sector_loops(w, sector, g_loops, nl);
    const int32_t nt = bn_triangulate(g_pts, n, g_loops, nl, tri, max_tris);
    if (nt < 0) return -1;
    for (int32_t i = 0; i < 3 * nt; ++i) tri[i] += sec->wallptr;     /* индексы точек → индексы стен */
    return nt;
}

/* ---- плоскости ---- */

void bn_plane_eq_of(const bn_world *w, int32_t sector, int floor, bn_plane_eq *out)
{
    const bn_sector *s = &w->sectors[sector];
    const bn_plane *pl = floor ? &s->floor : &s->ceiling;
    const bn_wall *w0 = &w->walls[s->wallptr], *w1 = &w->walls[w0->point2];
    out->z0 = pl->z;
    out->x0 = w0->x;
    out->y0 = w0->y;
    out->a_q16 = out->b_q16 = 0;
    if (!(pl->stat & BN_PLANE_SLOPED) || pl->heinum == 0) return;
    /* как bn_plane_z_at: z = z0 + heinum·(dx·(y − y0) − dy·(x − x0)) / (len·256) */
    const int64_t dx = (int64_t)w1->x - w0->x, dy = (int64_t)w1->y - w0->y;
    const int64_t len = (int64_t)bn_isqrt64((uint64_t)(dx * dx + dy * dy));
    if (len == 0) return;
    out->a_q16 = clamp_i32(-(int64_t)pl->heinum * dy * 256 / len);
    out->b_q16 = clamp_i32((int64_t)pl->heinum * dx * 256 / len);
}

int32_t bn_plane_eq_z(const bn_plane_eq *e, bn_coord x, bn_coord y)
{
    const int64_t dz = (int64_t)e->a_q16 * ((int64_t)x - e->x0) + (int64_t)e->b_q16 * ((int64_t)y - e->y0);
    return (int32_t)((int64_t)e->z0 + (dz >= 0 ? dz >> 16 : -((-dz) >> 16)));      /* к нулю, как SW8 */
}

/* ---- части стен ---- */

int32_t bn_wall_parts(const bn_world *w, int32_t wall, bn_wall_part out[3])
{
    const bn_wall *wl = &w->walls[wall];
    const int32_t s = bn_wall_sector(w, wall);
    if (s < 0) return 0;
    const int32_t ns = wl->nextsector;
    int32_t n = 0;
    memset(out, 0, 3 * sizeof *out);
    /* глухая, окно стены-портала M8 или односторонняя (ONEWAY — как глухая, тайлом overpicnum) */
    if (ns < 0 || ns >= w->numsectors || (wl->cstat & BN_WALL_ONEWAY)) {
        bn_wall_part *p = &out[n++];
        p->wall = wall; p->sector = s;
        p->kind = (ns < 0 && wl->portal >= 0) ? BN_WP_XPORTAL : BN_WP_FULL;
        p->top = 2 * s; p->bot = 2 * s + 1;
        p->picnum = ns >= 0 ? wl->overpicnum : wl->picnum;
        return n;
    }
    const bn_sector *a = &w->sectors[s], *b = &w->sectors[ns];
    bn_wall_part *up = &out[n++];
    up->wall = wall; up->sector = s; up->kind = BN_WP_UPPER;
    up->top = 2 * s; up->bot = 2 * ns;
    up->picnum = wl->picnum;
    /* небо с обеих сторон — ступень рисуется небом (как у SW8: потолки-небо сливаются) */
    up->sky = (a->ceiling.stat & BN_PLANE_PARALLAX) && (b->ceiling.stat & BN_PLANE_PARALLAX);
    bn_wall_part *lo = &out[n++];
    lo->wall = wall; lo->sector = s; lo->kind = BN_WP_LOWER;
    lo->top = 2 * ns + 1; lo->bot = 2 * s + 1;
    /* BOTTOM_SWAP: низ ступени — тайлом стены с другой стороны */
    lo->picnum = (wl->cstat & BN_WALL_BOTTOM_SWAP) && wl->nextwall >= 0 ? w->walls[wl->nextwall].picnum : wl->picnum;
    lo->sky = (a->floor.stat & BN_PLANE_PARALLAX) && (b->floor.stat & BN_PLANE_PARALLAX);
    if (wl->cstat & BN_WALL_MASKED) {
        bn_wall_part *p = &out[n++];
        p->wall = wall; p->sector = s; p->kind = BN_WP_MASK;
        p->top = 2 * ns; p->bot = 2 * ns + 1;                 /* проём: от потолка до пола соседа */
        p->picnum = wl->overpicnum;
    }
    return n;
}

/* ---- сетка карты ---- */

static uint64_t sector_xy_hash(const bn_world *w, int32_t s)
{
    const bn_sector *sec = &w->sectors[s];
    uint64_t h = bn_hash_u64(BN_HASH_INIT, (uint64_t)(uint32_t)sec->wallnum);
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        h = bn_hash_u64(h, (uint64_t)(uint32_t)w->walls[i].x);
        h = bn_hash_u64(h, (uint64_t)(uint32_t)w->walls[i].y);
        h = bn_hash_u64(h, (uint64_t)(uint32_t)w->walls[i].point2);
    }
    return h;
}

void bn_mapmesh_free(bn_mapmesh *m)
{
    free(m->tri); free(m->sec_tri0); free(m->sec_cap); free(m->sec_ntri); free(m->sec_xy); free(m->parts);
    memset(m, 0, sizeof *m);
}

static int build_sector(bn_mapmesh *m, const bn_world *w, int32_t s)
{
    const int32_t nt = bn_sector_triangulate(w, s, m->tri + 3 * (size_t)m->sec_tri0[s], m->sec_cap[s]);
    const int32_t old = m->sec_ntri[s] > 0 ? m->sec_ntri[s] : 0;
    m->sec_ntri[s] = nt < 0 ? 0 : nt;
    m->ntri_total += m->sec_ntri[s] - old;
    m->sec_xy[s] = sector_xy_hash(w, s);
    return nt < 0 ? -1 : 0;
}

int bn_mapmesh_build(bn_mapmesh *m, const bn_world *w)
{
    bn_mapmesh_free(m);
    const int32_t ns = w->numsectors, nw = w->numwalls;
    m->nsectors = ns;
    m->nwalls = nw;
    const size_t sn = (size_t)(ns ? ns : 1);
    m->sec_tri0 = (int32_t *)calloc(sn, sizeof(int32_t));
    m->sec_cap = (int32_t *)calloc(sn, sizeof(int32_t));
    m->sec_ntri = (int32_t *)calloc(sn, sizeof(int32_t));
    m->sec_xy = (uint64_t *)calloc(sn, sizeof(uint64_t));
    if (!m->sec_tri0 || !m->sec_cap || !m->sec_ntri || !m->sec_xy) { bn_mapmesh_free(m); return -1; }
    int32_t cap = 0;
    for (int32_t s = 0; s < ns; ++s) {
        m->sec_tri0[s] = cap;
        m->sec_cap[s] = bn_sector_tri_capacity(w, s);
        cap += m->sec_cap[s];
    }
    m->cap_total = cap;
    m->tri = (int32_t *)malloc((size_t)(cap ? cap : 1) * 3 * sizeof(int32_t));
    m->parts = (bn_wall_part *)malloc((size_t)(nw ? nw : 1) * 3 * sizeof(bn_wall_part));
    if (!m->tri || !m->parts) { bn_mapmesh_free(m); return -1; }
    for (int32_t s = 0; s < ns; ++s)
        if (build_sector(m, w, s)) m->failed++;
    for (int32_t i = 0; i < nw; ++i) m->nparts += bn_wall_parts(w, i, m->parts + m->nparts);
    m->rebuilt = ns;
    return 0;
}

int32_t bn_mapmesh_update(bn_mapmesh *m, const bn_world *w)
{
    if (m->nsectors != w->numsectors || m->nwalls != w->numwalls || !m->tri) {
        if (bn_mapmesh_build(m, w)) return -1;
        return m->rebuilt;
    }
    m->rebuilt = 0;
    for (int32_t s = 0; s < w->numsectors; ++s) {
        if (sector_xy_hash(w, s) == m->sec_xy[s]) continue;
        if (bn_sector_tri_capacity(w, s) > m->sec_cap[s]) {     /* число контуров выросло — заново */
            if (bn_mapmesh_build(m, w)) return -1;
            return m->rebuilt;
        }
        if (build_sector(m, w, s)) m->failed++;
        m->rebuilt++;
    }
    return m->rebuilt;
}

uint64_t bn_mapmesh_hash(const bn_mapmesh *m)
{
    uint64_t h = BN_HASH_INIT;
    for (int32_t s = 0; s < m->nsectors; ++s) {
        h = bn_hash_u64(h, (uint64_t)(uint32_t)m->sec_ntri[s]);
        const int32_t *t = m->tri + 3 * (size_t)m->sec_tri0[s];
        for (int32_t i = 0; i < 3 * m->sec_ntri[s]; ++i) h = bn_hash_u64(h, (uint64_t)(uint32_t)t[i]);
    }
    for (int32_t i = 0; i < m->nparts; ++i) {
        const bn_wall_part *p = &m->parts[i];
        h = bn_hash_u64(h, (uint64_t)(uint32_t)p->wall);
        h = bn_hash_u64(h, (uint64_t)p->kind);
        h = bn_hash_u64(h, (uint64_t)(uint32_t)p->top);
        h = bn_hash_u64(h, (uint64_t)(uint32_t)p->bot);
        h = bn_hash_u64(h, (uint64_t)(uint32_t)p->picnum);
        h = bn_hash_u64(h, (uint64_t)p->sky);
    }
    return h;
}
