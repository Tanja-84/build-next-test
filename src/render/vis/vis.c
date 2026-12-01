/* vis.c — фронтенд видимости: проекция стен, bunches, порядок «спереди назад». */
#include "bn_vis.h"
#include "core/bn_fixed.h"
#include <string.h>

/* Камера ближе этого к порталу → соседний сектор сканируется сразу (стена портала может
 * оказаться за ближней плоскостью, а сосед при этом виден). Как особый случай в scansector Build. */
#define NEAR_PORTAL_UNITS 16

void bn_vis_begin(bn_vis *v, const bn_world *w, const bn_camera *cam, const bn_view *view)
{
    v->w = w;
    v->cam = cam;
    v->view = view;
    v->nwalls = 0;
    v->nbunches = 0;
    v->alive = 0;
    v->sectors_scanned = 0;
    v->overflow = 0;
    v->clip_on = 0;
    memset(v->scanned, 0, (size_t)((w->numsectors + 7) / 8));
}

static int64_t clip_side(const bn_vis *v, int64_t px, int64_t py)
{
    return ((int64_t)v->clip_bx - v->clip_ax) * (py - v->clip_ay) - ((int64_t)v->clip_by - v->clip_ay) * (px - v->clip_ax);
}

void bn_vis_set_clip_line(bn_vis *v, bn_coord ax, bn_coord ay, bn_coord bx, bn_coord by)
{
    v->clip_ax = ax; v->clip_ay = ay; v->clip_bx = bx; v->clip_by = by;
    v->clip_on = 1;
    const int64_t c = clip_side(v, v->cam->x, v->cam->y);
    /* камера на прямой портала — снаружи сектора за ним (его сторона — положительная) */
    v->clip_cam = c > 0 ? 1 : -1;
}

int bn_vis_beyond_clip(const bn_vis *v, int64_t px, int64_t py)
{
    if (!v->clip_on) return 1;
    const int64_t c = clip_side(v, px, py);
    return v->clip_cam > 0 ? c < 0 : c > 0;
}

int bn_vis_is_scanned(const bn_vis *v, int32_t s)
{
    return (v->scanned[s >> 3] >> (s & 7)) & 1;
}

/* Мир → камера (Q8): f = d·(cos, sin), r = d·(−sin, cos). */
static void to_cam(const bn_vis *v, bn_coord x, bn_coord y, int64_t *f, int64_t *r)
{
    int64_t dx = (int64_t)x - v->cam->x, dy = (int64_t)y - v->cam->y;
    *f = (dx * v->view->cos_q30 + dy * v->view->sin_q30) >> (30 - BN_VIS_Q);
    *r = (dy * v->view->cos_q30 - dx * v->view->sin_q30) >> (30 - BN_VIS_Q);
}

/* Экранная X (Q16) точки камеры с f ≥ NEAR. */
static int64_t proj_x(const bn_vis *v, int64_t f, int64_t r)
{
    return ((int64_t)v->view->cx << 16) + bn_muldiv64(r, (int64_t)v->view->focal << 16, f);
}

/* Первый столбец, чей центр (x + 0,5) не левее sx (Q16). */
static int32_t col_from(int64_t sx_q16)
{
    int64_t c = (sx_q16 + 32767) >> 16;
    if (c < -1) c = -1;
    if (c > 1 << 20) c = 1 << 20;
    return (int32_t)c;
}

static int camera_near_wall(const bn_vis *v, int32_t wi);

/* Проекция одной стены. 0 — не видна. */
static int project_wall(const bn_vis *v, int32_t wi, int32_t sector, bn_vis_wall *out)
{
    const bn_world *w = v->w;
    const bn_wall *a = &w->walls[wi], *b = &w->walls[a->point2];
    int64_t ax = (int64_t)a->x - v->cam->x, ay = (int64_t)a->y - v->cam->y;
    int64_t bx = (int64_t)b->x - v->cam->x, by = (int64_t)b->y - v->cam->y;
    /* вид через стену-портал: стена целиком по сторону камеры от портала — не видна */
    if (v->clip_on && !bn_vis_beyond_clip(v, a->x, a->y) && !bn_vis_beyond_clip(v, b->x, b->y)) return 0;

    /* M8: камера вплотную к стене-порталу или на её прямой (тело вот-вот пройдёт его): стена —
     * за ближней плоскостью, но окно портала — весь экран */
    const int near_portal = a->nextsector < 0 && a->portal >= 0 && camera_near_wall(v, wi);
    int64_t f1, r1, f2, r2;
    to_cam(v, a->x, a->y, &f1, &r1);
    to_cam(v, b->x, b->y, &f2, &r2);

    /* камера справа от направления стены (внутри сектора) → лицевая сторона */
    int64_t cross = (by - ay) * ax - (bx - ax) * ay;
    if (cross < 0 || (cross == 0 && !near_portal)) return 0;
    if ((f1 < BN_VIS_NEAR && f2 < BN_VIS_NEAR) || cross == 0) {
        if (!near_portal) return 0;
        /* весь экран — только если камера смотрит на прямую стены (нормаль (ey, −ex) — от камеры
         * к стене): тело, только что прошедшее портал, смотрит от него — портал за спиной */
        const int64_t ex = bx - ax, ey = by - ay;
        if (ey * v->view->cos_q30 - ex * v->view->sin_q30 <= 0) return 0;
        out->wall = wi;
        out->sector = sector;
        out->x1 = 0;
        out->x2 = v->view->w - 1;
        out->f1 = f1; out->r1 = r1; out->f2 = f2; out->r2 = r2;
        out->next = -1;
        return 1;
    }

    int64_t cf1 = f1, cr1 = r1, cf2 = f2, cr2 = r2;
    if (cf1 < BN_VIS_NEAR) {
        cr1 = r1 + bn_muldiv64(r2 - r1, BN_VIS_NEAR - f1, f2 - f1);
        cf1 = BN_VIS_NEAR;
    } else if (cf2 < BN_VIS_NEAR) {
        cr2 = r2 + bn_muldiv64(r1 - r2, BN_VIS_NEAR - f2, f1 - f2);
        cf2 = BN_VIS_NEAR;
    }
    int64_t sx1 = proj_x(v, cf1, cr1), sx2 = proj_x(v, cf2, cr2);
    if (sx1 >= sx2) return 0;
    int32_t x1 = col_from(sx1), x2 = col_from(sx2) - 1;
    if (x1 < 0) x1 = 0;
    if (x2 > v->view->w - 1) x2 = v->view->w - 1;
    if (x1 > x2) return 0;

    out->wall = wi;
    out->sector = sector;
    out->x1 = x1;
    out->x2 = x2;
    out->f1 = f1; out->r1 = r1; out->f2 = f2; out->r2 = r2;
    out->next = -1;
    return 1;
}

static int32_t new_bunch(bn_vis *v, int32_t wi)
{
    if (v->nbunches >= BN_VIS_MAXBUNCHES) { v->overflow = 1; return -1; }
    bn_vis_bunch *b = &v->bunches[v->nbunches];
    b->first = b->last = wi;
    b->x1 = v->walls[wi].x1;
    b->x2 = v->walls[wi].x2;
    b->alive = 1;
    v->live_pos[v->nbunches] = v->alive;
    v->live[v->alive++] = v->nbunches;
    return v->nbunches++;
}

/* Убрать bunch из списка живых, сохранив порядок остальных. */
static void unlink_live(bn_vis *v, int32_t b)
{
    int32_t p = v->live_pos[b];
    for (int32_t i = p; i + 1 < v->alive; ++i) {
        v->live[i] = v->live[i + 1];
        v->live_pos[v->live[i]] = i;
    }
    v->alive--;
    v->bunches[b].alive = 0;
}

/* Камера рядом с отрезком стены (в пределах NEAR_PORTAL_UNITS)? */
static int camera_near_wall(const bn_vis *v, int32_t wi)
{
    const bn_wall *a = &v->w->walls[wi], *b = &v->w->walls[a->point2];
    int64_t ex = (int64_t)b->x - a->x, ey = (int64_t)b->y - a->y;
    int64_t px = (int64_t)v->cam->x - a->x, py = (int64_t)v->cam->y - a->y;
    int64_t len = (int64_t)bn_isqrt64((uint64_t)(ex * ex + ey * ey));
    if (len == 0) return 0;
    int64_t cross = ex * py - ey * px;
    if (cross < 0) cross = -cross;
    if (cross > NEAR_PORTAL_UNITS * len) return 0;
    int64_t dot = ex * px + ey * py;
    return dot >= -NEAR_PORTAL_UNITS * len && dot <= len * len + NEAR_PORTAL_UNITS * len;
}

void bn_vis_scan_sector(bn_vis *v, int32_t s)
{
    const bn_world *w = v->w;
    if (s < 0 || s >= w->numsectors || bn_vis_is_scanned(v, s)) return;
    v->scanned[s >> 3] |= (uint8_t)(1u << (s & 7));
    v->scanned_list[v->sectors_scanned++] = s;

    const bn_sector *sec = &w->sectors[s];
    int32_t a = sec->wallptr, end = sec->wallptr + sec->wallnum;
    while (a < end) {
        /* контур [a..b] (стены подряд, см. инварианты HANDBOOK §6) */
        int32_t b = a;
        while (b < end - 1 && w->walls[b].point2 == b + 1) ++b;
        int32_t cur = -1, first_bunch = -1, prev_vw = -1;
        for (int32_t k = a; k <= b; ++k) {
            if (v->nwalls >= BN_VIS_MAXWALLS) { v->overflow = 1; cur = -1; break; }
            bn_vis_wall *vw = &v->walls[v->nwalls];
            if (!project_wall(v, k, s, vw)) { cur = -1; prev_vw = -1; continue; }
            int32_t idx = v->nwalls++;
            if (cur >= 0 && prev_vw >= 0 && v->walls[prev_vw].x2 + 1 == vw->x1) {
                v->walls[prev_vw].next = idx;
                v->bunches[cur].last = idx;
                v->bunches[cur].x2 = vw->x2;
            } else {
                cur = new_bunch(v, idx);
                if (cur < 0) break;
                if (k == a) first_bunch = cur;
            }
            prev_vw = idx;
        }
        /* замыкание контура: последний bunch продолжается первым */
        if (first_bunch >= 0 && cur >= 0 && cur != first_bunch && prev_vw >= 0 &&
            v->walls[prev_vw].wall == b && v->walls[prev_vw].x2 + 1 == v->bunches[first_bunch].x1) {
            bn_vis_bunch *fb = &v->bunches[first_bunch], *cb = &v->bunches[cur];
            v->walls[cb->last].next = fb->first;
            cb->last = fb->last;
            cb->x2 = fb->x2;
            unlink_live(v, first_bunch);
        }
        a = b + 1;
    }
    /* Соседи через порталы, к которым камера почти прижата: сканируются сразу. */
    for (int32_t k = sec->wallptr; k < end; ++k) {
        int32_t n = w->walls[k].nextsector;
        if (n >= 0 && !bn_vis_is_scanned(v, n) && camera_near_wall(v, k)) bn_vis_scan_sector(v, n);
    }
}

/* Сторона точки (x, y) относительно направленного отрезка (ax, ay) → (bx, by). */
static int64_t side_seg(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t x, int64_t y)
{
    return (bx - ax) * (y - ay) - (by - ay) * (x - ax);
}

static int sgn(int64_t x) { return (x > 0) - (x < 0); }

int bn_vis_segfront(const bn_vis *v, int64_t ax1, int64_t ay1, int64_t bx1, int64_t by1,
                    int64_t ax2, int64_t ay2, int64_t bx2, int64_t by2)
{
    /* всё относительно камеры (камера — начало координат) */
    const int64_t cx = v->cam->x, cy = v->cam->y;
    ax1 -= cx; ay1 -= cy; bx1 -= cx; by1 -= cy;
    ax2 -= cx; ay2 -= cy; bx2 -= cx; by2 -= cy;
    int cam1 = sgn(side_seg(ax1, ay1, bx1, by1, 0, 0));
    int s1 = sgn(side_seg(ax1, ay1, bx1, by1, ax2, ay2)) * cam1, s2 = sgn(side_seg(ax1, ay1, bx1, by1, bx2, by2)) * cam1;
    if (s1 >= 0 && s2 >= 0 && (s1 | s2)) return 0;      /* B целиком со стороны камеры от линии A */
    if (s1 <= 0 && s2 <= 0 && (s1 | s2)) return 1;      /* B целиком за линией A */
    int cam2 = sgn(side_seg(ax2, ay2, bx2, by2, 0, 0));
    int t1 = sgn(side_seg(ax2, ay2, bx2, by2, ax1, ay1)) * cam2, t2 = sgn(side_seg(ax2, ay2, bx2, by2, bx1, by1)) * cam2;
    if (t1 >= 0 && t2 >= 0 && (t1 | t2)) return 1;      /* A целиком со стороны камеры от линии B */
    if (t1 <= 0 && t2 <= 0 && (t1 | t2)) return 0;
    /* отрезки пересекаются или коллинеарны: сравнить глубины середин */
    int64_t f1, r1, f2, r2;
    to_cam(v, (bn_coord)(cx + (ax1 + bx1) / 2), (bn_coord)(cy + (ay1 + by1) / 2), &f1, &r1);
    to_cam(v, (bn_coord)(cx + (ax2 + bx2) / 2), (bn_coord)(cy + (ay2 + by2) / 2), &f2, &r2);
    return f1 <= f2;
}

int bn_vis_wallfront(const bn_vis *v, int32_t wa, int32_t wb)
{
    const bn_wall *a1 = &v->w->walls[wa], *b1 = &v->w->walls[a1->point2];
    const bn_wall *a2 = &v->w->walls[wb], *b2 = &v->w->walls[a2->point2];
    return bn_vis_segfront(v, a1->x, a1->y, b1->x, b1->y, a2->x, a2->y, b2->x, b2->y);
}

int bn_vis_point_in_front(const bn_vis *v, int32_t wi, int64_t px, int64_t py)
{
    const bn_wall *a = &v->w->walls[wi], *b = &v->w->walls[a->point2];
    int64_t cs = side_seg(a->x, a->y, b->x, b->y, v->cam->x, v->cam->y);
    int64_t ps = side_seg(a->x, a->y, b->x, b->y, px, py);
    return ps == 0 || sgn(ps) == sgn(cs);
}

/* Стена bunch, накрывающая столбец x (bunch монотонен по X). */
static int32_t wall_at(const bn_vis *v, const bn_vis_bunch *b, int32_t x)
{
    int32_t i = b->first;
    while (i >= 0 && v->walls[i].x2 < x) i = v->walls[i].next;
    return i;
}

/* 1 — bunch a спереди b; 0 — b спереди a; −1 — не пересекаются по X. */
static int bunchfront(const bn_vis *v, int32_t ia, int32_t ib)
{
    const bn_vis_bunch *a = &v->bunches[ia], *b = &v->bunches[ib];
    int32_t xo = a->x1 > b->x1 ? a->x1 : b->x1;
    int32_t xe = a->x2 < b->x2 ? a->x2 : b->x2;
    if (xo > xe) return -1;
    int32_t wa = wall_at(v, a, xo), wb = wall_at(v, b, xo);
    if (wa < 0 || wb < 0) return -1;
    return bn_vis_wallfront(v, v->walls[wa].wall, v->walls[wb].wall);
}

int32_t bn_vis_pick_closest(bn_vis *v)
{
    if (v->alive <= 0) return -1;
    const int32_t *live = v->live;
    const int32_t n = v->alive;
    int32_t c = live[0];
    for (int32_t i = 1; i < n; ++i)
        if (bunchfront(v, live[i], c) == 1) c = live[i];
    /* Перепроверка: отношение «спереди» не обязано быть транзитивным на всём наборе. */
    for (int32_t guard = 0; guard < n; ++guard) {
        int32_t switched = 0;
        for (int32_t i = 0; i < n; ++i) {
            if (live[i] == c) continue;
            if (bunchfront(v, live[i], c) == 1) { c = live[i]; switched = 1; break; }
        }
        if (!switched) break;
    }
    return c;
}

void bn_vis_kill(bn_vis *v, int32_t b)
{
    if (b >= 0 && b < v->nbunches && v->bunches[b].alive) unlink_live(v, b);
}

/* t = (s·f1 − r1) / ((r2 − r1) − s·(f2 − f1)), s = (2x + 1 − 2cx) / (2·focal). */
void bn_vis_column_hit(const bn_vis *v, const bn_vis_wall *vw, int32_t x, bn_vis_hit *hit)
{
    int64_t num_s = 2 * (int64_t)x + 1 - 2 * (int64_t)v->view->cx;
    int64_t den_s = 2 * (int64_t)v->view->focal;
    int64_t tn = num_s * vw->f1 - den_s * vw->r1;
    int64_t td = den_s * (vw->r2 - vw->r1) - num_s * (vw->f2 - vw->f1);
    int64_t t = td != 0 ? bn_muldiv64(tn, 65536, td) : 0;
    if (t < 0) t = 0;
    if (t > 65536) t = 65536;
    hit->t_q16 = (int32_t)t;
    int64_t d = vw->f1 + (((vw->f2 - vw->f1) * t) >> 16);
    hit->depth_q8 = d < BN_VIS_NEAR ? BN_VIS_NEAR : d;
    const bn_wall *a = &v->w->walls[vw->wall], *b = &v->w->walls[a->point2];
    hit->px = (bn_coord)((int64_t)a->x + ((((int64_t)b->x - a->x) * t) >> 16));
    hit->py = (bn_coord)((int64_t)a->y + ((((int64_t)b->y - a->y) * t) >> 16));
}
