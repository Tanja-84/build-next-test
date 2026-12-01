/*
 * testmap_portals.c — карта M8 (ADR-0009): порталы в полу и потолке и стеновые порталы.
 * Генерируется кодом, только свои данные (ADR-0001). Y вниз, север — меньшие y.
 *
 *   Зал H (старт)        x −5120…−512, y 0…5120, пол 0, потолок −16384; проход D (x −512…0) — к зданию.
 *   Здание (TROR)        x 0…5120, y 0…5120, три этажа друг над другом (одни и те же XY):
 *                        этаж 1 G (пол 0), этаж 2 U (пол −16384), этаж 3 T (пол −32768, небо);
 *                        в центре атриум 2048…3072: Ga ↔ Ua ↔ Ta — пол верхнего — портал в
 *                        потолок нижнего. Проход D ведёт из H в G через западную стену.
 *   Пандусы              R (восток, x 5120…5632): G ↔ U; N (север, y −512…0): U ↔ T. Наклон
 *                        heinum ±1024 на 4096 единиц (16384 по Z), площадки по краям.
 *   Будка (TARDIS)       колонна 512×512 в зале H (x −2816…−2304, y 1280…1792): её южная грань —
 *                        портал в тамбур V большого зала L далеко на западе (x −16384…−12288),
 *                        с поворотом. Снаружи будка маленькая, внутри — зал 4096×2048.
 *   Петля «три поворота» J (x −1536…−1024, y −512…0) → коридор на север A1 → угол CA → на
 *                        восток B1 → угол CB → на юг C1; южная стена C1 — портал в восточную
 *                        стену J с поворотом на 90°: три правых поворота — и снова в J.
 *   Бассейн              комната P (x −4096…−1024, y 5120…7168), в ней воздух над водой Pa (пол —
 *                        портал с флагом WATER) и толща воды Pw (lotag 2) под ним, те же XY.
 */
#include "bn_testmaps.h"
#include "bn_map_builder.h"
#include "bn_geom.h"
#include "bn_pics.h"
#include "bn_portal.h"
#include <string.h>

#define FL1   0
#define FL2   (-16384)
#define FL3   (-32768)
#define TOP3  (-49152)

typedef struct { const bn_coord *v; int n; } splits;
static const splits NO = { NULL, 0 };

/* Прямоугольник по часовой (Y вниз) с точками на сторонах; списки — по возрастанию координаты
 * вдоль стороны (top, bottom — X; left, right — Y). first — с какой вершины начать контур
 * (0 — левый верхний, 3 — левый нижний: тогда первая стена — левая сторона снизу вверх). */
static int rect_loop(bn_world *w, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1, splits top, splits right,
                     splits bottom, splits left, int first)
{
    bn_point p[48], q[48];
    int n = 0, corner[4] = { 0, 0, 0, 0 };
    corner[0] = n; p[n].x = x0; p[n].y = y0; ++n;
    for (int i = 0; i < top.n; ++i) { p[n].x = top.v[i]; p[n].y = y0; ++n; }
    corner[1] = n; p[n].x = x1; p[n].y = y0; ++n;
    for (int i = 0; i < right.n; ++i) { p[n].x = x1; p[n].y = right.v[i]; ++n; }
    corner[2] = n; p[n].x = x1; p[n].y = y1; ++n;
    for (int i = bottom.n - 1; i >= 0; --i) { p[n].x = bottom.v[i]; p[n].y = y1; ++n; }
    corner[3] = n; p[n].x = x0; p[n].y = y1; ++n;
    for (int i = left.n - 1; i >= 0; --i) { p[n].x = x0; p[n].y = left.v[i]; ++n; }
    const int s = corner[first & 3];
    for (int i = 0; i < n; ++i) q[i] = p[(s + i) % n];
    return bn_mb_add_loop(w, q, n);
}

static int32_t room(bn_world *w, bn_coord c, bn_coord f, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1,
                    splits top, splits right, splits bottom, splits left)
{
    const int32_t s = bn_mb_begin_sector(w, c, f);
    if (s < 0 || rect_loop(w, x0, y0, x1, y1, top, right, bottom, left, 0)) return -1;
    return s;
}

static int32_t box(bn_world *w, bn_coord c, bn_coord f, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1)
{
    return room(w, c, f, x0, y0, x1, y1, NO, NO, NO, NO);
}

static int32_t wall_at(const bn_world *w, int32_t s, bn_coord ax, bn_coord ay, bn_coord bx, bn_coord by)
{
    const bn_sector *sec = &w->sectors[s];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        if ((p->x == ax && p->y == ay && q->x == bx && q->y == by) || (p->x == bx && p->y == by && q->x == ax && q->y == ay))
            return i;
    }
    return -1;
}

static void sector_look(bn_world *w, int32_t s, int32_t wallpic, int32_t floorpic, int32_t ceilpic)
{
    bn_sector *sec = &w->sectors[s];
    sec->floor.picnum = floorpic;
    sec->ceiling.picnum = ceilpic;
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        w->walls[i].picnum = wallpic;
        w->walls[i].xrepeat = w->walls[i].yrepeat = 8;
    }
}

static int put(bn_world *w, int32_t pic, bn_coord x, bn_coord y, bn_coord z, int32_t hint, uint16_t cstat)
{
    const int32_t s = bn_updatesector_z(w, x, y, z - 256, hint);
    if (s < 0) return -1;
    const int32_t i = bn_sprite_insert(w, s, 0);
    if (i < 0) return -1;
    bn_sprite *sp = &w->sprites[i];
    sp->x = x; sp->y = y; sp->z = z;
    sp->picnum = pic;
    sp->cstat = cstat;
    sp->xrepeat = sp->yrepeat = 32;
    sp->clipdist = 16;
    return 0;
}

static int link_all(bn_world *w)
{
    int32_t amb = 0;
    return bn_mb_link_portals(w, &amb) < 0 ? -1 : 0;
}

int bn_testmap_build_portals(bn_world *w);
int bn_testmap_build_portals(bn_world *w)
{
    static const bn_coord h_right[2] = { 2304, 2816 }, h_top[2] = { -1536, -1024 }, h_bottom[2] = { -3072, -2048 };
    static const bn_coord g_left[2] = { 2304, 2816 }, g_right[1] = { 4608 };
    static const bn_coord u_right[1] = { 512 }, u_top[1] = { 512 }, t_top[1] = { 4608 };
    static const bn_coord l_top[2] = { -14592, -14080 }, p_top[2] = { -3072, -2048 };
    const splits sh_right = { h_right, 2 }, sh_top = { h_top, 2 }, sh_bottom = { h_bottom, 2 };
    const splits sg_left = { g_left, 2 }, sg_right = { g_right, 1 };
    const splits su_right = { u_right, 1 }, su_top = { u_top, 1 }, st_top = { t_top, 1 };
    const splits sl_top = { l_top, 2 }, sp_top = { p_top, 2 };

    /* зал H с будкой-колонной; этаж 1 здания; пандус R; петля; бассейн (без воды) */
    const int32_t h = room(w, FL2, FL1, -5120, 0, -512, 5120, sh_top, sh_right, sh_bottom, NO);
    if (h < 0 || bn_mb_add_rect(w, -2816, 1280, -2304, 1792)) return -1;
    const int32_t d = box(w, FL2, FL1, -512, 2304, 0, 2816);
    const int32_t g = room(w, FL2, FL1, 0, 0, 5120, 5120, NO, sg_right, NO, sg_left);
    if (g < 0 || bn_mb_add_rect(w, 2048, 2048, 3072, 3072)) return -1;
    const int32_t ga = box(w, FL2, FL1, 2048, 2048, 3072, 3072);
    const int32_t rtop = box(w, FL3, FL2, 5120, 0, 5632, 512);
    const int32_t rmid = box(w, FL3, FL2, 5120, 512, 5632, 4608);
    const int32_t rbot = box(w, FL3, FL1, 5120, 4608, 5632, 5120);
    const int32_t j = box(w, FL2, FL1, -1536, -512, -1024, 0);
    const int32_t a1 = box(w, FL2, FL1, -1536, -2560, -1024, -512);
    const int32_t ca = box(w, FL2, FL1, -1536, -3072, -1024, -2560);
    const int32_t b1 = box(w, FL2, FL1, -1024, -3072, 1024, -2560);
    const int32_t cb = box(w, FL2, FL1, 1024, -3072, 1536, -2560);
    const int32_t c1 = box(w, FL2, FL1, 1024, -2560, 1536, -1024);
    const int32_t p = room(w, FL2, FL1, -4096, 5120, -1024, 7168, sp_top, NO, NO, NO);
    if (p < 0 || bn_mb_add_rect(w, -3584, 5632, -1536, 6656)) return -1;
    const int32_t pa = box(w, FL2, FL1, -3584, 5632, -1536, 6656);
    if (d < 0 || ga < 0 || rtop < 0 || rmid < 0 || rbot < 0 || j < 0 || a1 < 0 || ca < 0 || b1 < 0 || cb < 0 || c1 < 0 || pa < 0) return -1;
    if (link_all(w)) return -1;

    /* этаж 2: кольцо U и атриум Ua; пандус N снизу (площадка Nl) */
    const int32_t u = room(w, FL3, FL2, 0, 0, 5120, 5120, su_top, su_right, NO, NO);
    if (u < 0 || bn_mb_add_rect(w, 2048, 2048, 3072, 3072)) return -1;
    const int32_t ua = box(w, FL3, FL2, 2048, 2048, 3072, 3072);
    const int32_t nl = box(w, FL3, FL2, 0, -512, 512, 0);
    /* середина пандуса N: первая стена — левая сторона снизу вверх (наклон вдоль X) */
    const int32_t nm = bn_mb_begin_sector(w, TOP3, FL2);
    if (ua < 0 || nl < 0 || nm < 0 || rect_loop(w, 512, -512, 4608, 0, NO, NO, NO, NO, 3)) return -1;
    if (link_all(w)) return -1;

    /* этаж 3: кольцо T и атриум Ta под небом; площадка Nr */
    const int32_t t = room(w, TOP3, FL3, 0, 0, 5120, 5120, st_top, NO, NO, NO);
    if (t < 0 || bn_mb_add_rect(w, 2048, 2048, 3072, 3072)) return -1;
    const int32_t ta = box(w, TOP3, FL3, 2048, 2048, 3072, 3072);
    const int32_t nr = box(w, TOP3, FL3, 4608, -512, 5120, 0);
    if (ta < 0 || nr < 0 || link_all(w)) return -1;

    /* зал L с тамбуром V далеко на западе; вода Pw под бассейном */
    const int32_t l = room(w, -32768, FL1, -16384, -1024, -12288, 1024, sl_top, NO, NO, NO);
    const int32_t v = box(w, FL2, FL1, -14592, -1536, -14080, -1024);
    const int32_t pw = box(w, FL1, 8192, -3584, 5632, -1536, 6656);
    if (l < 0 || v < 0 || pw < 0 || link_all(w)) return -1;

    /* наклоны пандусов: R — вдоль Y (первая стена — северная сторона), N — вдоль X */
    w->sectors[rmid].floor.stat |= BN_PLANE_SLOPED;
    w->sectors[rmid].floor.heinum = 1024;
    w->sectors[nm].floor.stat |= BN_PLANE_SLOPED;
    w->sectors[nm].floor.heinum = -1024;
    w->sectors[nm].ceiling.z = TOP3;

    /* TROR: атриум и бассейн */
    if (bn_mb_link_plane_portal(w, ua, ga, 0) || bn_mb_link_plane_portal(w, ta, ua, 0)) return -1;
    if (bn_mb_link_plane_portal(w, pa, pw, BN_PORTAL_WATER)) return -1;
    w->sectors[pw].lotag = 2;                                            /* BN_LOTAG_WATER: плавание */

    /* стеновые порталы: южная грань будки ↔ северная стена тамбура; юг C1 ↔ восток J */
    const int32_t wa = wall_at(w, h, -2816, 1792, -2304, 1792), wb = wall_at(w, v, -14592, -1536, -14080, -1536);
    const int32_t wc = wall_at(w, c1, 1024, -1024, 1536, -1024), wj = wall_at(w, j, -1024, -512, -1024, 0);
    if (wa < 0 || wb < 0 || wc < 0 || wj < 0) return -1;
    if (bn_mb_link_wall_portal(w, wa, wb, 0) || bn_mb_link_wall_portal(w, wc, wj, 0)) return -1;
    if (bn_world_rebuild_derived(w)) return -1;

    /* вид */
    for (int32_t s = 0; s < w->numsectors; ++s) sector_look(w, s, BN_PIC_CONCRETE, BN_PIC_FLOOR_TILE, BN_PIC_CEIL_PANEL);
    sector_look(w, g, BN_PIC_BRICK, BN_PIC_FLOOR_TILE, BN_PIC_CEIL_PANEL);
    sector_look(w, u, BN_PIC_BRICK, BN_PIC_PLANKS, BN_PIC_CEIL_PANEL);
    sector_look(w, ua, BN_PIC_BRICK, BN_PIC_PLANKS, BN_PIC_CEIL_PANEL);
    sector_look(w, t, BN_PIC_BRICK, BN_PIC_CONCRETE, BN_PIC_SKY);
    sector_look(w, ta, BN_PIC_BRICK, BN_PIC_CONCRETE, BN_PIC_SKY);
    w->sectors[t].ceiling.stat |= BN_PLANE_PARALLAX;
    w->sectors[ta].ceiling.stat |= BN_PLANE_PARALLAX;
    sector_look(w, l, BN_PIC_MOSS, BN_PIC_METAL, BN_PIC_CEIL_PANEL);
    sector_look(w, v, BN_PIC_MOSS, BN_PIC_METAL, BN_PIC_CEIL_PANEL);
    const int32_t loop[6] = { j, a1, ca, b1, cb, c1 };
    for (int k = 0; k < 6; ++k) sector_look(w, loop[k], BN_PIC_METAL, BN_PIC_TEST_F, BN_PIC_CEIL_PANEL);
    sector_look(w, pw, BN_PIC_MOSS, BN_PIC_FLOOR_TILE, BN_PIC_WATER);
    w->sectors[pw].floor.shade = w->sectors[pw].ceiling.shade = 8;
    for (int32_t i = w->sectors[pw].wallptr; i < w->sectors[pw].wallptr + w->sectors[pw].wallnum; ++i) w->walls[i].shade = 8;
    w->sectors[pa].floor.picnum = BN_PIC_WATER;
    w->walls[wa].picnum = w->walls[wb].picnum = BN_PIC_DOOR;            /* когда глубина вложенных видов исчерпана */
    w->walls[wc].picnum = w->walls[wj].picnum = BN_PIC_METAL;
    int32_t outer_n = 0;                                                 /* стены будки — после внешнего контура H */
    bn_loop_area2(w, w->sectors[h].wallptr, &outer_n);
    for (int32_t i = w->sectors[h].wallptr + outer_n; i < w->sectors[h].wallptr + w->sectors[h].wallnum; ++i)
        if (w->walls[i].portal < 0) w->walls[i].picnum = BN_PIC_PLANKS;

    /* предметы для ориентира: фонари на этажах, бочки, дерево в зале L */
    if (put(w, BN_PIC_LAMP, 1024, 1024, FL1, g, BN_SPR_BLOCK) || put(w, BN_PIC_BARREL, 4096, 4096, FL1, g, BN_SPR_BLOCK)) return -1;
    if (put(w, BN_PIC_LAMP, 1024, 4096, FL2, u, BN_SPR_BLOCK) || put(w, BN_PIC_BARREL, 4096, 1024, FL3, t, BN_SPR_BLOCK)) return -1;
    if (put(w, BN_PIC_TREE, -15360, 256, FL1, l, BN_SPR_BLOCK) || put(w, BN_PIC_BARREL, -13312, 512, FL1, l, BN_SPR_BLOCK)) return -1;
    if (put(w, BN_PIC_BARREL, -4096, 1024, FL1, h, BN_SPR_BLOCK) || put(w, BN_PIC_LAMP, 0, -3008, FL1, b1, BN_SPR_BLOCK)) return -1;

    w->start.x = -2560;
    w->start.y = 3840;
    w->start.z = FL1;
    w->start.ang = bn_angle_from_build(1536);                           /* на север, к будке */
    w->start.sector = h;
    return 0;
}
