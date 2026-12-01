#include "bn_map_validate.h"
#include "bn_geom.h"
#include "bn_portal.h"
#include "core/bn_fixed.h"
#include <stdio.h>
#include <string.h>

static void issue(bn_val_report *r, bn_val_level lvl, bn_val_code code, int32_t index, const char *msg)
{
    if (lvl == BN_VAL_ERROR) r->errors++; else r->warnings++;
    if (r->stored >= BN_VAL_MAX_ISSUES) return;
    bn_val_issue *is = &r->issues[r->stored++];
    is->level = (uint8_t)lvl;
    is->code = (uint16_t)code;
    is->index = index;
    snprintf(is->msg, sizeof is->msg, "%s", msg);
}

const char *bn_val_code_name(int code)
{
    switch (code) {
    case BN_VE_COUNTS:          return "counts";
    case BN_VE_WALL_RANGE:      return "wall_range";
    case BN_VE_POINT2:          return "point2";
    case BN_VE_ORIENTATION:     return "orientation";
    case BN_VE_DEGENERATE:      return "degenerate_wall";
    case BN_VE_COORD_RANGE:     return "coord_range";
    case BN_VE_PORTAL_PAIR:     return "portal_pair";
    case BN_VE_PORTAL_GEOM:     return "portal_geometry";
    case BN_VE_SPRITE_SECT:     return "sprite_sector";
    case BN_VE_SPRITE_STAT:     return "sprite_status";
    case BN_VE_PLANE_PORTAL:    return "portal_ref";
    case BN_VE_PORTAL_TARGET:   return "portal_target";
    case BN_VE_START:           return "start";
    case BN_VE_LISTS:           return "sprite_lists";
    case BN_VE_XPORTAL_PAIR:    return "xportal_pair";
    case BN_VE_XPORTAL_GEOM:    return "xportal_geometry";
    case BN_VE_XPORTAL_ROT:     return "xportal_rotation";
    case BN_VW_COORD_EXTENT:    return "coord_extent";
    case BN_VW_SPRITE_OUTSIDE:  return "sprite_outside";
    case BN_VW_CEIL_BELOW_FLOOR:return "ceiling_below_floor";
    case BN_VW_START_OUTSIDE:   return "start_outside";
    case BN_VW_HOLE_OUTSIDE:    return "hole_outside";
    case BN_VW_DEGENERATE_SECTOR: return "degenerate_sector";
    case BN_VW_MULTI_OUTER:     return "multi_outer";
    default:                    return "?";
    }
}

/* Точка внутри замкнутого контура (тот же предикат, что bn_inside, но для одного контура). */
static int inside_loop(const bn_world *w, int32_t start, int32_t len, bn_coord x, bn_coord y)
{
    int c = 0;
    for (int32_t k = 0, i = start; k < len; ++k, i = w->walls[i].point2) {
        const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
        int64_t y1 = (int64_t)a->y - y, y2 = (int64_t)b->y - y;
        if ((y1 > 0) != (y2 > 0)) {
            int64_t x1 = (int64_t)a->x - x, x2 = (int64_t)b->x - x;
            int64_t cross = x1 * y2 - x2 * y1;
            if (cross != 0 && ((cross > 0) == (y2 > y1))) c ^= 1;
        }
    }
    return c;
}

/* ---- порталы M8 (ADR-0009) ---- */

static int32_t sector_of_wall(const bn_world *w, int32_t wall)
{
    for (int32_t s = 0; s < w->numsectors; ++s)
        if (wall >= w->sectors[s].wallptr && wall < w->sectors[s].wallptr + w->sectors[s].wallnum) return s;
    return -1;
}

/* Первая стена внешнего контура (наибольшая положительная площадь) и его длина. */
static int32_t outer_loop(const bn_world *w, int32_t s, int32_t *len)
{
    const bn_sector *sec = &w->sectors[s];
    int32_t best = -1, best_len = 0;
    int64_t best_area = 0;
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ) {
        int32_t n = 0;
        const int64_t a = bn_loop_area2(w, i, &n);
        if (a > best_area) { best_area = a; best = i; best_len = n; }
        i += n > 0 ? n : 1;
    }
    *len = best_len;
    return best;
}

/* Внешний контур s после t совпадает с внешним контуром d (те же вершины, тот же обход). */
static int loops_match(const bn_world *w, int32_t s, int32_t d, const bn_xform *t)
{
    int32_t ns = 0, nd = 0;
    const int32_t a = outer_loop(w, s, &ns), b = outer_loop(w, d, &nd);
    if (a < 0 || b < 0 || ns != nd) return 0;
    bn_coord x0, y0;
    bn_xform_xy(t, w->walls[a].x, w->walls[a].y, &x0, &y0);
    int32_t k = 0;
    while (k < nd && !(w->walls[b + k].x == x0 && w->walls[b + k].y == y0)) ++k;
    if (k == nd) return 0;
    for (int32_t i = 0; i < ns; ++i) {
        bn_coord x, y;
        bn_xform_xy(t, w->walls[a + i].x, w->walls[a + i].y, &x, &y);
        const bn_wall *q = &w->walls[b + (k + i) % nd];
        if (q->x != x || q->y != y) return 0;
    }
    return 1;
}

static int plane_sloped(const bn_plane *pl) { return (pl->stat & BN_PLANE_SLOPED) && pl->heinum != 0; }

static void validate_xportals(const bn_world *w, bn_val_report *r)
{
    char m[88];
    for (int32_t p = 0; p < w->numportals; ++p)
        if (!bn_portal_rot_ok(w->portals[p].rot)) {
            snprintf(m, sizeof m, "portal %d: rotation is not a multiple of 90 degrees", (int)p);
            issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_ROT, p, m);
        }
    /* стены */
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const int32_t p = w->walls[i].portal;
        if (p < 0) continue;
        const bn_portal *pt = &w->portals[p];
        const int32_t s = sector_of_wall(w, i), b = pt->dst_wall, t = pt->dst_sector;
        if (b < 0 || b >= w->numwalls || sector_of_wall(w, b) != t || w->walls[i].nextwall >= 0) {
            snprintf(m, sizeof m, "wall %d: portal %d needs dst_wall in sector %d and no nextwall", (int)i, (int)p, (int)t);
            issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_PAIR, i, m);
            continue;
        }
        const int32_t q = w->walls[b].portal;
        bn_xform fx, bx, inv;
        bn_xform_of_portal(pt, &fx);
        if (q < 0 || w->portals[q].dst_wall != i || w->portals[q].dst_sector != s) {
            snprintf(m, sizeof m, "wall %d: portal %d is not paired by wall %d", (int)i, (int)p, (int)b);
            issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_PAIR, i, m);
            continue;
        }
        bn_xform_of_portal(&w->portals[q], &bx);
        bn_xform_invert(&fx, &inv);
        if (!bn_xform_equal(&inv, &bx)) {
            snprintf(m, sizeof m, "wall %d <-> %d: portal transforms are not inverse", (int)i, (int)b);
            issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_PAIR, i, m);
            continue;
        }
        const bn_wall *a0 = &w->walls[i], *a1 = &w->walls[a0->point2];
        const bn_wall *b0 = &w->walls[b], *b1 = &w->walls[b0->point2];
        bn_coord x0, y0, x1, y1;
        bn_xform_xy(&fx, a0->x, a0->y, &x0, &y0);
        bn_xform_xy(&fx, a1->x, a1->y, &x1, &y1);
        if (x0 != b1->x || y0 != b1->y || x1 != b0->x || y1 != b0->y) {
            snprintf(m, sizeof m, "wall %d -> %d: edges do not meet after the transform", (int)i, (int)b);
            issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_GEOM, i, m);
            continue;
        }
        bn_coord sc0, sf0, sc1, sf1, tc0, tf0, tc1, tf1;
        bn_getzsofslope(w, s, a0->x, a0->y, &sc0, &sf0);
        bn_getzsofslope(w, s, a1->x, a1->y, &sc1, &sf1);
        bn_getzsofslope(w, t, b1->x, b1->y, &tc0, &tf0);
        bn_getzsofslope(w, t, b0->x, b0->y, &tc1, &tf1);
        if (sc0 + fx.dz != tc0 || sf0 + fx.dz != tf0 || sc1 + fx.dz != tc1 || sf1 + fx.dz != tf1) {
            snprintf(m, sizeof m, "wall %d -> %d: floor or ceiling heights differ at the seam", (int)i, (int)b);
            issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_GEOM, i, m);
        }
    }
    /* плоскости: пол S ↔ потолок T */
    for (int32_t s = 0; s < w->numsectors; ++s) {
        for (int fl = 0; fl < 2; ++fl) {
            const bn_plane *pl = fl ? &w->sectors[s].floor : &w->sectors[s].ceiling;
            const int32_t p = pl->portal;
            if (p < 0) continue;
            const bn_portal *pt = &w->portals[p];
            const int32_t t = pt->dst_sector;
            if (pt->dst_wall != -1 || t == s) {
                snprintf(m, sizeof m, "sector %d: plane portal %d must have dst_wall -1 and another sector", (int)s, (int)p);
                issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_PAIR, s, m);
                continue;
            }
            const bn_plane *tp = fl ? &w->sectors[t].ceiling : &w->sectors[t].floor;
            const int32_t q = tp->portal;
            bn_xform fx, bx, inv;
            bn_xform_of_portal(pt, &fx);
            if (q < 0 || w->portals[q].dst_sector != s || w->portals[q].dst_wall != -1) {
                snprintf(m, sizeof m, "sector %d: %s portal %d is not paired by sector %d", (int)s, fl ? "floor" : "ceiling", (int)p, (int)t);
                issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_PAIR, s, m);
                continue;
            }
            bn_xform_of_portal(&w->portals[q], &bx);
            bn_xform_invert(&fx, &inv);
            if (!bn_xform_equal(&inv, &bx)) {
                snprintf(m, sizeof m, "sector %d <-> %d: plane portal transforms are not inverse", (int)s, (int)t);
                issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_PAIR, s, m);
                continue;
            }
            if (plane_sloped(pl) || plane_sloped(tp) || pl->z + fx.dz != tp->z) {
                snprintf(m, sizeof m, "sector %d -> %d: portal planes must be flat and meet (%d+%d vs %d)", (int)s, (int)t,
                         (int)pl->z, (int)fx.dz, (int)tp->z);
                issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_GEOM, s, m);
                continue;
            }
            if (!loops_match(w, s, t, &fx)) {
                snprintf(m, sizeof m, "sector %d -> %d: outer loops differ after the transform", (int)s, (int)t);
                issue(r, BN_VAL_ERROR, BN_VE_XPORTAL_GEOM, s, m);
            }
        }
    }
}

int32_t bn_map_validate(const bn_world *w, bn_val_report *r)
{
    char m[88];
    memset(r, 0, sizeof *r);

    if (w->numsectors < 1 || w->numsectors > BN_MAXSECTORS || w->numwalls < 3 || w->numwalls > BN_MAXWALLS ||
        w->numportals < 0 || w->numportals > BN_MAXPORTALS) {
        snprintf(m, sizeof m, "sectors=%d walls=%d portals=%d", (int)w->numsectors, (int)w->numwalls, (int)w->numportals);
        issue(r, BN_VAL_ERROR, BN_VE_COUNTS, -1, m);
        return r->errors;   /* дальше проверять бессмысленно */
    }

    /* 1. Непрерывное разбиение стен по секторам в порядке индексов */
    int32_t expect = 0;
    int range_ok = 1;
    for (int32_t s = 0; s < w->numsectors; ++s) {
        const bn_sector *sec = &w->sectors[s];
        if (sec->wallptr != expect || sec->wallnum < 1 || sec->wallnum > w->numwalls - expect) {
            snprintf(m, sizeof m, "sector %d: wallptr=%d wallnum=%d, expected wallptr=%d",
                     (int)s, (int)sec->wallptr, (int)sec->wallnum, (int)expect);
            issue(r, BN_VAL_ERROR, BN_VE_WALL_RANGE, s, m);
            range_ok = 0;
            break;
        }
        expect += sec->wallnum;
    }
    if (range_ok && expect != w->numwalls) {
        snprintf(m, sizeof m, "walls used by sectors=%d, numwalls=%d", (int)expect, (int)w->numwalls);
        issue(r, BN_VAL_ERROR, BN_VE_WALL_RANGE, -1, m);
        range_ok = 0;
    }
    if (!range_ok) return r->errors;   /* без разбиения нельзя безопасно идти по контурам */

    /* 2. Контуры: подряд идущие отрезки, ≥3 стены, ориентация; координаты */
    int loops_ok = 1;
    for (int32_t s = 0; s < w->numsectors; ++s) {
        const bn_sector *sec = &w->sectors[s];
        int32_t a = sec->wallptr, end = sec->wallptr + sec->wallnum;
        int32_t outer = 0, holes = 0, degenerate = 0, loop_index = 0, outer_start = -1, outer_len = 0;
        int sector_ok = 1;
        while (a < end) {
            /* контур [a..b]: point2(i) = i+1, у последней — a */
            int32_t b = a;
            while (b < end && w->walls[b].point2 == b + 1) ++b;
            if (b >= end || w->walls[b].point2 != a) {
                snprintf(m, sizeof m, "sector %d: wall %d point2=%d breaks contiguous loop",
                         (int)s, (int)(b < end ? b : end - 1), (int)w->walls[b < end ? b : end - 1].point2);
                issue(r, BN_VAL_ERROR, BN_VE_POINT2, s, m);
                sector_ok = 0;
                break;
            }
            int32_t len = b - a + 1;
            int64_t area2 = len >= 3 ? bn_loop_area2(w, a, NULL) : 0;
            if (area2 > 0)      { outer++; outer_start = a; outer_len = len; }
            else if (area2 < 0) holes++;
            else                degenerate++;
            loop_index++;
            a = b + 1;
        }
        if (!sector_ok) { loops_ok = 0; continue; }
        if (degenerate) {
            snprintf(m, sizeof m, "sector %d: %d degenerate loop(s) (<3 walls or zero area)", (int)s, (int)degenerate);
            issue(r, BN_VAL_WARN, BN_VW_DEGENERATE_SECTOR, s, m);
        }
        if (outer == 0 && holes > 0) {
            snprintf(m, sizeof m, "sector %d: no clockwise outer loop (inverted orientation?)", (int)s);
            issue(r, BN_VAL_ERROR, BN_VE_ORIENTATION, s, m);
        } else if (outer > 1) {
            snprintf(m, sizeof m, "sector %d: %d outer loops", (int)s, (int)outer);
            issue(r, BN_VAL_WARN, BN_VW_MULTI_OUTER, s, m);
        } else if (outer == 1 && loop_index > 1) {
            /* острова должны лежать внутри внешнего контура (по первой вершине) */
            for (int32_t i = sec->wallptr; i < end; ) {
                int32_t j = i;
                while (w->walls[j].point2 == j + 1) ++j;
                if (i != outer_start && !inside_loop(w, outer_start, outer_len, w->walls[i].x, w->walls[i].y)) {
                    snprintf(m, sizeof m, "sector %d: hole at wall %d is outside outer loop", (int)s, (int)i);
                    issue(r, BN_VAL_WARN, BN_VW_HOLE_OUTSIDE, s, m);
                }
                i = j + 1;
            }
        }
    }

    int extent_warned = 0;
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *wl = &w->walls[i];
        if (bn_abs32(wl->x) > BN_COORD_HARD_LIMIT || bn_abs32(wl->y) > BN_COORD_HARD_LIMIT || wl->x == INT32_MIN || wl->y == INT32_MIN) {
            snprintf(m, sizeof m, "wall %d: (%d,%d) beyond hard limit", (int)i, (int)wl->x, (int)wl->y);
            issue(r, BN_VAL_ERROR, BN_VE_COORD_RANGE, i, m);
            loops_ok = 0;
        } else if (!extent_warned && (bn_abs32(wl->x) > BN_WORLD_EXTENT || bn_abs32(wl->y) > BN_WORLD_EXTENT)) {
            snprintf(m, sizeof m, "wall %d: (%d,%d) beyond +-%d", (int)i, (int)wl->x, (int)wl->y, BN_WORLD_EXTENT);
            issue(r, BN_VAL_WARN, BN_VW_COORD_EXTENT, i, m);
            extent_warned = 1;
        }
        if (wl->point2 >= 0 && wl->point2 < w->numwalls &&
            wl->x == w->walls[wl->point2].x && wl->y == w->walls[wl->point2].y) {
            snprintf(m, sizeof m, "wall %d has zero length", (int)i);
            issue(r, BN_VAL_ERROR, BN_VE_DEGENERATE, i, m);
        }
    }

    /* 3. Порталы-стены: симметрия и геометрия. Сектор стены — по разбиению из п. 1. */
    int32_t sect_of_wall_s = 0;
    for (int32_t i = 0; i < w->numwalls; ++i) {
        while (i >= w->sectors[sect_of_wall_s].wallptr + w->sectors[sect_of_wall_s].wallnum) sect_of_wall_s++;
        const bn_wall *wl = &w->walls[i];
        if ((wl->nextwall < 0) != (wl->nextsector < 0)) {
            snprintf(m, sizeof m, "wall %d: nextwall=%d nextsector=%d", (int)i, (int)wl->nextwall, (int)wl->nextsector);
            issue(r, BN_VAL_ERROR, BN_VE_PORTAL_PAIR, i, m);
            continue;
        }
        if (wl->nextwall < 0) continue;
        if (wl->nextwall >= w->numwalls || wl->nextsector >= w->numsectors || wl->nextwall == i) {
            snprintf(m, sizeof m, "wall %d: nextwall=%d nextsector=%d out of range", (int)i, (int)wl->nextwall, (int)wl->nextsector);
            issue(r, BN_VAL_ERROR, BN_VE_PORTAL_PAIR, i, m);
            continue;
        }
        const bn_wall *o = &w->walls[wl->nextwall];
        const bn_sector *ns = &w->sectors[wl->nextsector];
        int in_next = wl->nextwall >= ns->wallptr && wl->nextwall < ns->wallptr + ns->wallnum;
        if (o->nextwall != i || o->nextsector != sect_of_wall_s || !in_next) {
            snprintf(m, sizeof m, "wall %d <-> %d: not symmetric", (int)i, (int)wl->nextwall);
            issue(r, BN_VAL_ERROR, BN_VE_PORTAL_PAIR, i, m);
            continue;
        }
        if (loops_ok) {
            const bn_wall *wl2 = &w->walls[wl->point2], *o2 = &w->walls[o->point2];
            if (o->x != wl2->x || o->y != wl2->y || o2->x != wl->x || o2->y != wl->y) {
                snprintf(m, sizeof m, "wall %d <-> %d: geometry is not a reversed edge", (int)i, (int)wl->nextwall);
                issue(r, BN_VAL_ERROR, BN_VE_PORTAL_GEOM, i, m);
            }
        }
    }

    /* 4. Ссылки на порталы (TROR, стеновые) */
    for (int32_t s = 0; s < w->numsectors; ++s) {
        int32_t pc = w->sectors[s].ceiling.portal, pf = w->sectors[s].floor.portal;
        if (pc < -1 || pc >= w->numportals || pf < -1 || pf >= w->numportals) {
            snprintf(m, sizeof m, "sector %d: plane portal ref %d/%d", (int)s, (int)pc, (int)pf);
            issue(r, BN_VAL_ERROR, BN_VE_PLANE_PORTAL, s, m);
        }
    }
    for (int32_t i = 0; i < w->numwalls; ++i) {
        if (w->walls[i].portal < -1 || w->walls[i].portal >= w->numportals) {
            snprintf(m, sizeof m, "wall %d: portal ref %d", (int)i, (int)w->walls[i].portal);
            issue(r, BN_VAL_ERROR, BN_VE_PLANE_PORTAL, i, m);
        }
    }
    int refs_ok = r->errors == 0;
    for (int32_t p = 0; p < w->numportals; ++p) {
        const bn_portal *pt = &w->portals[p];
        if (pt->dst_sector < 0 || pt->dst_sector >= w->numsectors || pt->dst_wall < -1 || pt->dst_wall >= w->numwalls) {
            snprintf(m, sizeof m, "portal %d: dst_sector=%d dst_wall=%d", (int)p, (int)pt->dst_sector, (int)pt->dst_wall);
            issue(r, BN_VAL_ERROR, BN_VE_PORTAL_TARGET, p, m);
            refs_ok = 0;
        }
    }
    /* пары, преобразования и стыки — только на целой карте (иначе индексы небезопасны) */
    if (refs_ok && loops_ok) validate_xportals(w, r);

    /* 5. Спрайты */
    int lists_checkable = 1;
    int32_t outside_warned = 0;
    for (int32_t i = 0; i < w->sprite_hiwater && i < BN_MAXSPRITES; ++i) {
        const bn_sprite *sp = &w->sprites[i];
        if (sp->statnum == BN_STAT_FREE) continue;
        if (sp->statnum < 0 || sp->statnum >= BN_MAXSTATUS) {
            snprintf(m, sizeof m, "sprite %d: statnum=%d", (int)i, (int)sp->statnum);
            issue(r, BN_VAL_ERROR, BN_VE_SPRITE_STAT, i, m);
            lists_checkable = 0;
            continue;
        }
        if (sp->sectnum < 0 || sp->sectnum >= w->numsectors) {
            snprintf(m, sizeof m, "sprite %d: sectnum=%d", (int)i, (int)sp->sectnum);
            issue(r, BN_VAL_ERROR, BN_VE_SPRITE_SECT, i, m);
            lists_checkable = 0;
            continue;
        }
        if (loops_ok && !bn_inside(w, sp->x, sp->y, sp->sectnum)) {
            if (outside_warned < 8) {
                snprintf(m, sizeof m, "sprite %d at (%d,%d) is outside sector %d", (int)i, (int)sp->x, (int)sp->y, (int)sp->sectnum);
                issue(r, BN_VAL_WARN, BN_VW_SPRITE_OUTSIDE, i, m);
            } else {
                r->warnings++;
            }
            outside_warned++;
        }
    }
    if (lists_checkable) {
        int lc = bn_world_check_lists(w);
        if (lc) {
            snprintf(m, sizeof m, "bn_world_check_lists() = %d", lc);
            issue(r, BN_VAL_ERROR, BN_VE_LISTS, -1, m);
        }
    }

    /* 6. Высоты и старт */
    if (loops_ok) {
        int32_t ceil_warned = 0;
        for (int32_t s = 0; s < w->numsectors; ++s) {
            if (w->sectors[s].ceiling.z > w->sectors[s].floor.z) {
                if (ceil_warned++ < 4) {
                    snprintf(m, sizeof m, "sector %d: ceiling z=%d below floor z=%d", (int)s,
                             (int)w->sectors[s].ceiling.z, (int)w->sectors[s].floor.z);
                    issue(r, BN_VAL_WARN, BN_VW_CEIL_BELOW_FLOOR, s, m);
                } else {
                    r->warnings++;
                }
            }
        }
    }
    if (w->start.sector < 0 || w->start.sector >= w->numsectors) {
        snprintf(m, sizeof m, "start sector %d", (int)w->start.sector);
        issue(r, BN_VAL_ERROR, BN_VE_START, -1, m);
    } else if (loops_ok && !bn_inside(w, w->start.x, w->start.y, w->start.sector)) {
        snprintf(m, sizeof m, "start (%d,%d) outside sector %d", (int)w->start.x, (int)w->start.y, (int)w->start.sector);
        issue(r, BN_VAL_WARN, BN_VW_START_OUTSIDE, -1, m);
    }
    return r->errors;
}

int32_t bn_map_repair_portals(bn_world *w)
{
    int32_t cut = 0, sect = 0;
    for (int32_t i = 0; i < w->numwalls; ++i) {
        while (sect < w->numsectors - 1 && i >= w->sectors[sect].wallptr + w->sectors[sect].wallnum) sect++;
        bn_wall *wl = &w->walls[i];
        if (wl->nextwall < 0 && wl->nextsector < 0) continue;
        int ok = wl->nextwall >= 0 && wl->nextwall < w->numwalls && wl->nextwall != i &&
                 wl->nextsector >= 0 && wl->nextsector < w->numsectors;
        if (ok) {
            const bn_wall *o = &w->walls[wl->nextwall];
            const bn_sector *ns = &w->sectors[wl->nextsector];
            const bn_wall *wl2 = &w->walls[wl->point2], *o2 = &w->walls[o->point2];
            ok = o->nextwall == i && o->nextsector == sect &&
                 wl->nextwall >= ns->wallptr && wl->nextwall < ns->wallptr + ns->wallnum &&
                 o->x == wl2->x && o->y == wl2->y && o2->x == wl->x && o2->y == wl->y;
        }
        if (!ok) {
            wl->nextwall = -1;
            wl->nextsector = -1;
            cut++;
        }
    }
    return cut;
}
