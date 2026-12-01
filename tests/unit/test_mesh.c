/*
 * test_mesh.c — геометрия GPU-бэкенда M9 (ADR-0010): триангуляция контуров с островами,
 * сетки секторов всех тестовых карт, таблица плоскостей, части стен, перестройка изменённых
 * секторов. Проверки точные (всё целое): сумма площадей треугольников равна площади сектора,
 * все треугольники положительные и лежат внутри. Хэш сеток — эталон native = wasm.
 */
#include "bn_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bn_angle.h"
#include "core/bn_hash.h"
#include "core/bn_rng.h"
#include "render/mesh/bn_mesh.h"
#include "world/bn_geom.h"
#include "world/bn_testmaps.h"

#define BN_MESH_FNV UINT64_C(0x57b55bef56338391)

static int64_t area2(const bn_point *p, int32_t a, int32_t b)
{
    int64_t s = 0;
    for (int32_t i = a; i < b; ++i) {
        const bn_point *q = &p[i + 1 < b ? i + 1 : a];
        s += (int64_t)p[i].x * q->y - (int64_t)q->x * p[i].y;
    }
    return s;
}

static int64_t tri_area2(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t cx, int64_t cy)
{
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

/* Точка (px, py) (координаты ×3) внутри многоугольника (чёт-нечет по всем контурам). */
static int inside3(const bn_point *p, int32_t npts, const int32_t *ls, int32_t nl, int64_t px, int64_t py)
{
    int in = 0;
    for (int32_t k = 0; k < nl; ++k) {
        const int32_t a = ls[k], b = k + 1 < nl ? ls[k + 1] : npts;
        for (int32_t i = a; i < b; ++i) {
            const int64_t ax = 3 * (int64_t)p[i].x, ay = 3 * (int64_t)p[i].y;
            const int32_t j = i + 1 < b ? i + 1 : a;
            const int64_t bx = 3 * (int64_t)p[j].x, by = 3 * (int64_t)p[j].y;
            if ((ay > py) == (by > py)) continue;
            /* px левее точки пересечения ребра с горизонталью py */
            const int64_t lhs = (px - ax) * (by - ay), rhs = (py - ay) * (bx - ax);
            if (by > ay ? lhs < rhs : lhs > rhs) in ^= 1;
        }
    }
    return in;
}

/* Проверить триангуляцию: площади, ориентация, центры внутри. 0 — всё верно. */
static int check(const char *what, const bn_point *p, int32_t npts, const int32_t *ls, int32_t nl, const int32_t *tri,
                 int32_t nt, int exact_count)
{
    int64_t want = 0, big = 0;
    int32_t outer = 0, holes = 0;
    for (int32_t k = 0; k < nl; ++k) {
        int64_t a = area2(p, ls[k], k + 1 < nl ? ls[k + 1] : npts);
        if (a < 0) a = -a;
        if (a > big) { big = a; outer = k; }
    }
    for (int32_t k = 0; k < nl; ++k) {
        int64_t a = area2(p, ls[k], k + 1 < nl ? ls[k + 1] : npts);
        if (a < 0) a = -a;
        if (k == outer) want += a;
        else { want -= a; holes++; }
    }
    int64_t got = 0;
    int32_t bad = 0;
    for (int32_t t = 0; t < nt; ++t) {
        const bn_point *a = &p[tri[3 * t]], *b = &p[tri[3 * t + 1]], *c = &p[tri[3 * t + 2]];
        const int64_t ar = tri_area2(a->x, a->y, b->x, b->y, c->x, c->y);
        if (ar <= 0) bad++;
        got += ar;
        if (!inside3(p, npts, ls, nl, (int64_t)a->x + b->x + c->x, (int64_t)a->y + b->y + c->y)) bad++;
    }
    const int32_t want_n = npts + 2 * holes - 2;
    if (got != want || bad || nt < 0 || (exact_count && nt != want_n)) {
        printf("  %s: %d triangles (want %d), area %lld (want %lld), bad %d\n", what, (int)nt, (int)want_n, (long long)got,
               (long long)want, (int)bad);
        return 1;
    }
    return 0;
}

static int32_t g_tri[3 * 8192];

static int run(const char *what, const bn_point *p, int32_t npts, const int32_t *ls, int32_t nl, int exact)
{
    const int32_t nt = bn_triangulate(p, npts, ls, nl, g_tri, 8192);
    if (nt < 0) { printf("  %s: triangulation failed\n", what); return 1; }
    return check(what, p, npts, ls, nl, g_tri, nt, exact);
}

static void test_shapes(void)
{
    /* квадрат, оба направления обхода */
    static const bn_point sq[4] = { { 0, 0 }, { 100, 0 }, { 100, 100 }, { 0, 100 } };
    static const bn_point sqr[4] = { { 0, 0 }, { 0, 100 }, { 100, 100 }, { 100, 0 } };
    const int32_t l1[1] = { 0 };
    BN_CHECK_EQ_I64(run("square", sq, 4, l1, 1, 1), 0);
    BN_CHECK_EQ_I64(run("square reversed", sqr, 4, l1, 1, 1), 0);
    /* буква L и «гребёнка» — много вогнутых вершин */
    static const bn_point el[6] = { { 0, 0 }, { 300, 0 }, { 300, 100 }, { 100, 100 }, { 100, 300 }, { 0, 300 } };
    BN_CHECK_EQ_I64(run("L", el, 6, l1, 1, 1), 0);
    bn_point comb[64];
    int32_t n = 0;
    comb[n].x = 0; comb[n].y = 0; ++n;
    for (int32_t k = 0; k < 15; ++k) {
        comb[n].x = k * 64 + 32; comb[n].y = 0; ++n;
        comb[n].x = k * 64 + 32; comb[n].y = 400; ++n;
        comb[n].x = k * 64 + 64; comb[n].y = 400; ++n;
        comb[n].x = k * 64 + 64; comb[n].y = 0; ++n;
    }
    comb[n].x = 15 * 64 + 32; comb[n].y = 0; ++n;
    comb[n].x = 15 * 64 + 32; comb[n].y = -100; ++n;
    comb[n].x = 0; comb[n].y = -100; ++n;
    BN_CHECK_EQ_I64(run("comb", comb, n, l1, 1, 1), 0);
    /* точки на одной прямой и повтор точки — треугольников меньше, площадь та же */
    static const bn_point col[8] = { { 0, 0 }, { 50, 0 }, { 100, 0 }, { 100, 50 }, { 100, 100 }, { 100, 100 }, { 0, 100 }, { 0, 50 } };
    BN_CHECK_EQ_I64(run("collinear", col, 8, l1, 1, 0), 0);
    /* квадрат с островом и с четырьмя островами (острова — в любом направлении обхода) */
    static const bn_point h1[8] = { { 0, 0 }, { 400, 0 }, { 400, 400 }, { 0, 400 }, { 100, 100 }, { 100, 300 }, { 300, 300 }, { 300, 100 } };
    const int32_t l2[2] = { 0, 4 };
    BN_CHECK_EQ_I64(run("one hole", h1, 8, l2, 2, 1), 0);
    bn_point h4[20] = { { 0, 0 }, { 1000, 0 }, { 1000, 1000 }, { 0, 1000 } };
    int32_t l5[5] = { 0, 4, 8, 12, 16 };
    for (int32_t k = 0; k < 4; ++k) {
        const int32_t x = 100 + (k & 1) * 500, y = 100 + (k >> 1) * 500;
        bn_point *q = &h4[4 + 4 * k];
        q[0].x = x; q[0].y = y; q[1].x = x + 300; q[1].y = y; q[2].x = x + 300; q[2].y = y + 300; q[3].x = x; q[3].y = y + 300;
        if (k & 1) { bn_point t = q[1]; q[1] = q[3]; q[3] = t; }
    }
    BN_CHECK_EQ_I64(run("four holes", h4, 20, l5, 5, 1), 0);
    /* внешний контур не первым */
    bn_point h1b[8];
    memcpy(h1b, h1 + 4, 4 * sizeof(bn_point));
    memcpy(h1b + 4, h1, 4 * sizeof(bn_point));
    BN_CHECK_EQ_I64(run("hole first", h1b, 8, l2, 2, 1), 0);
}

/* Звёздный многоугольник (простой по построению) с островами-квадратами в клетках сетки. */
static void test_random(void)
{
    bn_rng r;
    bn_rng_seed(&r, 0x4D39, 1);
    static bn_point p[512];
    int32_t ls[40];
    int32_t fails = 0, total_tris = 0;
    for (int32_t it = 0; it < 2000; ++it) {
        const int32_t n = 8 + (int32_t)bn_rng_below(&r, 120);
        const int32_t rmin = 2000 + (int32_t)bn_rng_below(&r, 2000), rmax = rmin + (int32_t)bn_rng_below(&r, 6000);
        int32_t np = 0;
        for (int32_t i = 0; i < n; ++i) {
            /* углы — по порядку с дрожанием, промежуток всегда меньше 60° */
            const bn_angle a = (bn_angle)((uint64_t)i * 0x100000000ull / (uint64_t)n) + (bn_angle)(bn_rng_below(&r, 1u << 20) << 4);
            const int64_t rad = rmin + (int64_t)bn_rng_below(&r, (uint32_t)(rmax - rmin + 1));
            p[np].x = (bn_coord)((rad * bn_cos_lerp(a)) >> 30);
            p[np].y = (bn_coord)((rad * bn_sin_lerp(a)) >> 30);
            if (np > 0 && p[np].x == p[np - 1].x && p[np].y == p[np - 1].y) continue;
            ++np;
        }
        ls[0] = 0;
        int32_t nl = 1;
        /* острова: в квадрате ±rmin/2 — сетка 4×4 клеток, в каждой — с вероятностью ½ */
        const int32_t cell = rmin / 4;
        for (int32_t cy = 0; cy < 4; ++cy)
            for (int32_t cx = 0; cx < 4; ++cx) {
                if (bn_rng_below(&r, 2)) continue;
                const int32_t x0 = -rmin / 2 + cx * cell + 8, y0 = -rmin / 2 + cy * cell + 8;
                const int32_t w = 8 + (int32_t)bn_rng_below(&r, (uint32_t)(cell - 24)), h = 8 + (int32_t)bn_rng_below(&r, (uint32_t)(cell - 24));
                ls[nl++] = np;
                p[np].x = x0; p[np].y = y0; p[np + 1].x = x0 + w; p[np + 1].y = y0;
                p[np + 2].x = x0 + w; p[np + 2].y = y0 + h; p[np + 3].x = x0; p[np + 3].y = y0 + h;
                if (bn_rng_below(&r, 2)) { bn_point t = p[np + 1]; p[np + 1] = p[np + 3]; p[np + 3] = t; }
                np += 4;
            }
        char what[48];
        snprintf(what, sizeof what, "random %d", (int)it);
        const int32_t nt = bn_triangulate(p, np, ls, nl, g_tri, 8192);
        if (nt < 0) { printf("  %s: failed\n", what); fails++; continue; }
        total_tris += nt;
        fails += check(what, p, np, ls, nl, g_tri, nt, 0);
    }
    printf("random polygons: 2000, %d triangles, %d bad\n", (int)total_tris, (int)fails);
    BN_CHECK_EQ_I64(fails, 0);
}

/* Площадь сектора (внешний контур минус острова) и треугольники в индексах стен. */
static int check_sector(const bn_world *w, int32_t s, const int32_t *tri, int32_t nt)
{
    const bn_sector *sec = &w->sectors[s];
    static bn_point p[4096];
    static int32_t ls[1024];
    int32_t nl = 0;
    for (int32_t i = 0; i < sec->wallnum && i < 4096; ++i) {
        p[i].x = w->walls[sec->wallptr + i].x;
        p[i].y = w->walls[sec->wallptr + i].y;
        if (i == 0 || w->walls[sec->wallptr + i - 1].point2 != sec->wallptr + i) ls[nl++] = i;
    }
    static int32_t local[3 * 8192];
    for (int32_t i = 0; i < 3 * nt; ++i) local[i] = tri[i] - sec->wallptr;
    char what[48];
    snprintf(what, sizeof what, "sector %d", (int)s);
    return check(what, p, sec->wallnum, ls, nl, local, nt, 1);      /* без T-образных стыков: все точки в деле */
}

static void test_maps(void)
{
    static const struct { bn_testmap_id id; int32_t param; const char *name; } maps[] = {
        { BN_TESTMAP_TESTBED, 0, "testbed" }, { BN_TESTMAP_OVERLAP, 0, "overlap" }, { BN_TESTMAP_GRID, 8, "grid:8" },
        { BN_TESTMAP_SHOWCASE, 0, "showcase" }, { BN_TESTMAP_TRAPS, 0, "traps" }, { BN_TESTMAP_ZOO, 0, "zoo" },
        { BN_TESTMAP_SLICE, 0, "slice" }, { BN_TESTMAP_PORTALS, 0, "portals" },
    };
    bn_world *w = bn_world_create();
    BN_CHECK(w != NULL);
    if (!w) return;
    uint64_t fold = BN_HASH_INIT;
    for (size_t k = 0; k < sizeof maps / sizeof maps[0]; ++k) {
        BN_CHECK(bn_testmap_build(w, maps[k].id, maps[k].param) == 0);
        bn_mapmesh m;
        memset(&m, 0, sizeof m);
        BN_CHECK(bn_mapmesh_build(&m, w) == 0);
        int32_t bad = 0, holes = 0, kinds[5] = { 0, 0, 0, 0, 0 };
        for (int32_t s = 0; s < w->numsectors; ++s) {
            bad += check_sector(w, s, m.tri + 3 * (size_t)m.sec_tri0[s], m.sec_ntri[s]);
            holes += m.sec_cap[s] - (w->sectors[s].wallnum - 2) > 0;
        }
        for (int32_t i = 0; i < m.nparts; ++i) kinds[m.parts[i].kind]++;
        /* плоскости: Z в каждой точке стены — как у физики и SW8 (±1 от округления) */
        int32_t zbad = 0, sloped = 0;
        for (int32_t s = 0; s < w->numsectors; ++s)
            for (int fl = 0; fl < 2; ++fl) {
                bn_plane_eq e;
                bn_plane_eq_of(w, s, fl, &e);
                sloped += e.a_q16 != 0 || e.b_q16 != 0;
                const bn_plane *pl = fl ? &w->sectors[s].floor : &w->sectors[s].ceiling;
                for (int32_t i = w->sectors[s].wallptr; i < w->sectors[s].wallptr + w->sectors[s].wallnum; ++i) {
                    const int32_t d = bn_plane_eq_z(&e, w->walls[i].x, w->walls[i].y) - bn_plane_z_at(w, s, pl, w->walls[i].x, w->walls[i].y);
                    if (d > 1 || d < -1) zbad++;
                }
            }
        const uint64_t h = bn_mapmesh_hash(&m);
        fold = bn_hash_u64(fold, h);
        printf("%-8s: %4d sectors (%d with islands), %5d walls -> %5d triangles, parts full %d upper %d lower %d mask %d window %d; "
               "%d sloped planes, failed %d, bad %d, z off %d, FNV=0x%016llx\n", maps[k].name, (int)w->numsectors, (int)holes,
               (int)w->numwalls, (int)m.ntri_total, (int)kinds[0], (int)kinds[1], (int)kinds[2], (int)kinds[3], (int)kinds[4],
               (int)sloped, (int)m.failed, (int)bad, (int)zbad, (unsigned long long)h);
        BN_CHECK(m.failed == 0 && bad == 0 && zbad == 0);
        bn_mapmesh_free(&m);
    }
    printf("meshes FNV=0x%016llx\n", (unsigned long long)fold);
    BN_CHECK_EQ_U64(fold, BN_MESH_FNV);
    bn_world_destroy(w);
}

/* Сдвинули точку — перестраиваются только секторы с этой точкой; вернули — сетка прежняя. */
static void test_update(void)
{
    bn_world *w = bn_world_create();
    BN_CHECK(w && bn_testmap_build(w, BN_TESTMAP_SLICE, 0) == 0);
    if (!w) return;
    bn_mapmesh m;
    memset(&m, 0, sizeof m);
    BN_CHECK(bn_mapmesh_build(&m, w) == 0);
    const uint64_t h0 = bn_mapmesh_hash(&m);
    BN_CHECK_EQ_I64(bn_mapmesh_update(&m, w), 0);
    /* точка первой стены-портала — общая для двух секторов; сдвигаются все стены, начинающиеся в ней */
    int32_t pw = 0;
    while (pw < w->numwalls && w->walls[pw].nextwall < 0) ++pw;
    BN_CHECK(pw < w->numwalls);
    const bn_coord x = w->walls[pw].x, y = w->walls[pw].y;
    int32_t moved = 0, secs = 0, last = -1;
    for (int32_t i = 0; i < w->numwalls; ++i)
        if (w->walls[i].x == x && w->walls[i].y == y) {
            w->walls[i].x += 8;
            moved++;
            if (bn_wall_sector(w, i) != last) { secs++; last = bn_wall_sector(w, i); }
        }
    const int32_t r1 = bn_mapmesh_update(&m, w);
    for (int32_t i = 0; i < w->numwalls; ++i)
        if (w->walls[i].x == x + 8 && w->walls[i].y == y) w->walls[i].x = x;
    const int32_t r2 = bn_mapmesh_update(&m, w);
    printf("update: moved a point of %d walls in %d sectors -> rebuilt %d, back -> rebuilt %d\n", (int)moved, (int)secs, (int)r1, (int)r2);
    BN_CHECK(secs >= 2 && r1 == secs && r2 == secs && m.failed == 0);
    BN_CHECK_EQ_U64(bn_mapmesh_hash(&m), h0);
    /* другая карта (как после правки в редакторе) — сетка строится заново */
    BN_CHECK(bn_testmap_build(w, BN_TESTMAP_PORTALS, 0) == 0);
    BN_CHECK_EQ_I64(bn_mapmesh_update(&m, w), w->numsectors);
    bn_mapmesh_free(&m);
    bn_world_destroy(w);
}

int main(void)
{
    BN_RUN(test_shapes);
    BN_RUN(test_random);
    BN_RUN(test_maps);
    BN_RUN(test_update);
    BN_TEST_MAIN_END();
}
