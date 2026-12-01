/* geom.c — точка в секторе, поиск сектора, наклоны, производные данные. */
#include "bn_geom.h"
#include "core/bn_fixed.h"
#include <stdlib.h>

int bn_inside(const bn_world *w, bn_coord x, bn_coord y, int32_t sect)
{
    if (sect < 0 || sect >= w->numsectors) return 0;
    const bn_sector *s = &w->sectors[sect];
    int crossings = 0;
    for (int32_t i = s->wallptr, e = s->wallptr + s->wallnum; i < e; ++i) {
        const bn_wall *a = &w->walls[i];
        const bn_wall *b = &w->walls[a->point2];
        int64_t y1 = (int64_t)a->y - y, y2 = (int64_t)b->y - y;
        /* полуоткрыто по Y: ребро учитывается, если концы по разные стороны от «y > 0» */
        if ((y1 > 0) != (y2 > 0)) {
            int64_t x1 = (int64_t)a->x - x, x2 = (int64_t)b->x - x;
            /* пересечение строго правее точки ⇔ sign(x1·y2 − x2·y1) == sign(y2 − y1) */
            int64_t cross = x1 * y2 - x2 * y1;
            if (cross != 0 && ((cross > 0) == (y2 > y1))) crossings ^= 1;
        }
    }
    return crossings;
}

bn_coord bn_plane_z_at(const bn_world *w, int32_t sect, const bn_plane *pl, bn_coord x, bn_coord y)
{
    if (!(pl->stat & BN_PLANE_SLOPED) || pl->heinum == 0) return pl->z;
    const bn_sector *s = &w->sectors[sect];
    const bn_wall *w0 = &w->walls[s->wallptr];
    const bn_wall *w1 = &w->walls[w0->point2];
    int64_t dx = (int64_t)w1->x - w0->x, dy = (int64_t)w1->y - w0->y;
    int64_t len = (int64_t)bn_isqrt64((uint64_t)(dx * dx + dy * dy));
    if (len == 0) return pl->z;
    int64_t cross = dx * ((int64_t)y - w0->y) - dy * ((int64_t)x - w0->x);
    return (bn_coord)((int64_t)pl->z + ((int64_t)pl->heinum * cross) / (len * 256));
}

void bn_getzsofslope(const bn_world *w, int32_t sect, bn_coord x, bn_coord y, bn_coord *ceilz, bn_coord *florz)
{
    const bn_sector *s = &w->sectors[sect];
    if (ceilz) *ceilz = bn_plane_z_at(w, sect, &s->ceiling, x, y);
    if (florz) *florz = bn_plane_z_at(w, sect, &s->floor, x, y);
}

int32_t bn_wall_sector(const bn_world *w, int32_t wall)
{
    if (wall < 0 || wall >= w->numwalls || !w->derived_ok) return -1;
    return w->wall_sect[wall];
}

static int z_ok(const bn_world *w, int32_t s, bn_coord x, bn_coord y, bn_coord z)
{
    bn_coord cz, fz;
    bn_getzsofslope(w, s, x, y, &cz, &fz);
    return z >= cz && z <= fz;
}

/* use_z = 0: только XY. */
static int32_t find_sector(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int use_z, int32_t hint)
{
    if (hint >= 0 && hint < w->numsectors) {
        if (bn_inside(w, x, y, hint) && (!use_z || z_ok(w, hint, x, y, z))) return hint;
        const bn_sector *s = &w->sectors[hint];
        for (int32_t i = s->wallptr, e = s->wallptr + s->wallnum; i < e; ++i) {
            int32_t n = w->walls[i].nextsector;
            if (n >= 0 && n < w->numsectors && bn_inside(w, x, y, n) && (!use_z || z_ok(w, n, x, y, z)))
                return n;
        }
    }
    if (!w->derived_ok || w->grid_n <= 0) return -1;
    if (x < w->map_bbox.x0 || x > w->map_bbox.x1 || y < w->map_bbox.y0 || y > w->map_bbox.y1) return -1;
    int32_t cx = (int32_t)(((int64_t)x - w->map_bbox.x0) / w->grid_cell);
    int32_t cy = (int32_t)(((int64_t)y - w->map_bbox.y0) / w->grid_cell);
    if (cx >= w->grid_n) cx = w->grid_n - 1;
    if (cy >= w->grid_n) cy = w->grid_n - 1;
    int32_t c = cy * w->grid_n + cx;
    for (int32_t k = w->grid_start[c]; k < w->grid_start[c + 1]; ++k) {
        int32_t s = w->grid_items[k];
        const bn_bbox *b = &w->sect_bbox[s];
        if (x < b->x0 || x > b->x1 || y < b->y0 || y > b->y1) continue;
        if (bn_inside(w, x, y, s) && (!use_z || z_ok(w, s, x, y, z))) return s;
    }
    return -1;
}

int32_t bn_updatesector(const bn_world *w, bn_coord x, bn_coord y, int32_t hint)
{
    return find_sector(w, x, y, 0, 0, hint);
}

int32_t bn_updatesector_z(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t hint)
{
    return find_sector(w, x, y, z, 1, hint);
}

int64_t bn_loop_area2(const bn_world *w, int32_t loop_start, int32_t *loop_len)
{
    int64_t a = 0;
    int32_t n = 0, i = loop_start;
    do {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        a += (int64_t)p->x * q->y - (int64_t)q->x * p->y;
        i = p->point2;
        if (++n > w->numwalls) break;   /* защита от зацикливания на битых данных */
    } while (i != loop_start);
    if (loop_len) *loop_len = n;
    return a;
}

/* Сетка N×N поверх map_bbox по «зонам досягаемости» секторов (sect_reach ⊇ bbox):
 * движущийся сектор остаётся в своих ячейках, пока не выйдет за зону. */
static int build_grid(bn_world *w)
{
    free(w->grid_start); free(w->grid_items);
    w->grid_start = w->grid_items = NULL;
    w->grid_n = w->grid_cell = 0;
    if (w->numsectors == 0) {
        bn_bbox empty = { 0, 0, -1, -1 };
        w->map_bbox = empty;
        return 0;
    }
    bn_bbox mb = { INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN };
    for (int32_t s = 0; s < w->numsectors; ++s) {
        const bn_bbox *b = &w->sect_reach[s];
        if (b->x0 < mb.x0) mb.x0 = b->x0;
        if (b->x1 > mb.x1) mb.x1 = b->x1;
        if (b->y0 < mb.y0) mb.y0 = b->y0;
        if (b->y1 > mb.y1) mb.y1 = b->y1;
    }
    w->map_bbox = mb;

    /* Сетка N×N: ячеек примерно столько же, сколько секторов. */
    int32_t n = w->numsectors < 256 ? 16 : w->numsectors < 1024 ? 32 : w->numsectors < 4096 ? 64 : 128;
    int64_t span = (int64_t)mb.x1 - mb.x0 > (int64_t)mb.y1 - mb.y0 ? (int64_t)mb.x1 - mb.x0 : (int64_t)mb.y1 - mb.y0;
    int64_t cell = span / n + 1;
    if (cell > INT32_MAX) return -1;
    w->grid_n = n;
    w->grid_cell = (int32_t)cell;

    int32_t ncell = n * n;
    w->grid_start = (int32_t *)calloc((size_t)ncell + 1, sizeof(int32_t));
    if (!w->grid_start) return -1;
    /* проход 1: подсчёт, проход 2: заполнение (CSR), секторы по возрастанию индекса */
    for (int pass = 0; pass < 2; ++pass) {
        int32_t *fill = NULL;
        if (pass == 1) {
            for (int32_t c = 0; c < ncell; ++c) w->grid_start[c + 1] += w->grid_start[c];
            int32_t total = w->grid_start[ncell];
            w->grid_items = (int32_t *)malloc((size_t)(total > 0 ? total : 1) * sizeof(int32_t));
            fill = (int32_t *)malloc((size_t)ncell * sizeof(int32_t));
            if (!w->grid_items || !fill) { free(fill); return -1; }
            for (int32_t c = 0; c < ncell; ++c) fill[c] = w->grid_start[c];
        }
        for (int32_t s = 0; s < w->numsectors; ++s) {
            const bn_bbox *b = &w->sect_reach[s];
            int32_t cx0 = (int32_t)(((int64_t)b->x0 - mb.x0) / cell), cx1 = (int32_t)(((int64_t)b->x1 - mb.x0) / cell);
            int32_t cy0 = (int32_t)(((int64_t)b->y0 - mb.y0) / cell), cy1 = (int32_t)(((int64_t)b->y1 - mb.y0) / cell);
            if (cx1 >= n) cx1 = n - 1;
            if (cy1 >= n) cy1 = n - 1;
            for (int32_t cy = cy0; cy <= cy1; ++cy)
                for (int32_t cx = cx0; cx <= cx1; ++cx) {
                    int32_t c = cy * n + cx;
                    if (pass == 0) w->grid_start[c + 1]++;
                    else           w->grid_items[fill[c]++] = s;
                }
        }
        free(fill);
    }
    return 0;
}

static bn_bbox sector_bbox(const bn_world *w, int32_t s)
{
    const bn_sector *sec = &w->sectors[s];
    bn_bbox b = { INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN };
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *wl = &w->walls[i];
        if (wl->x < b.x0) b.x0 = wl->x;
        if (wl->x > b.x1) b.x1 = wl->x;
        if (wl->y < b.y0) b.y0 = wl->y;
        if (wl->y > b.y1) b.y1 = wl->y;
    }
    return b;
}

int bn_world_rebuild_derived(bn_world *w)
{
    w->derived_ok = 0;
    if (w->numsectors < 0 || w->numsectors > BN_MAXSECTORS || w->numwalls < 0 || w->numwalls > BN_MAXWALLS)
        return -1;
    for (int32_t i = 0; i < w->numwalls; ++i) w->wall_sect[i] = -1;
    for (int32_t s = 0; s < w->numsectors; ++s) {
        const bn_sector *sec = &w->sectors[s];
        if (sec->wallptr < 0 || sec->wallnum < 1 || sec->wallptr > w->numwalls - sec->wallnum) return -1;
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
            const bn_wall *wl = &w->walls[i];
            if (wl->point2 < sec->wallptr || wl->point2 >= sec->wallptr + sec->wallnum) return -1;
            w->wall_sect[i] = s;
        }
        w->sect_bbox[s] = w->sect_reach[s] = sector_bbox(w, s);
    }
    if (build_grid(w)) return -1;
    w->derived_ok = 1;
    return 0;
}

int bn_world_sector_moved(bn_world *w, int32_t s)
{
    if (!w->derived_ok || s < 0 || s >= w->numsectors) return -1;
    const bn_bbox b = sector_bbox(w, s);
    bn_bbox *r = &w->sect_reach[s];
    w->sect_bbox[s] = b;
    if (b.x0 >= r->x0 && b.x1 <= r->x1 && b.y0 >= r->y0 && b.y1 <= r->y1) return 0;
    if (b.x0 < r->x0) r->x0 = b.x0;
    if (b.x1 > r->x1) r->x1 = b.x1;
    if (b.y0 < r->y0) r->y0 = b.y0;
    if (b.y1 > r->y1) r->y1 = b.y1;
    if (build_grid(w)) { w->derived_ok = 0; return -1; }
    return 1;
}

void bn_world_extend_reach(bn_world *w, int32_t s, const bn_bbox *b)
{
    if (s < 0 || s >= w->numsectors) return;
    bn_bbox *r = &w->sect_reach[s];
    if (b->x0 < r->x0) r->x0 = b->x0;
    if (b->x1 > r->x1) r->x1 = b->x1;
    if (b->y0 < r->y0) r->y0 = b->y0;
    if (b->y1 > r->y1) r->y1 = b->y1;
}

int bn_world_rebuild_grid(bn_world *w)
{
    if (!w->derived_ok) return -1;
    if (build_grid(w)) { w->derived_ok = 0; return -1; }
    return 0;
}

int bn_neighbor_z(const bn_world *w, int32_t s, bn_coord ref, int which, int dir, bn_coord *out)
{
    if (s < 0 || s >= w->numsectors) return 0;
    const bn_sector *sec = &w->sectors[s];
    int found = 0;
    bn_coord best = 0;
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const int32_t n = w->walls[i].nextsector;
        if (n < 0 || n >= w->numsectors) continue;
        const bn_coord z = which ? w->sectors[n].floor.z : w->sectors[n].ceiling.z;
        if (dir < 0 ? z >= ref : z <= ref) continue;
        if (!found || (dir < 0 ? z > best : z < best)) { best = z; found = 1; }
    }
    if (found && out) *out = best;
    return found;
}

static int32_t prev_wall(const bn_world *w, int32_t wall)
{
    const int32_t s = w->wall_sect[wall];
    if (s < 0) return -1;
    const bn_sector *sec = &w->sectors[s];
    if (wall > sec->wallptr && w->walls[wall - 1].point2 == wall) return wall - 1;
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
        if (w->walls[i].point2 == wall) return i;
    return -1;
}

int32_t bn_vertex_walls(const bn_world *w, int32_t wall, int32_t *out, int32_t max)
{
    if (!w->derived_ok || wall < 0 || wall >= w->numwalls || max < 1) return 0;
    int32_t n = 0;
    out[n++] = wall;
    /* по часовой: предыдущая стена сектора (кончается в вершине) → её портал (начинается в ней) */
    int32_t a = wall, closed = 0;
    for (int32_t guard = 0; guard < 256; ++guard) {
        const int32_t p = prev_wall(w, a);
        if (p < 0) break;
        const int32_t q = w->walls[p].nextwall;
        if (q < 0 || q >= w->numwalls) break;
        if (q == wall) { closed = 1; break; }
        if (n >= max) return n;
        out[n++] = q;
        a = q;
    }
    if (closed) return n;
    /* в другую сторону: портал стены (кончается в вершине) → следующая за ним стена */
    a = wall;
    for (int32_t guard = 0; guard < 256; ++guard) {
        const int32_t q = w->walls[a].nextwall;
        if (q < 0 || q >= w->numwalls) break;
        const int32_t r = w->walls[q].point2;
        if (r == wall) break;
        if (n >= max) return n;
        out[n++] = r;
        a = r;
    }
    return n;
}
