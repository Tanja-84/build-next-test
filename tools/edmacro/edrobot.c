/*
 * edrobot.c — «робот-пользователь» редактора, см. edrobot.h.
 */
#include "edrobot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bn_fixed.h"
#include "world/bn_geom.h"

#define MAX_PTS 4096

typedef struct {
    bn_edui  *ui;
    bn_edit  *ed;
    bn_world *w;
    char     *err;
    size_t    errlen;
    bn_coord  fit_cx, fit_cy;
    int32_t   fit_scale;
    bn_coord  vcx, vcy;                 /* вид, который робот выставил последним */
    int32_t   vscale;
} robot;

/* ---- события ---- */

static void ev(robot *r, uint8_t type, int32_t key, uint32_t mods, int32_t x, int32_t y, int32_t a)
{
    bn_ui_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.key = key;
    e.mods = mods;
    e.x = x;
    e.y = y;
    e.a = a;
    bn_edui_event(r->ui, &e);
}

static void ptr(robot *r, bn_coord x, bn_coord y) { ev(r, BN_UI_PTR_WORLD, 0, 0, x, y, 0); }
static void key(robot *r, int32_t k, uint32_t mods) { ev(r, BN_UI_KEY, k, mods, 0, 0, 0); }
static void view(robot *r, bn_coord cx, bn_coord cy, int32_t scale)
{
    ev(r, BN_UI_VIEW, 0, 0, cx, cy, scale);
    r->vcx = cx;
    r->vcy = cy;
    r->vscale = scale;
}

/* Как человек: вид меняется, только когда нужен другой. look_at — точка в средней части
 * экрана (640×376, по краям по 20 %) на заданном масштабе; look_room — вся комната (сектор
 * точки) на экране, масштаб — ступенями ×2, как колесом. Иначе вид скакал бы на каждой стене. */
static void look_at(robot *r, bn_coord x, bn_coord y, int32_t scale)
{
    const int64_t hw = (int64_t)192 * 65536 / scale, hh = (int64_t)113 * 65536 * 6 / 5 / scale;
    if (scale == r->vscale && x >= r->vcx - hw && x <= r->vcx + hw && y >= r->vcy - hh && y <= r->vcy + hh) return;
    view(r, x, y, scale);
}

static int32_t look_room(robot *r, bn_coord x, bn_coord y)
{
    const int32_t s = bn_edit_sector_at(r->w, x, y);
    if (s < 0) { look_at(r, x, y, 1 << 14); return 1 << 14; }
    bn_coord x0 = x, y0 = y, x1 = x, y1 = y;
    for (int32_t i = r->w->sectors[s].wallptr; i < r->w->sectors[s].wallptr + r->w->sectors[s].wallnum; ++i) {
        const bn_wall *wl = &r->w->walls[i];
        if (wl->x < x0) x0 = wl->x;
        if (wl->x > x1) x1 = wl->x;
        if (wl->y < y0) y0 = wl->y;
        if (wl->y > y1) y1 = wl->y;
    }
    int32_t scale = 1 << 16;                      /* крупнее 1 пикселя на единицу не нужно */
    while (scale > (1 << 10) && ((((int64_t)x1 - x0 + 1) * scale) >> 16 > 560 || (((((int64_t)y1 - y0 + 1) * scale) >> 16) * 5) / 6 > 320))
        scale >>= 1;
    const bn_coord cx = (bn_coord)(((int64_t)x0 + x1) / 2), cy = (bn_coord)(((int64_t)y0 + y1) / 2);
    const int64_t hw = (int64_t)300 * 65536 / scale, hh = (int64_t)170 * 65536 * 6 / 5 / scale;
    const int inside = r->vscale == scale && x0 >= r->vcx - hw && x1 <= r->vcx + hw && y0 >= r->vcy - hh && y1 <= r->vcy + hh;
    if (!inside) view(r, cx, cy, scale);
    return scale;
}

/* Пауза при показе журнала по кадрам (при мгновенном воспроизведении не действует). */
static void pause_frames(robot *r, int32_t frames)
{
    char line[24];
    snprintf(line, sizeof line, "wait %d", (int)frames);
    bn_edui_note(r->ui, line);
}

static void text(robot *r, int32_t v)
{
    bn_ui_event e;
    memset(&e, 0, sizeof e);
    e.type = BN_UI_TEXT;
    snprintf(e.text, sizeof e.text, "%d", (int)v);
    bn_edui_event(r->ui, &e);
}

static int fail(robot *r, const char *what, int32_t index)
{
    snprintf(r->err, r->errlen, "%s %d: %s", what, (int)index, bn_edit_error(r->ed));
    return -1;
}

static int refused(robot *r, uint32_t before, const char *what, int32_t index)
{
    return bn_edui_refusals(r->ui) != before ? fail(r, what, index) : 0;
}

/* ---- геометрия карты-образца ---- */

static int64_t loop_area(const bn_world *w, int32_t first)
{
    int64_t a = 0;
    int32_t i = first;
    do {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        a += (int64_t)p->x * q->y - (int64_t)q->x * p->y;
        i = p->point2;
    } while (i != first);
    return a < 0 ? -a : a;
}

/* Контуры сектора (первые стены); *outer — с наибольшей площадью. */
static int32_t loops_of(const bn_world *w, int32_t s, int32_t *first, int32_t max, int32_t *outer)
{
    const int32_t a = w->sectors[s].wallptr, b = a + w->sectors[s].wallnum;
    int32_t n = 0;
    for (int32_t i = a; i < b; ++i) {
        int seen = 0;                       /* стена уже в найденном контуре? */
        for (int32_t k = 0; k < n && k < max && !seen; ++k) {
            int32_t j = first[k];
            do { seen = j == i; j = w->walls[j].point2; } while (j != first[k] && !seen);
        }
        if (seen) continue;
        if (n < max) first[n] = i;
        n++;
    }
    *outer = 0;
    for (int32_t k = 1; k < n && k < max; ++k)
        if (loop_area(w, first[k]) > loop_area(w, first[*outer])) *outer = k;
    return n;
}

static int32_t loop_points(const bn_world *w, int32_t first, bn_point *p, int32_t max)
{
    int32_t n = 0, i = first;
    do { if (n < max) { p[n].x = w->walls[i].x; p[n].y = w->walls[i].y; } n++; i = w->walls[i].point2; } while (i != first);
    return n;
}

static int32_t find_wall(const bn_world *w, bn_coord ax, bn_coord ay, bn_coord bx, bn_coord by)
{
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        if (p->x == ax && p->y == ay && q->x == bx && q->y == by) return i;
    }
    return -1;
}

static int32_t sector_of_wall(const bn_world *w, int32_t wall)
{
    for (int32_t s = 0; s < w->numsectors; ++s)
        if (wall >= w->sectors[s].wallptr && wall < w->sectors[s].wallptr + w->sectors[s].wallnum) return s;
    return -1;
}

/* Точка у середины стены, на d единиц в сторону её сектора (side = +1) или наружу (−1). */
static void beside_wall(const bn_world *w, int32_t wall, int32_t num, int32_t den, int32_t d, int32_t side, bn_coord *x, bn_coord *y)
{
    const bn_wall *a = &w->walls[wall], *b = &w->walls[a->point2];
    const int64_t dx = (int64_t)b->x - a->x, dy = (int64_t)b->y - a->y;
    const int64_t len = (int64_t)bn_isqrt64((uint64_t)(dx * dx + dy * dy)) + 1;
    *x = (bn_coord)(a->x + dx * num / den - side * dy * d / len);
    *y = (bn_coord)(a->y + dy * num / den + side * dx * d / len);
}

/* ---- панель свойств ---- */

/* Панель открыта на поле 0: поля, отличные от want, — DOWN до поля, число, ENTER. */
static int set_fields(robot *r, int kind, int32_t index, const bn_world *ref, int32_t ref_index, const char *what)
{
    const int32_t nf = bn_edit_field_count(kind);
    int32_t cur = 0;
    for (int32_t f = 0; f < nf; ++f) {
        int32_t want, have;
        if (bn_edit_get(ref, kind, ref_index, f, &want) || bn_edit_get(r->w, kind, index, f, &have)) continue;
        if (want == have) continue;
        while (cur < f) { key(r, BN_K_DOWN, 0); cur++; }
        const uint32_t before = bn_edui_refusals(r->ui);
        text(r, want);
        key(r, BN_K_ENTER, 0);
        if (refused(r, before, what, index)) { key(r, BN_K_ESC, 0); return -1; }
        if (bn_edit_get(r->w, kind, index, f, &have) || have != want) {
            snprintf(r->err, r->errlen, "%s %d: field %s is %d, wanted %d", what, (int)index, bn_edit_field_name(kind, f), (int)have, (int)want);
            key(r, BN_K_ESC, 0);
            return -1;
        }
    }
    key(r, BN_K_ESC, 0);
    return 0;
}

/* ---- шаги ---- */

typedef struct { int32_t sect; int64_t area; } sref;

static int cmp_area_desc(const void *a, const void *b)
{
    const sref *x = (const sref *)a, *y = (const sref *)b;
    return x->area < y->area ? 1 : x->area > y->area ? -1 : x->sect - y->sect;
}

static int is_vertex(const bn_world *w, bn_coord x, bn_coord y)
{
    int32_t t;
    return bn_edit_walls_at(w, x, y, &t, 1) > 0;
}

/* Нарисовать контур: SPACE по углам, начиная с угла, которого ещё нет на карте (тогда это
 * новый сектор, а не разбиение), и SPACE на первом угле — замкнуть. */
static int draw_outline(robot *r, const bn_point *p, int32_t n, const char *what, int32_t index)
{
    int32_t k = 0;
    for (int32_t i = 0; i < n; ++i) if (!is_vertex(r->w, p[i].x, p[i].y)) { k = i; break; }
    const int32_t sectors = r->w->numsectors;
    const uint32_t before = bn_edui_refusals(r->ui);
    for (int32_t j = 0; j <= n; ++j) {
        const bn_point *q = &p[(k + j) % n];
        ptr(r, q->x, q->y);
        key(r, BN_K_SPACE, 0);
    }
    if (refused(r, before, what, index)) return -1;
    if (r->w->numsectors != sectors + 1) {
        snprintf(r->err, r->errlen, "%s %d: the outline did not become a sector (%d sectors)", what, (int)index, (int)r->w->numsectors);
        return -1;
    }
    return 0;
}

/* Навести курсор на стену wall: сначала на виде всей комнаты, у середины стены со стороны её
 * сектора; не вышло (короткая стена у вершины) — приблизиться к ней. */
static int try_wall(robot *r, int32_t wall)
{
    static const int32_t ts[][2] = { { 1, 2 }, { 3, 8 }, { 5, 8 }, { 1, 4 }, { 3, 4 } };
    static const int32_t ds[] = { 2, 1, 3 };
    for (int32_t ti = 0; ti < 5; ++ti)
        for (int32_t di = 0; di < 3; ++di) {
            bn_coord x, y;
            beside_wall(r->w, wall, ts[ti][0], ts[ti][1], ds[di], 1, &x, &y);
            ptr(r, x, y);
            int32_t idx = -1;
            if (bn_edui_hover(r->ui, &idx, NULL) == BN_UI_HOVER_WALL && idx == wall) return 0;
        }
    return -1;
}

static int aim_wall(robot *r, int32_t wall)
{
    static const int32_t zooms[] = { 1 << 16, 1 << 18, 1 << 21 };
    bn_coord x, y;
    beside_wall(r->w, wall, 1, 2, 2, 1, &x, &y);
    look_room(r, x, y);
    if (try_wall(r, wall) == 0) return 0;
    for (int32_t zi = 0; zi < 3; ++zi) {
        look_at(r, x, y, zooms[zi]);
        if (try_wall(r, wall) == 0) return 0;
    }
    snprintf(r->err, r->errlen, "wall %d: cannot point at it", (int)wall);
    return -1;
}

static int aim_sprite(robot *r, int32_t sprite)
{
    static const int32_t zooms[] = { 0, 1 << 16, 1 << 18, 1 << 21 };
    const bn_sprite *sp = &r->w->sprites[sprite];
    for (int32_t zi = 0; zi < 4; ++zi) {
        if (zooms[zi]) look_at(r, sp->x, sp->y, zooms[zi]);
        else look_room(r, sp->x, sp->y);
        ptr(r, sp->x, sp->y);
        int32_t idx = -1;
        if (bn_edui_hover(r->ui, &idx, NULL) == BN_UI_HOVER_SPRITE && idx == sprite) return 0;
    }
    snprintf(r->err, r->errlen, "sprite %d: cannot point at it", (int)sprite);
    return -1;
}

int bn_edrobot_build(bn_edui *ui, const bn_world *ref, char *err, size_t errlen)
{
    robot R, *r = &R;
    memset(r, 0, sizeof R);
    r->ui = ui;
    r->ed = bn_edui_edit(ui);
    r->w = bn_edit_world(r->ed);
    r->err = err;
    r->errlen = errlen;
    err[0] = '\0';
    if (bn_edui_mode(ui) != BN_UI_MODE_2D) key(r, BN_K_ENTER, 0);

    /* вид «вся карта» (как bn_map2d_fit для кадра 640×376 с полями) — на нём рисуются контуры */
    bn_coord x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (int32_t i = 0; i < ref->numwalls; ++i) {
        const bn_wall *wl = &ref->walls[i];
        if (i == 0 || wl->x < x0) x0 = wl->x;
        if (i == 0 || wl->x > x1) x1 = wl->x;
        if (i == 0 || wl->y < y0) y0 = wl->y;
        if (i == 0 || wl->y > y1) y1 = wl->y;
    }
    r->fit_cx = (bn_coord)(((int64_t)x0 + x1) / 2);
    r->fit_cy = (bn_coord)(((int64_t)y0 + y1) / 2);
    const int64_t sx = ((int64_t)592 << 16) / ((int64_t)x1 - x0 + 1), sy = ((int64_t)(328 * 6 / 5) << 16) / ((int64_t)y1 - y0 + 1);
    r->fit_scale = (int32_t)bn_clamp32((int32_t)(sx < sy ? sx : sy), 16, 1 << 22);
    view(r, r->fit_cx, r->fit_cy, r->fit_scale);

    static sref order[BN_MAXSECTORS];
    static bn_point pts[MAX_PTS];
    int32_t firsts[64], outer;
    for (int32_t s = 0; s < ref->numsectors; ++s) {
        loops_of(ref, s, firsts, 64, &outer);
        order[s].sect = s;
        order[s].area = loop_area(ref, firsts[outer]);
    }
    qsort(order, (size_t)ref->numsectors, sizeof *order, cmp_area_desc);

    /* 1. контуры секторов: от больших к меньшим (внешний раньше внутреннего) */
    for (int32_t k = 0; k < ref->numsectors; ++k) {
        const int32_t s = order[k].sect;
        loops_of(ref, s, firsts, 64, &outer);
        const int32_t n = loop_points(ref, firsts[outer], pts, MAX_PTS);
        if (n > MAX_PTS) { snprintf(err, errlen, "sector %d: too many corners", (int)s); return -1; }
        if (draw_outline(r, pts, n, "sector", s)) return -1;
        pause_frames(r, 12);
    }

    /* 2. колонны: остров без своего сектора — внутренний сектор и CTRL+DELETE в нём */
    for (int32_t s = 0; s < ref->numsectors; ++s) {
        const int32_t nl = loops_of(ref, s, firsts, 64, &outer);
        for (int32_t k = 0; k < nl; ++k) {
            if (k == outer || ref->walls[firsts[k]].nextwall >= 0) continue;
            const int32_t n = loop_points(ref, firsts[k], pts, MAX_PTS);
            if (draw_outline(r, pts, n, "pillar in sector", s)) return -1;
            bn_coord px, py;
            beside_wall(ref, firsts[k], 1, 2, 4, -1, &px, &py);      /* внутрь колонны */
            ptr(r, px, py);
            int32_t hs = -1;
            bn_edui_hover(ui, NULL, &hs);
            if (hs < 0 || bn_inside(ref, px, py, s)) { snprintf(err, errlen, "pillar in sector %d: no point inside", (int)s); return -1; }
            const int32_t sectors = r->w->numsectors;
            const uint32_t before = bn_edui_refusals(ui);
            key(r, BN_K_DELETE, BN_UI_CTRL);
            if (refused(r, before, "pillar in sector", s)) return -1;
            if (r->w->numsectors != sectors - 1) { snprintf(err, errlen, "pillar in sector %d: not deleted", (int)s); return -1; }
            pause_frames(r, 12);
        }
    }
    pause_frames(r, 30);

    /* 3. свойства секторов: SHIFT+TAB в точке у первой стены внешнего контура */
    for (int32_t s = 0; s < ref->numsectors; ++s) {
        loops_of(ref, s, firsts, 64, &outer);
        bn_coord px, py;
        beside_wall(ref, firsts[outer], 1, 2, 4, 1, &px, &py);
        if (!bn_inside(ref, px, py, s)) { snprintf(err, errlen, "sector %d: no probe point", (int)s); return -1; }
        look_at(r, px, py, r->fit_scale);
        ptr(r, px, py);
        int32_t ns = -1;
        bn_edui_hover(ui, NULL, &ns);
        if (ns < 0 || !bn_inside(r->w, px, py, ns)) { snprintf(err, errlen, "sector %d: probe point outside", (int)s); return -1; }
        key(r, BN_K_TAB, BN_UI_SHIFT);
        if (set_fields(r, BN_EK_SECTOR, ns, ref, s, "sector")) return -1;
    }

    /* 4. стены: TAB у стены — поля */
    for (int32_t i = 0; i < ref->numwalls; ++i) {
        const bn_wall *a = &ref->walls[i], *b = &ref->walls[a->point2];
        const int32_t nw = find_wall(r->w, a->x, a->y, b->x, b->y);
        if (nw < 0) { snprintf(err, errlen, "wall %d (%d,%d) is missing", (int)i, (int)a->x, (int)a->y); return -1; }
        int same = 1;
        for (int32_t f = 0; f < BN_EF_W_COUNT && same; ++f) {
            int32_t va, vb;
            bn_edit_get(ref, BN_EK_WALL, i, f, &va);
            bn_edit_get(r->w, BN_EK_WALL, nw, f, &vb);
            same = va == vb;
        }
        if (same) continue;
        if (aim_wall(r, nw)) return -1;
        key(r, BN_K_TAB, 0);
        if (set_fields(r, BN_EK_WALL, nw, ref, i, "wall")) return -1;
    }

    /* 5. спрайты: S в точке, TAB — поля */
    for (int32_t i = 0; i < ref->sprite_hiwater; ++i) {
        if (!bn_sprite_is_used(ref, i)) continue;
        const bn_sprite *sp = &ref->sprites[i];
        look_room(r, sp->x, sp->y);
        ptr(r, sp->x, sp->y);
        static uint8_t was[BN_MAXSPRITES];
        for (int32_t j = 0; j < r->w->sprite_hiwater; ++j) was[j] = (uint8_t)bn_sprite_is_used(r->w, j);
        const int32_t hi = r->w->sprite_hiwater;
        const uint32_t before = bn_edui_refusals(ui);
        key(r, BN_K_A + ('S' - 'A'), 0);
        if (refused(r, before, "sprite", i)) return -1;
        int32_t ni = -1;
        for (int32_t j = 0; j < r->w->sprite_hiwater && ni < 0; ++j)
            if (bn_sprite_is_used(r->w, j) && (j >= hi || !was[j])) ni = j;
        if (ni < 0) { snprintf(err, errlen, "sprite %d: not added", (int)i); return -1; }
        if (aim_sprite(r, ni)) return -1;
        key(r, BN_K_TAB, 0);
        if (set_fields(r, BN_EK_SPRITE, ni, ref, i, "sprite")) return -1;
    }

    /* 6. старт: P в точке, SHIFT+P — высота и угол */
    look_at(r, ref->start.x, ref->start.y, r->fit_scale);
    ptr(r, ref->start.x, ref->start.y);
    const uint32_t before = bn_edui_refusals(ui);
    key(r, BN_K_A + ('P' - 'A'), 0);
    if (refused(r, before, "start", 0)) return -1;
    key(r, BN_K_A + ('P' - 'A'), BN_UI_SHIFT);
    if (set_fields(r, BN_EK_START, 0, ref, 0, "start")) return -1;

    /* напоследок — вся карта на экране */
    key(r, BN_K_HOME, 0);
    pause_frames(r, 60);
    return 0;
}

/* ---- сравнение карт ---- */

int bn_edrobot_same_map(const bn_world *a, const bn_world *b, char *msg, size_t msglen)
{
    msg[0] = '\0';
    if (a->numsectors != b->numsectors || a->numwalls != b->numwalls || a->sprites_used != b->sprites_used) {
        snprintf(msg, msglen, "counts: sectors %d/%d walls %d/%d sprites %d/%d", (int)a->numsectors, (int)b->numsectors,
                 (int)a->numwalls, (int)b->numwalls, (int)a->sprites_used, (int)b->sprites_used);
        return 0;
    }
    for (int32_t i = 0; i < a->numwalls; ++i) {
        const bn_wall *p = &a->walls[i], *q = &a->walls[p->point2];
        const int32_t j = find_wall(b, p->x, p->y, q->x, q->y);
        if (j < 0) { snprintf(msg, msglen, "wall %d (%d,%d) missing", (int)i, (int)p->x, (int)p->y); return 0; }
        for (int32_t f = 0; f < BN_EF_W_COUNT; ++f) {
            int32_t va, vb;
            bn_edit_get(a, BN_EK_WALL, i, f, &va);
            bn_edit_get(b, BN_EK_WALL, j, f, &vb);
            if (va != vb) { snprintf(msg, msglen, "wall %d field %s: %d vs %d", (int)i, bn_edit_field_name(BN_EK_WALL, f), (int)va, (int)vb); return 0; }
        }
        if ((p->nextwall >= 0) != (b->walls[j].nextwall >= 0)) { snprintf(msg, msglen, "wall %d: portal differs", (int)i); return 0; }
        const int32_t sa = sector_of_wall(a, i), sb = sector_of_wall(b, j);
        for (int32_t f = 0; f < BN_EF_S_COUNT; ++f) {
            int32_t va, vb;
            bn_edit_get(a, BN_EK_SECTOR, sa, f, &va);
            bn_edit_get(b, BN_EK_SECTOR, sb, f, &vb);
            if (va != vb) { snprintf(msg, msglen, "sector %d field %s: %d vs %d", (int)sa, bn_edit_field_name(BN_EK_SECTOR, f), (int)va, (int)vb); return 0; }
        }
    }
    static uint8_t taken[BN_MAXSPRITES];
    memset(taken, 0, sizeof taken);
    for (int32_t i = 0; i < a->sprite_hiwater; ++i) {
        if (!bn_sprite_is_used(a, i)) continue;
        int32_t found = -1;
        for (int32_t j = 0; j < b->sprite_hiwater && found < 0; ++j) {
            if (!bn_sprite_is_used(b, j) || taken[j]) continue;
            int eq = 1;
            for (int32_t f = 0; f < BN_EF_P_COUNT && eq; ++f) {
                int32_t va, vb;
                bn_edit_get(a, BN_EK_SPRITE, i, f, &va);
                bn_edit_get(b, BN_EK_SPRITE, j, f, &vb);
                eq = va == vb;
            }
            if (eq) found = j;
        }
        if (found < 0) {
            snprintf(msg, msglen, "sprite %d (tile %d at %d,%d) missing", (int)i, (int)a->sprites[i].picnum, (int)a->sprites[i].x, (int)a->sprites[i].y);
            return 0;
        }
        taken[found] = 1;
    }
    if (a->start.x != b->start.x || a->start.y != b->start.y || a->start.z != b->start.z || a->start.ang != b->start.ang) {
        snprintf(msg, msglen, "start differs");
        return 0;
    }
    return 1;
}
