/*
 * tri.c — триангуляция контура с островами (M9, ADR-0010), см. bn_mesh.h.
 *
 * Классическая схема (Eberly, «Triangulation by Ear Clipping», 2002; та же идея у earcut):
 *   1. Внешний контур — кольцо узлов с положительной площадью, острова — с отрицательной.
 *   2. Острова по убыванию самой правой точки пришиваются к кольцу мостиком: из точки острова
 *      M к ближайшей вершине кольца P, которую видно из M (отрезок M–P не задевает ни одного
 *      ребра кольца и островов и входит в P и в M изнутри области). Мостик проходится дважды,
 *      поэтому у P и M появляются копии.
 *   3. «Отрезание ушей»: выпуклая вершина b с соседями a, c — ухо, если в треугольнике abc
 *      (включая края) нет других вершин кольца (кроме совпадающих с a, b, c — копий мостиков).
 *      Копии точек и «шипы» убираются без треугольника; точка на ребре между соседями остаётся
 *      и входит в треугольники — у стыка секторов нет T-образных стыков (щелей на GPU).
 * Всё в целых: координаты мира до 2^18, произведения — до 2^37. Порядок перебора задан, поэтому
 * результат одинаков на любой платформе. Код свой (ADR-0001).
 */
#include "bn_mesh.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    int32_t *next, *prev, *pt;
    int64_t *x, *y;
    int32_t  n, cap;
} ring;

/* Рабочие массивы растут и переиспользуются: без malloc в кадре в установившемся режиме. */
static ring     g_r;
typedef struct { int64_t d; int32_t node; } cand;
static cand    *g_cand;      /* узлы-кандидаты для мостика, по расстоянию */
static int32_t  g_order_cap;
static int32_t *g_holes;     /* острова по убыванию самой правой точки */
static int32_t  g_holes_cap;

static int grow_ring(int32_t need)
{
    if (need <= g_r.cap) return 0;
    int32_t cap = g_r.cap ? g_r.cap : 64;
    while (cap < need) cap *= 2;
    int32_t *nx = (int32_t *)realloc(g_r.next, (size_t)cap * sizeof(int32_t));
    if (!nx) return -1;
    g_r.next = nx;
    int32_t *pv = (int32_t *)realloc(g_r.prev, (size_t)cap * sizeof(int32_t));
    if (!pv) return -1;
    g_r.prev = pv;
    int32_t *pt = (int32_t *)realloc(g_r.pt, (size_t)cap * sizeof(int32_t));
    if (!pt) return -1;
    g_r.pt = pt;
    int64_t *x = (int64_t *)realloc(g_r.x, (size_t)cap * sizeof(int64_t));
    if (!x) return -1;
    g_r.x = x;
    int64_t *y = (int64_t *)realloc(g_r.y, (size_t)cap * sizeof(int64_t));
    if (!y) return -1;
    g_r.y = y;
    g_r.cap = cap;
    return 0;
}

static int grow_order(int32_t need)
{
    if (need <= g_order_cap) return 0;
    int32_t cap = g_order_cap ? g_order_cap : 64;
    while (cap < need) cap *= 2;
    cand *c = (cand *)realloc(g_cand, (size_t)cap * sizeof(cand));
    if (!c) return -1;
    g_cand = c;
    g_order_cap = cap;
    return 0;
}

static int64_t orient(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t cx, int64_t cy)
{
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static int sgn(int64_t v) { return (v > 0) - (v < 0); }

#define RX(i) (g_r.x[(i)])
#define RY(i) (g_r.y[(i)])
#define OR3(a, b, c) orient(RX(a), RY(a), RX(b), RY(b), RX(c), RY(c))

static int same_pos(int32_t a, int32_t b) { return RX(a) == RX(b) && RY(a) == RY(b); }

/* Точка (px, py) на отрезке a–b (уже известно, что на одной прямой). */
static int on_seg(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t px, int64_t py)
{
    return px >= (ax < bx ? ax : bx) && px <= (ax > bx ? ax : bx) && py >= (ay < by ? ay : by) && py <= (ay > by ? ay : by);
}

/* Отрезки p1–p2 и q1–q2 пересекаются или касаются. */
static int seg_touch(int64_t p1x, int64_t p1y, int64_t p2x, int64_t p2y, int64_t q1x, int64_t q1y, int64_t q2x, int64_t q2y)
{
    const int o1 = sgn(orient(p1x, p1y, p2x, p2y, q1x, q1y)), o2 = sgn(orient(p1x, p1y, p2x, p2y, q2x, q2y));
    const int o3 = sgn(orient(q1x, q1y, q2x, q2y, p1x, p1y)), o4 = sgn(orient(q1x, q1y, q2x, q2y, p2x, p2y));
    if (o1 * o2 < 0 && o3 * o4 < 0) return 1;
    if (o1 == 0 && on_seg(p1x, p1y, p2x, p2y, q1x, q1y)) return 1;
    if (o2 == 0 && on_seg(p1x, p1y, p2x, p2y, q2x, q2y)) return 1;
    if (o3 == 0 && on_seg(q1x, q1y, q2x, q2y, p1x, p1y)) return 1;
    if (o4 == 0 && on_seg(q1x, q1y, q2x, q2y, p2x, p2y)) return 1;
    return 0;
}

/* Направление из узла v в точку (tx, ty) — внутрь области у вершины v (область слева от рёбер). */
static int locally_inside(int32_t v, int64_t tx, int64_t ty)
{
    const int32_t a = g_r.prev[v], b = g_r.next[v];
    const int64_t l1 = orient(RX(a), RY(a), RX(v), RY(v), tx, ty);    /* слева от a→v */
    const int64_t l2 = orient(RX(v), RY(v), RX(b), RY(b), tx, ty);    /* слева от v→b */
    if (OR3(a, v, b) > 0) return l1 > 0 && l2 > 0;                   /* выпуклая вершина */
    return l1 > 0 || l2 > 0;                                          /* вогнутая */
}

/* Отрезок m–p не задевает ни одного ребра кольца (кроме рёбер с концами в точках m и p) и
 * ни одного ребра островов, ещё не пришитых (их узлы — в кольцах от first_hole_node). */
static int bridge_clear(int32_t m, int32_t p, int32_t nodes_total)
{
    for (int32_t u = 0; u < nodes_total; ++u) {
        const int32_t v = g_r.next[u];
        if (v < 0) continue;
        if (same_pos(u, m) || same_pos(u, p) || same_pos(v, m) || same_pos(v, p)) continue;
        if (seg_touch(RX(m), RY(m), RX(p), RY(p), RX(u), RY(u), RX(v), RY(v))) return 0;
    }
    return 1;
}

static int32_t add_node(int32_t pt, int64_t x, int64_t y)
{
    const int32_t i = g_r.n++;
    g_r.pt[i] = pt;
    g_r.x[i] = x;
    g_r.y[i] = y;
    g_r.next[i] = g_r.prev[i] = -1;
    return i;
}

/* Кольцо из контура: узлы подряд, обход — с площадью нужного знака (sign > 0 — положительной). */
static int32_t make_loop(const bn_point *pts, int32_t a, int32_t b, int64_t area2, int sign)
{
    const int32_t first = g_r.n, n = b - a;
    const int rev = (area2 > 0) != (sign > 0);
    for (int32_t k = 0; k < n; ++k) {
        const int32_t i = rev ? b - 1 - k : a + k;
        add_node(i, pts[i].x, pts[i].y);
    }
    for (int32_t k = 0; k < n; ++k) {
        g_r.next[first + k] = first + (k + 1) % n;
        g_r.prev[first + k] = first + (k + n - 1) % n;
    }
    return first;
}

static int64_t loop_area2(const bn_point *pts, int32_t a, int32_t b)
{
    int64_t s = 0;
    for (int32_t i = a; i < b; ++i) {
        const bn_point *p = &pts[i], *q = &pts[i + 1 < b ? i + 1 : a];
        s += (int64_t)p->x * q->y - (int64_t)q->x * p->y;
    }
    return s;
}

/* Порядок кандидатов: по расстоянию, при равенстве — по номеру узла. Порядок полный, поэтому
 * результат qsort не зависит от реализации (детерминизм native = wasm). */
static int cand_cmp(const void *pa, const void *pb)
{
    const cand *a = (const cand *)pa, *b = (const cand *)pb;
    if (a->d != b->d) return a->d < b->d ? -1 : 1;
    return (a->node > b->node) - (a->node < b->node);
}

/* Пришить остров (кольцо с узлом m — самой правой точкой) к основному кольцу (узел start).
 * main_n — узлов основного кольца и уже пришитых островов (кандидаты — среди них). */
static int bridge_hole(int32_t start, int32_t m, int32_t nodes_total)
{
    /* кандидаты — узлы основного кольца по расстоянию до m */
    int32_t n = 0, v = start;
    do {
        if (grow_order(n + 1)) return -1;
        const int64_t dx = RX(v) - RX(m), dy = RY(v) - RY(m);
        g_cand[n].node = v;
        g_cand[n].d = dx * dx + dy * dy;
        ++n;
        v = g_r.next[v];
    } while (v != start && n <= nodes_total);
    qsort(g_cand, (size_t)n, sizeof(cand), cand_cmp);
    for (int32_t k = 0; k < n; ++k) {
        const int32_t p = g_cand[k].node;
        if (!locally_inside(p, RX(m), RY(m)) || !locally_inside(m, RX(p), RY(p))) continue;
        if (!bridge_clear(m, p, nodes_total)) continue;
        /* p → m → … (остров) … → m' → p' → p.next */
        const int32_t pn = g_r.next[p], mp = g_r.prev[m];
        const int32_t m2 = add_node(g_r.pt[m], RX(m), RY(m)), p2 = add_node(g_r.pt[p], RX(p), RY(p));
        g_r.next[p] = m; g_r.prev[m] = p;
        g_r.next[mp] = m2; g_r.prev[m2] = mp;
        g_r.next[m2] = p2; g_r.prev[p2] = m2;
        g_r.next[p2] = pn; g_r.prev[pn] = p2;
        return 0;
    }
    return -1;
}

static void remove_node(int32_t b)
{
    const int32_t a = g_r.prev[b], c = g_r.next[b];
    g_r.next[a] = c;
    g_r.prev[c] = a;
    g_r.next[b] = g_r.prev[b] = -1;
}

static int64_t min3(int64_t a, int64_t b, int64_t c) { const int64_t m = a < b ? a : b; return m < c ? m : c; }
static int64_t max3(int64_t a, int64_t b, int64_t c) { const int64_t m = a > b ? a : b; return m > c ? m : c; }

/* Ухо a-b-c: внутри треугольника (strict = 0 — и на краях) нет других вершин кольца. Внутрь
 * может попасть только невыпуклая вершина, и только из рамки треугольника. */
static int is_ear(int32_t a, int32_t b, int32_t c, int strict)
{
    const int64_t x0 = min3(RX(a), RX(b), RX(c)), x1 = max3(RX(a), RX(b), RX(c));
    const int64_t y0 = min3(RY(a), RY(b), RY(c)), y1 = max3(RY(a), RY(b), RY(c));
    for (int32_t p = g_r.next[c]; p != a; p = g_r.next[p]) {
        if (RX(p) < x0 || RX(p) > x1 || RY(p) < y0 || RY(p) > y1) continue;
        if (OR3(g_r.prev[p], p, g_r.next[p]) > 0) continue;            /* выпуклая — не внутри */
        if (same_pos(p, a) || same_pos(p, b) || same_pos(p, c)) continue;
        const int64_t o1 = OR3(a, b, p), o2 = OR3(b, c, p), o3 = OR3(c, a, p);
        if (strict ? (o1 > 0 && o2 > 0 && o3 > 0) : (o1 >= 0 && o2 >= 0 && o3 >= 0)) return 0;
    }
    return 1;
}

int32_t bn_triangulate(const bn_point *pts, int32_t npts, const int32_t *loop_start, int32_t nloops,
                       int32_t *tri, int32_t max_tris)
{
    if (npts < 3 || nloops < 1) return 0;
    /* внешний контур — с наибольшей |площадью| */
    int32_t outer = -1;
    int64_t best = 0;
    for (int32_t k = 0; k < nloops; ++k) {
        const int32_t a = loop_start[k], b = k + 1 < nloops ? loop_start[k + 1] : npts;
        if (b - a < 3) continue;
        int64_t ar = loop_area2(pts, a, b);
        if (ar < 0) ar = -ar;
        if (ar > best) { best = ar; outer = k; }
    }
    if (outer < 0) return 0;
    if (grow_ring(npts + 2 * nloops + 4)) return -1;
    if (nloops > g_holes_cap) {
        int32_t *h = (int32_t *)realloc(g_holes, (size_t)nloops * 2 * sizeof(int32_t));
        if (!h) return -1;
        g_holes = h;
        g_holes_cap = nloops;
    }
    g_r.n = 0;
    const int32_t oa = loop_start[outer], ob = outer + 1 < nloops ? loop_start[outer + 1] : npts;
    const int32_t start = make_loop(pts, oa, ob, loop_area2(pts, oa, ob), 1);

    /* острова — кольца с отрицательной площадью; по каждому — его самая правая точка */
    int32_t nh = 0;
    for (int32_t k = 0; k < nloops; ++k) {
        if (k == outer) continue;
        const int32_t a = loop_start[k], b = k + 1 < nloops ? loop_start[k + 1] : npts;
        const int64_t ar = loop_area2(pts, a, b);
        if (b - a < 3 || ar == 0) continue;
        const int32_t first = make_loop(pts, a, b, ar, -1);
        int32_t m = first;
        for (int32_t i = first; i < first + (b - a); ++i)
            if (RX(i) > RX(m) || (RX(i) == RX(m) && RY(i) < RY(m))) m = i;
        g_holes[2 * nh] = m;
        g_holes[2 * nh + 1] = k;
        ++nh;
    }
    /* по убыванию x самой правой точки (как у earcut — мостики короче и не мешают друг другу) */
    for (int32_t i = 1; i < nh; ++i) {
        const int32_t m = g_holes[2 * i], k = g_holes[2 * i + 1];
        int32_t j = i - 1;
        while (j >= 0 && (RX(g_holes[2 * j]) < RX(m) || (RX(g_holes[2 * j]) == RX(m) && g_holes[2 * j + 1] > k))) {
            g_holes[2 * (j + 1)] = g_holes[2 * j];
            g_holes[2 * (j + 1) + 1] = g_holes[2 * j + 1];
            --j;
        }
        g_holes[2 * (j + 1)] = m;
        g_holes[2 * (j + 1) + 1] = k;
    }
    const int32_t loop_nodes = g_r.n;
    for (int32_t i = 0; i < nh; ++i)
        if (bridge_hole(start, g_holes[2 * i], loop_nodes + 2 * i)) return -1;

    /* отрезание ушей */
    int32_t cnt = 0, v = start;
    do { ++cnt; v = g_r.next[v]; } while (v != start);
    int32_t nt = 0, cur = start, stall = 0;
    int mode = 0;          /* 0 — обычный; 1 — края треугольника не мешают; 2 — точки на прямой убираются */
    while (cnt > 3) {
        const int32_t a = g_r.prev[cur], b = cur, c = g_r.next[cur];
        const int64_t o = OR3(a, b, c);
        if (o == 0) {
            /* копия точки или «шип» — убрать без треугольника. Точка на ребре между соседями
             * остаётся: она войдёт в соседние треугольники, и у стыка с соседним сектором не
             * будет T-образного стыка (щели в растеризации GPU). Убирается только в режиме 2. */
            const int between = !same_pos(a, b) && !same_pos(b, c) && on_seg(RX(a), RY(a), RX(c), RY(c), RX(b), RY(b));
            if (!between || mode == 2) {
                remove_node(b);
                --cnt;
                cur = c;
                stall = 0;
                continue;
            }
        } else if (o > 0 && is_ear(a, b, c, mode >= 1)) {
            if (nt >= max_tris) return -1;
            tri[3 * nt] = g_r.pt[a];
            tri[3 * nt + 1] = g_r.pt[b];
            tri[3 * nt + 2] = g_r.pt[c];
            ++nt;
            remove_node(b);
            --cnt;
            cur = g_r.next[c];
            stall = 0;
            mode = 0;
            continue;
        }
        cur = c;
        if (++stall > cnt) {
            if (mode == 2) return -1;                   /* испорченный контур */
            ++mode;
            stall = 0;
        }
    }
    if (cnt == 3) {
        const int32_t a = g_r.prev[cur], b = cur, c = g_r.next[cur];
        if (OR3(a, b, c) > 0) {
            if (nt >= max_tris) return -1;
            tri[3 * nt] = g_r.pt[a];
            tri[3 * nt + 1] = g_r.pt[b];
            tri[3 * nt + 2] = g_r.pt[c];
            ++nt;
        }
    }
    return nt;
}
