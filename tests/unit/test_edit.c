/*
 * test_edit.c — ядро редактора (M7): операции с секторами и точками сохраняют инварианты,
 * отказ оставляет мир как был, отмена и повтор, поля; приёмка ядра — «вертикальный срез»
 * собирается заново только операциями редактора (контуры, внутренние секторы, колонна,
 * свойства, спрайты), совпадает с оригиналом и проходится ботом.
 */
#include "bn_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "editor/bn_edit.h"
#include "sim/bn_walk.h"
#include "world/bn_geom.h"
#include "world/bn_map_validate.h"
#include "world/bn_testmaps.h"
#include "world/bn_portal.h"

static bn_world *g_w;

static int32_t errors(void)
{
    static bn_val_report r;
    return bn_map_validate(g_w, &r);
}

static int32_t links(void)
{
    int32_t n = 0;
    for (int32_t i = 0; i < g_w->numwalls; ++i) n += g_w->walls[i].nextwall >= 0;
    return n;
}

static uint64_t whash(void) { return bn_world_hash(BN_HASH_INIT, g_w); }

static int add_rect(bn_edit *ed, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1)
{
    const bn_point p[4] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } };
    return bn_edit_add_sector(ed, p, 4, NULL);
}

static void test_basic(void)
{
    bn_world_clear(g_w);
    bn_edit *ed = bn_edit_create(g_w);
    BN_CHECK(add_rect(ed, 0, 0, 1024, 1024) == 0);
    BN_CHECK(g_w->numsectors == 1 && g_w->numwalls == 4 && errors() == 0);
    BN_CHECK_EQ_I64(g_w->sectors[0].ceiling.z, BN_EDIT_DEFAULT_CEILZ);
    /* соседняя комната: общее ребро становится порталом */
    BN_CHECK(add_rect(ed, 1024, 0, 2048, 1024) == 0);
    BN_CHECK(g_w->numsectors == 2 && links() == 2 && errors() == 0);
    /* пристройка к части стены: сначала без портала, после вставки точек — портал */
    BN_CHECK(add_rect(ed, 256, 1024, 768, 1536) == 0);
    BN_CHECK_EQ_I64(links(), 2);
    const int32_t wall = g_w->sectors[0].wallptr + 2;                  /* нижняя стена комнаты 0: (1024,1024)→(0,1024) */
    BN_CHECK(g_w->walls[wall].x == 1024 && g_w->walls[wall].y == 1024);
    BN_CHECK(bn_edit_insert_point(ed, wall, 768, 1024) == 0);
    int32_t w2[4];
    BN_CHECK(bn_edit_walls_at(g_w, 768, 1024, w2, 4) == 2);
    const int32_t wall2 = w2[0];
    BN_CHECK(bn_edit_insert_point(ed, wall2, 256, 1024) == 0 || bn_edit_insert_point(ed, w2[1], 256, 1024) == 0);
    printf("annex: links %d, walls %d, errors %d\n", (int)links(), (int)g_w->numwalls, (int)errors());
    BN_CHECK_EQ_I64(links(), 4);
    BN_CHECK(errors() == 0);
    /* внутренний сектор: у комнаты появляется остров-портал */
    const int32_t walls_before = g_w->numwalls;
    int32_t inner = -1;
    const bn_point sq[4] = { { 384, 384 }, { 640, 384 }, { 640, 640 }, { 384, 640 } };
    BN_CHECK(bn_edit_add_sector(ed, sq, 4, &inner) == 0);
    BN_CHECK_EQ_I64(g_w->numwalls, walls_before + 8);
    BN_CHECK_EQ_I64(links(), 12);
    BN_CHECK(inner == g_w->numsectors - 1 && bn_edit_sector_at(g_w, 500, 500) == inner);
    BN_CHECK(errors() == 0);
    /* отмена и повтор */
    const uint64_t h = whash();
    BN_CHECK(bn_edit_undo(ed) == 0);
    BN_CHECK_EQ_I64(g_w->numwalls, walls_before);
    BN_CHECK(bn_edit_redo(ed) == 0);
    BN_CHECK_EQ_U64(whash(), h);
    /* отказы: мир не меняется */
    const bn_point bow[4] = { { 3000, 0 }, { 3500, 500 }, { 3500, 0 }, { 3000, 500 } };
    BN_CHECK(bn_edit_add_sector(ed, bow, 4, NULL) != 0 && strstr(bn_edit_error(ed), "crosses itself"));
    BN_CHECK(add_rect(ed, 900, 200, 1200, 400) != 0);                  /* через стену */
    const bn_point span[4] = { { 100, 100 }, { 1500, 100 }, { 1500, 300 }, { 100, 300 } };
    BN_CHECK(bn_edit_add_sector(ed, span, 4, NULL) != 0);
    BN_CHECK(bn_edit_move_point(ed, 1024, 0, 1500, 1500) != 0);         /* стены пересеклись бы */
    BN_CHECK_EQ_U64(whash(), h);
    printf("refusal message: %s\n", bn_edit_error(ed));
    bn_edit_destroy(ed);
}

static void test_split_join_points(void)
{
    bn_world_clear(g_w);
    bn_edit *ed = bn_edit_create(g_w);
    BN_CHECK(add_rect(ed, 0, 0, 1024, 1024) == 0);
    BN_CHECK(add_rect(ed, 1024, 0, 2048, 1024) == 0);
    int32_t spr = -1;
    BN_CHECK(bn_edit_add_sprite(ed, 1900, 900, 14, &spr) == 0);
    BN_CHECK_EQ_I64(g_w->sprites[spr].sectnum, 1);
    BN_CHECK(bn_edit_set(ed, BN_EK_SECTOR, 1, BN_EF_S_LOTAG, 20) == 0);
    /* разбить вторую комнату диагональю, потом ломаной — и соединить обратно */
    const bn_point diag[2] = { { 1024, 0 }, { 2048, 1024 } };
    BN_CHECK(bn_edit_split_sector(ed, 1, diag, 2) == 0);
    BN_CHECK(g_w->numsectors == 3 && errors() == 0);
    BN_CHECK_EQ_I64(g_w->sprites[spr].sectnum, bn_edit_sector_at(g_w, 1900, 900));
    BN_CHECK(g_w->sectors[1].lotag == 20 && g_w->sectors[2].lotag == 20);   /* свойства копируются */
    BN_CHECK(bn_edit_join_sectors(ed, 1, 2) == 0);
    BN_CHECK(g_w->numsectors == 2 && g_w->sectors[1].wallnum == 4 && links() == 2 && errors() == 0);
    BN_CHECK_EQ_I64(g_w->sprites[spr].sectnum, 1);
    const bn_point bent[3] = { { 1024, 0 }, { 1400, 600 }, { 2048, 1024 } };
    BN_CHECK(bn_edit_split_sector(ed, 1, bent, 3) == 0);
    BN_CHECK(g_w->numsectors == 3 && errors() == 0 && links() == 6);
    const bn_point outside[2] = { { 0, 0 }, { 1024, 1024 } };              /* диагональ чужого сектора */
    BN_CHECK(bn_edit_split_sector(ed, 1, outside, 2) != 0);
    /* перетащить общую точку: обе стороны портала едут вместе */
    BN_CHECK(bn_edit_move_point(ed, 1024, 1024, 1100, 1100) == 0);
    int32_t at[4];
    BN_CHECK(bn_edit_walls_at(g_w, 1100, 1100, at, 4) >= 2);
    BN_CHECK(errors() == 0 && links() == 6);
    /* вставить и удалить точку на портале */
    int32_t wl = -1;
    for (int32_t i = 0; i < g_w->numwalls && wl < 0; ++i)
        if (g_w->walls[i].x == 1024 && g_w->walls[i].y == 0 && g_w->walls[i].nextwall >= 0) wl = i;
    BN_CHECK(wl >= 0);
    const int32_t nw = g_w->numwalls;
    BN_CHECK(bn_edit_insert_point(ed, wl, 1062, 550) == 0);
    BN_CHECK(g_w->numwalls == nw + 2 && errors() == 0 && links() == 8);
    BN_CHECK(bn_edit_delete_point(ed, 1062, 550) == 0);
    BN_CHECK(g_w->numwalls == nw && errors() == 0 && links() == 6);
    /* удалить сектор: порталы к нему становятся стенами, спрайты в нём — удаляются */
    const int32_t used = g_w->sprites_used;
    BN_CHECK(bn_edit_delete_sector(ed, bn_edit_sector_at(g_w, 1900, 900)) == 0);
    BN_CHECK(g_w->sprites_used == used - 1 && errors() == 0);
    /* поля и диапазоны */
    BN_CHECK(bn_edit_set(ed, BN_EK_SECTOR, 0, BN_EF_S_FLOORZ, 2048) == 0);
    BN_CHECK_EQ_I64(g_w->sectors[0].floor.z, 2048);
    BN_CHECK(bn_edit_set(ed, BN_EK_WALL, 0, BN_EF_W_SHADE, 200) != 0);
    BN_CHECK(bn_edit_set(ed, BN_EK_WALL, 0, BN_EF_W_SHADE, -20) == 0);
    int32_t v = 0;
    BN_CHECK(bn_edit_get(g_w, BN_EK_WALL, 0, BN_EF_W_SHADE, &v) == 0 && v == -20);
    /* группа — один шаг отмены */
    const int32_t steps = bn_edit_undo_count(ed);
    bn_edit_group_begin(ed);
    BN_CHECK(bn_edit_set(ed, BN_EK_SECTOR, 0, BN_EF_S_CEILSHADE, 5) == 0);
    BN_CHECK(bn_edit_set(ed, BN_EK_SECTOR, 0, BN_EF_S_FLOORSHADE, 6) == 0);
    bn_edit_group_end(ed);
    BN_CHECK_EQ_I64(bn_edit_undo_count(ed), steps + 1);
    BN_CHECK(bn_edit_undo(ed) == 0);
    BN_CHECK(g_w->sectors[0].ceiling.shade == 0 && g_w->sectors[0].floor.shade == 0);
    bn_edit_destroy(ed);
}

/* ---- срез заново: только операциями редактора ---- */

typedef struct { bn_world *w; int32_t sect; int64_t area; } sref;

static int64_t loop_area(const bn_world *w, int32_t first)
{
    int64_t a = 0;
    int32_t i = first;
    do {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        a += (int64_t)p->x * q->y - (int64_t)q->x * p->y;
        i = p->point2;
    } while (i != first);
    return a;
}

static int cmp_area_desc(const void *a, const void *b)
{
    const sref *x = (const sref *)a, *y = (const sref *)b;
    return x->area < y->area ? 1 : x->area > y->area ? -1 : x->sect - y->sect;
}

/* Контуры сектора: первые стены. Возвращает число контуров; outer — с наибольшей площадью. */
static int32_t loops_of(const bn_world *w, int32_t s, int32_t *first, int32_t max, int32_t *outer)
{
    static uint8_t vis[BN_MAXWALLS];
    const int32_t a = w->sectors[s].wallptr, b = a + w->sectors[s].wallnum;
    for (int32_t i = a; i < b; ++i) vis[i] = 0;
    int32_t n = 0;
    for (int32_t i = a; i < b; ++i) {
        if (vis[i]) continue;
        int32_t j = i;
        do { vis[j] = 1; j = w->walls[j].point2; } while (j != i);
        if (n < max) first[n] = i;
        n++;
    }
    *outer = 0;
    for (int32_t k = 1; k < n && k < max; ++k) {
        int64_t ak = loop_area(w, first[k]), ao = loop_area(w, first[*outer]);
        if ((ak < 0 ? -ak : ak) > (ao < 0 ? -ao : ao)) *outer = k;
    }
    return n;
}

static int32_t loop_points(const bn_world *w, int32_t first, bn_point *p, int32_t max)
{
    int32_t n = 0, i = first;
    do { if (n < max) { p[n].x = w->walls[i].x; p[n].y = w->walls[i].y; } n++; i = w->walls[i].point2; } while (i != first);
    return n;
}

/* Стена мира с началом a и концом b. */
static int32_t find_wall(const bn_world *w, bn_coord ax, bn_coord ay, bn_coord bx, bn_coord by)
{
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        if (p->x == ax && p->y == ay && q->x == bx && q->y == by) return i;
    }
    return -1;
}

static int rebuild_slice(bn_edit *ed, const bn_world *ref)
{
    static sref order[BN_MAXSECTORS];
    static bn_point pts[4096];
    int32_t firsts[64], outer;
    for (int32_t s = 0; s < ref->numsectors; ++s) {
        loops_of(ref, s, firsts, 64, &outer);
        order[s].sect = s;
        order[s].area = loop_area(ref, firsts[outer]);
    }
    qsort(order, (size_t)ref->numsectors, sizeof *order, cmp_area_desc);
    /* 1. контуры: от больших к меньшим (внешний раньше внутреннего) */
    static int32_t newof[BN_MAXSECTORS];
    for (int32_t k = 0; k < ref->numsectors; ++k) {
        const int32_t s = order[k].sect;
        loops_of(ref, s, firsts, 64, &outer);
        const int32_t n = loop_points(ref, firsts[outer], pts, 4096);
        if (bn_edit_add_sector(ed, pts, n, &newof[s])) { printf("  sector %d: %s\n", (int)s, bn_edit_error(ed)); return -1; }
    }
    /* 2. колонны: острова без своего сектора — внутренний сектор и его удаление */
    for (int32_t s = 0; s < ref->numsectors; ++s) {
        const int32_t nl = loops_of(ref, s, firsts, 64, &outer);
        for (int32_t k = 0; k < nl; ++k) {
            if (k == outer || ref->walls[firsts[k]].nextwall >= 0) continue;
            const int32_t n = loop_points(ref, firsts[k], pts, 4096);
            int32_t tmp = -1;
            if (bn_edit_add_sector(ed, pts, n, &tmp) || bn_edit_delete_sector(ed, tmp)) { printf("  pillar: %s\n", bn_edit_error(ed)); return -1; }
        }
    }
    /* 3. свойства секторов — по точке внутри; стены — по рёбрам */
    for (int32_t s = 0; s < ref->numsectors; ++s) {
        loops_of(ref, s, firsts, 64, &outer);
        /* точка внутри: середина первой стены, чуть внутрь (внешний контур по часовой) */
        const bn_wall *a = &ref->walls[firsts[outer]], *b = &ref->walls[a->point2];
        const int64_t dx = (int64_t)b->x - a->x, dy = (int64_t)b->y - a->y, len = bn_isqrt64((uint64_t)(dx * dx + dy * dy)) + 1;
        const bn_coord px = (bn_coord)(((int64_t)a->x + b->x) / 2 - dy * 4 / len), py = (bn_coord)(((int64_t)a->y + b->y) / 2 + dx * 4 / len);
        int32_t ns = -1;
        for (int32_t t = 0; t < g_w->numsectors && ns < 0; ++t) if (bn_inside(g_w, px, py, t) && bn_inside(ref, px, py, s)) ns = t;
        if (ns < 0) { printf("  sector %d: no probe point\n", (int)s); return -1; }
        for (int32_t f = 0; f < BN_EF_S_COUNT; ++f) {
            int32_t v;
            bn_edit_get(ref, BN_EK_SECTOR, s, f, &v);
            if (bn_edit_set(ed, BN_EK_SECTOR, ns, f, v)) { printf("  sector field %s: %s\n", bn_edit_field_name(BN_EK_SECTOR, f), bn_edit_error(ed)); return -1; }
        }
    }
    for (int32_t i = 0; i < ref->numwalls; ++i) {
        const bn_wall *a = &ref->walls[i], *b = &ref->walls[a->point2];
        const int32_t nw = find_wall(g_w, a->x, a->y, b->x, b->y);
        if (nw < 0) { printf("  wall %d missing\n", (int)i); return -1; }
        for (int32_t f = 0; f < BN_EF_W_COUNT; ++f) {
            int32_t v;
            bn_edit_get(ref, BN_EK_WALL, i, f, &v);
            if (bn_edit_set(ed, BN_EK_WALL, nw, f, v)) { printf("  wall field: %s\n", bn_edit_error(ed)); return -1; }
        }
    }
    /* 4. спрайты и старт */
    for (int32_t i = 0; i < ref->sprite_hiwater; ++i) {
        if (!bn_sprite_is_used(ref, i)) continue;
        int32_t ni = -1;
        if (bn_edit_add_sprite(ed, ref->sprites[i].x, ref->sprites[i].y, ref->sprites[i].picnum, &ni)) { printf("  sprite %d: %s\n", (int)i, bn_edit_error(ed)); return -1; }
        for (int32_t f = 0; f < BN_EF_P_COUNT; ++f) {
            int32_t v;
            bn_edit_get(ref, BN_EK_SPRITE, i, f, &v);
            if (bn_edit_set(ed, BN_EK_SPRITE, ni, f, v)) { printf("  sprite field %s: %s\n", bn_edit_field_name(BN_EK_SPRITE, f), bn_edit_error(ed)); return -1; }
        }
    }
    for (int32_t f = 0; f < BN_EF_T_COUNT; ++f) {
        int32_t v;
        bn_edit_get(ref, BN_EK_START, 0, f, &v);
        if (bn_edit_set(ed, BN_EK_START, 0, f, v)) { printf("  start: %s\n", bn_edit_error(ed)); return -1; }
    }
    (void)newof;
    return 0;
}

/* Совпадение карт без учёта порядка: рёбра стен со свойствами и порталами, секторы — по
 * свойствам у каждой стены, спрайты — по полям. */
static int same_map(const bn_world *a, const bn_world *b)
{
    if (a->numsectors != b->numsectors || a->numwalls != b->numwalls || a->sprites_used != b->sprites_used) {
        printf("  counts: sectors %d/%d walls %d/%d sprites %d/%d\n", (int)a->numsectors, (int)b->numsectors,
               (int)a->numwalls, (int)b->numwalls, (int)a->sprites_used, (int)b->sprites_used);
        return 0;
    }
    static int32_t sa[BN_MAXWALLS];
    for (int32_t s = 0; s < a->numsectors; ++s)
        for (int32_t i = a->sectors[s].wallptr; i < a->sectors[s].wallptr + a->sectors[s].wallnum; ++i) sa[i] = s;
    for (int32_t i = 0; i < a->numwalls; ++i) {
        const bn_wall *p = &a->walls[i], *q = &a->walls[p->point2];
        const int32_t j = find_wall(b, p->x, p->y, q->x, q->y);
        if (j < 0) { printf("  wall %d (%d,%d) missing\n", (int)i, (int)p->x, (int)p->y); return 0; }
        for (int32_t f = 0; f < BN_EF_W_COUNT; ++f) {
            int32_t va, vb;
            bn_edit_get(a, BN_EK_WALL, i, f, &va);
            bn_edit_get(b, BN_EK_WALL, j, f, &vb);
            if (va != vb) { printf("  wall %d field %s: %d vs %d\n", (int)i, bn_edit_field_name(BN_EK_WALL, f), (int)va, (int)vb); return 0; }
        }
        if ((p->nextwall >= 0) != (b->walls[j].nextwall >= 0)) { printf("  wall %d portal differs\n", (int)i); return 0; }
        int32_t sb = 0;
        while (!(j >= b->sectors[sb].wallptr && j < b->sectors[sb].wallptr + b->sectors[sb].wallnum)) ++sb;
        for (int32_t f = 0; f < BN_EF_S_COUNT; ++f) {
            int32_t va, vb;
            bn_edit_get(a, BN_EK_SECTOR, sa[i], f, &va);
            bn_edit_get(b, BN_EK_SECTOR, sb, f, &vb);
            if (va != vb) { printf("  sector %d field %s: %d vs %d\n", (int)sa[i], bn_edit_field_name(BN_EK_SECTOR, f), (int)va, (int)vb); return 0; }
        }
    }
    for (int32_t i = 0; i < a->sprite_hiwater; ++i) {
        if (!bn_sprite_is_used(a, i)) continue;
        int found = 0;
        for (int32_t j = 0; j < b->sprite_hiwater && !found; ++j) {
            if (!bn_sprite_is_used(b, j)) continue;
            int eq = 1;
            for (int32_t f = 0; f < BN_EF_P_COUNT && eq; ++f) {
                int32_t va, vb;
                bn_edit_get(a, BN_EK_SPRITE, i, f, &va);
                bn_edit_get(b, BN_EK_SPRITE, j, f, &vb);
                eq = va == vb;
            }
            found = eq;
        }
        if (!found) { printf("  sprite %d (tile %d at %d,%d) missing\n", (int)i, (int)a->sprites[i].picnum, (int)a->sprites[i].x, (int)a->sprites[i].y); return 0; }
    }
    return a->start.x == b->start.x && a->start.y == b->start.y && a->start.z == b->start.z && a->start.ang == b->start.ang;
}

static bn_sim_state g_sim;

static void test_rebuild_slice(void)
{
    bn_world *ref = bn_world_create();
    BN_CHECK(ref && bn_testmap_build(ref, BN_TESTMAP_SLICE, 0) == 0);
    bn_world_clear(g_w);
    bn_edit *ed = bn_edit_create(g_w);
    const int rc = rebuild_slice(ed, ref);
    BN_CHECK(rc == 0);
    printf("slice rebuilt by editor operations: %d sectors, %d walls, %d sprites, %d undo steps, errors %d\n",
           (int)g_w->numsectors, (int)g_w->numwalls, (int)g_w->sprites_used, (int)bn_edit_undo_count(ed), (int)errors());
    BN_CHECK(errors() == 0);
    char msg[160];
    BN_CHECK(bn_edit_check(g_w, msg, sizeof msg) == 0);
    BN_CHECK(same_map(ref, g_w));
    /* пересобранный уровень проходится ботом */
    bn_walk_result res;
    memset(&res, 0, sizeof res);
    bn_walkthrough_run(&g_sim, g_w, 5, 60u * 60u * 6u, NULL, NULL, &res);
    printf("walkthrough on the rebuilt slice: %s in %u ticks, kills %d/%d\n", res.level_done ? "LEVEL DONE" : "NOT DONE",
           res.ticks, (int)res.kills, (int)res.kills_total);
    BN_CHECK(res.level_done && !res.dead);
    bn_edit_destroy(ed);
    bn_world_destroy(ref);
}

/* M8 (ADR-0009): порталы переживают правку геометрии — записи и ссылки переезжают на новые
 * индексы; сдвиг края портала отклоняется; удаление одной стороны разрывает пару. */
static int32_t portal_refs(void)
{
    int32_t n = 0;
    for (int32_t i = 0; i < g_w->numwalls; ++i) n += g_w->walls[i].portal >= 0;
    for (int32_t s = 0; s < g_w->numsectors; ++s) n += (g_w->sectors[s].floor.portal >= 0) + (g_w->sectors[s].ceiling.portal >= 0);
    return n;
}

static int32_t wall_of(int32_t sector, bn_coord ax, bn_coord ay, bn_coord bx, bn_coord by)
{
    const bn_sector *sec = &g_w->sectors[sector];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *a = &g_w->walls[i], *b = &g_w->walls[a->point2];
        if (a->x == ax && a->y == ay && b->x == bx && b->y == by) return i;
    }
    return -1;
}

static void test_portals(void)
{
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_PORTALS, 0) == 0);
    bn_edit *ed = bn_edit_create(g_w);
    const uint64_t h0 = whash();
    BN_CHECK(g_w->numportals == 10 && portal_refs() == 10 && errors() == 0);

    /* проход D (до порталов в порядке секторов) делится пополам: индексы стен и секторов
     * после него сдвигаются, порталы — вместе с ними */
    const int32_t d = bn_updatesector_z(g_w, -256, 2560, -100, -1);
    BN_CHECK(bn_edit_insert_point(ed, wall_of(d, -512, 2304, 0, 2304), -256, 2304) == 0);
    const int32_t d2 = bn_updatesector_z(g_w, -256, 2560, -100, -1);
    BN_CHECK(bn_edit_insert_point(ed, wall_of(d2, 0, 2816, -512, 2816), -256, 2816) == 0);
    const bn_point cut[2] = { { -256, 2304 }, { -256, 2816 } };
    BN_CHECK(bn_edit_split_sector(ed, bn_updatesector_z(g_w, -256, 2560, -100, -1), cut, 2) == 0);
    printf("portals map, D split: %d sectors, %d walls, %d portal records, %d references, %d error(s) (%s)\n",
           (int)g_w->numsectors, (int)g_w->numwalls, (int)g_w->numportals, (int)portal_refs(), (int)errors(), bn_edit_error(ed));
    BN_CHECK(g_w->numsectors == 26 && g_w->numportals == 10 && portal_refs() == 10 && errors() == 0);
    /* и всё работает: бот проходит экскурсию по исправленной карте */
    int32_t n = 0;
    const bn_walk_step *route = bn_walk_route_portals(&n);
    bn_walk_result res;
    bn_world *copy = bn_world_create();
    BN_CHECK(copy && bn_world_copy(copy, g_w) == 0);
    bn_walkthrough_route(&g_sim, copy, route, n, 8, 60u * 60u * 6u, NULL, NULL, &res, NULL, NULL);
    printf("tour on the edited portals map: %s in %u ticks\n", res.route_done ? "ROUTE DONE" : "NOT DONE", res.ticks);
    BN_CHECK(res.route_done && !res.failed);
    bn_world_destroy(copy);

    /* край портала двигать нельзя: шов перестал бы быть точным */
    const uint64_t h1 = whash();
    BN_CHECK(bn_edit_move_point(ed, -2816, 1792, -2830, 1792) != 0);
    printf("move a portal edge: refused (%s)\n", bn_edit_error(ed));
    BN_CHECK_EQ_U64(whash(), h1);

    /* удалить тамбур V — будка становится обычной колонной, пара порталов разорвана */
    BN_CHECK(bn_edit_delete_sector(ed, bn_updatesector_z(g_w, -14336, -1280, -100, -1)) == 0);
    const int32_t h = bn_updatesector_z(g_w, -2560, 3840, -100, -1);
    const int32_t wa = wall_of(h, -2304, 1792, -2816, 1792) >= 0 ? wall_of(h, -2304, 1792, -2816, 1792) : wall_of(h, -2816, 1792, -2304, 1792);
    printf("delete the vestibule: %d portal records, %d references, booth face portal %d, %d error(s)\n", (int)g_w->numportals,
           (int)portal_refs(), wa >= 0 ? (int)g_w->walls[wa].portal : -9, (int)errors());
    BN_CHECK(g_w->numportals == 8 && portal_refs() == 8 && errors() == 0 && wa >= 0 && g_w->walls[wa].portal == -1);

    /* отмена до исходной карты */
    while (bn_edit_undo(ed) == 0) {}
    BN_CHECK_EQ_U64(whash(), h0);
    BN_CHECK(g_w->numportals == 10 && portal_refs() == 10);
    bn_edit_destroy(ed);
}

int main(void)
{
    g_w = bn_world_create();
    BN_CHECK(g_w != NULL);
    if (!g_w) BN_TEST_MAIN_END();
    BN_RUN(test_basic);
    BN_RUN(test_split_join_points);
    BN_RUN(test_rebuild_slice);
    BN_RUN(test_portals);
    bn_world_destroy(g_w);
    BN_TEST_MAIN_END();
}
