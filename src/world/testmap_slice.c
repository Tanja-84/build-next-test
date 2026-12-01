/*
 * testmap_slice.c — «вертикальный срез» M5 (spec v2 §7 M5): один законченный уровень от
 * старта до выхода. Генерируется кодом (редактор — M7), только свои данные (ADR-0001).
 *
 * Прохождение:
 *   1. Бункер R1 (старт) → дверь D1 (ST 20) → коридор R2 (мерцающий свет, пехотинец; в
 *      западной стене — трещина SE 13, за ней тайник S2 с бронёй и гранатами).
 *   2. Дверь D2 → зал-хаб R3 (колонна, бочки, двое пехотинцев и дрон, площадка телепорта).
 *   3. На восток → нижний зал L6 → платформа P6 (ST 17) → балкон U6: ракетница, рычаг
 *      (канал 50) — открывает ворота G34 (ST 22 «только выключателем») и трясёт хаб (SE 2).
 *   4. Ворота → зал с бассейном R4 → нырнуть (W4, ST 1) → подводный тоннель U4a–U4b–U4c →
 *      всплыть в бассейне W7 хранилища R7: красный ключ, телепорт P7 → площадка P3 хаба.
 *   5. Красная дверь D35 (ST 20, ключ) → зал выхода R5 (фонарь SE 3, конвейер SE 24 на
 *      север) → выход R8 (lotag −1).
 * Врагов 12, секрет 1. Координаты прохождения бота — src/sim/bn_walk.c.
 */
#include "bn_testmaps.h"
#include "bn_map_builder.h"
#include "bn_geom.h"
#include "bn_pics.h"
#include <string.h>

#define CEIL      (-16384)
#define HIGH      (-24576)
#define LINTEL    (-12288)
#define Z16(u)    ((u) * 16)

/* Прямоугольник с дополнительными точками на сторонах; каждый список — по возрастанию
 * координаты вдоль стороны (top, bottom — X; left, right — Y). */
typedef struct { const bn_coord *v; int n; } splits;
static const splits NO = { NULL, 0 };

static int rect4(bn_world *w, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1, splits top, splits right, splits bottom, splits left)
{
    bn_point p[40];
    int n = 0;
    p[n].x = x0; p[n].y = y0; ++n;
    for (int i = 0; i < top.n; ++i) { p[n].x = top.v[i]; p[n].y = y0; ++n; }
    p[n].x = x1; p[n].y = y0; ++n;
    for (int i = 0; i < right.n; ++i) { p[n].x = x1; p[n].y = right.v[i]; ++n; }
    p[n].x = x1; p[n].y = y1; ++n;
    for (int i = bottom.n - 1; i >= 0; --i) { p[n].x = bottom.v[i]; p[n].y = y1; ++n; }
    p[n].x = x0; p[n].y = y1; ++n;
    for (int i = left.n - 1; i >= 0; --i) { p[n].x = x0; p[n].y = left.v[i]; ++n; }
    return bn_mb_add_loop(w, p, n);
}

static int32_t room(bn_world *w, bn_coord c, bn_coord f, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1,
                    splits top, splits right, splits bottom, splits left)
{
    const int32_t s = bn_mb_begin_sector(w, c, f);
    if (s < 0 || rect4(w, x0, y0, x1, y1, top, right, bottom, left)) return -1;
    return s;
}

static int32_t box_sector(bn_world *w, bn_coord c, bn_coord f, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1)
{
    return room(w, c, f, x0, y0, x1, y1, NO, NO, NO, NO);
}

static void face_pics(bn_world *w, int32_t s, int32_t pic)
{
    const bn_sector *sec = &w->sectors[s];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        w->walls[i].picnum = pic;
        if (w->walls[i].nextwall >= 0) w->walls[w->walls[i].nextwall].picnum = pic;
    }
}

static int32_t wall_between(const bn_world *w, int32_t s, bn_coord ax, bn_coord ay, bn_coord bx, bn_coord by)
{
    const bn_sector *sec = &w->sectors[s];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        if ((p->x == ax && p->y == ay && q->x == bx && q->y == by) || (p->x == bx && p->y == by && q->x == ax && q->y == ay))
            return i;
    }
    return -1;
}

static int put(bn_world *w, int32_t pic, bn_coord x, bn_coord y, uint16_t cstat, int32_t ang_build, int16_t lotag,
               int16_t hitag, int32_t xvel, int32_t extra)
{
    const int32_t s = bn_updatesector(w, x, y, -1);
    if (s < 0) return -1;
    const int32_t i = bn_sprite_insert(w, s, 0);
    if (i < 0) return -1;
    bn_sprite *sp = &w->sprites[i];
    sp->x = x; sp->y = y; sp->z = w->sectors[s].floor.z;
    sp->picnum = pic;
    sp->cstat = cstat;
    sp->xrepeat = sp->yrepeat = 32;
    sp->clipdist = 16;
    sp->ang = bn_angle_from_build(ang_build);
    sp->lotag = lotag;
    sp->hitag = hitag;
    sp->xvel = xvel;
    sp->extra = extra;
    return 0;
}

#define SE(x, y, lo, hi, ang, xv, ex) put(w, BN_PIC_EFFECTOR, x, y, BN_SPR_INVISIBLE, ang, lo, hi, xv, ex)
#define ITEM(pic, x, y) put(w, pic, x, y, 0, 0, 0, 0, 0, 0)
#define FOE(pic, x, y, ang) put(w, pic, x, y, 0, ang, 0, 0, 0, 0)

int bn_testmap_build_slice(bn_world *w);
int bn_testmap_build_slice(bn_world *w)
{
    static const bn_coord d1[2] = { 896, 1152 }, r2l[2] = { -1920, -1664 }, r3r[2] = { -5120, -4608 }, r3l[2] = { -5120, -4864 };
    static const bn_coord r3t[2] = { 1408, 1664 }, l6t[2] = { 4224, 4480 }, r5t[2] = { 1280, 1792 };
    const splits sd1 = { d1, 2 }, sr2l = { r2l, 2 }, sr3r = { r3r, 2 }, sr3l = { r3l, 2 }, sr3t = { r3t, 2 };
    const splits sl6t = { l6t, 2 }, sr5t = { r5t, 2 };
    int32_t s, d1s, d2s, g34, d35, k2, p6, r8;

    /* R1 бункер, D1, R2 коридор, трещина K2, тайник S2, D2 */
    if (room(w, CEIL, 0, 0, 0, 2048, 1536, sd1, NO, NO, NO) < 0) return -1;
    if ((d1s = box_sector(w, 0, 0, 896, -256, 1152, 0)) < 0) return -1;
    if ((s = room(w, CEIL, 0, 768, -3072, 1280, -256, sd1, NO, sd1, sr2l)) < 0) return -1;
    if ((k2 = box_sector(w, 0, 0, 512, -1920, 768, -1664)) < 0) return -1;
    if ((s = room(w, CEIL, 0, -512, -2176, 512, -1408, NO, sr2l, NO, NO)) < 0) return -1;
    w->sectors[s].lotag = 32767;                                        /* секрет */
    if ((d2s = box_sector(w, 0, 0, 896, -3328, 1152, -3072)) < 0) return -1;

    /* R3 хаб: колонна (остров без сектора), площадка P3 */
    if ((s = room(w, HIGH, 0, 0, -6400, 3072, -3328, sr3t, sr3r, sd1, sr3l)) < 0) return -1;
    if (bn_mb_add_rect(w, 1280, -5376, 1792, -4864) || bn_mb_add_rect(w, 2560, -3840, 2816, -3584)) return -1;
    if (box_sector(w, HIGH, -Z16(16), 2560, -3840, 2816, -3584) < 0) return -1;   /* P3 */

    /* восток: проём D36, нижний зал L6, платформа P6, балкон U6 (с вырезом под платформу) */
    if (box_sector(w, LINTEL, 0, 3072, -5120, 3328, -4608) < 0) return -1;
    if (room(w, HIGH, 0, 3328, -5632, 5376, -4096, sl6t, NO, NO, sr3r) < 0) return -1;
    if ((p6 = box_sector(w, HIGH, 0, 4224, -5888, 4480, -5632)) < 0) return -1;
    w->sectors[p6].lotag = 17;
    {
        static const bn_point u6[] = { {3328,-7168},{4224,-7168},{4352,-7168},{5376,-7168},{5376,-5632},{4480,-5632},
                                       {4480,-5888},{4224,-5888},{4224,-5632},{3328,-5632} };
        if (bn_mb_begin_sector(w, HIGH, -Z16(384)) < 0 || bn_mb_add_loop(w, u6, 10)) return -1;
    }

    /* запад: ворота G34, зал с бассейном R4 и бассейн W4 */
    if ((g34 = box_sector(w, -Z16(384), -Z16(384), -256, -5120, 0, -4864)) < 0) return -1;
    w->sectors[g34].lotag = 22;
    w->sectors[g34].hitag = 50;
    w->sectors[g34].extra = 256;                                        /* только рычагом */
    if (room(w, CEIL, 0, -3328, -5632, -256, -3584, NO, sr3l, NO, NO) < 0) return -1;
    if (bn_mb_add_rect(w, -2304, -5120, -1280, -4096)) return -1;
    if ((s = box_sector(w, CEIL, 0, -2304, -5120, -1280, -4096)) < 0) return -1;
    w->sectors[s].lotag = 1;

    /* подводный тоннель (отдельно, далеко на западе) */
    for (int k = 0; k < 3; ++k) {
        static const bn_coord ys[4] = { -4096, -5120, -7680, -8704 };
        if ((s = box_sector(w, 0, Z16(1024), -8192, ys[k + 1], -7168, ys[k])) < 0) return -1;
        w->sectors[s].lotag = 2;
    }

    /* хранилище R7: бассейн W7, площадка P7 */
    if (room(w, CEIL, 0, -3328, -9216, -1280, -7168, NO, NO, NO, NO) < 0) return -1;
    if (bn_mb_add_rect(w, -2816, -8704, -1792, -7680) || bn_mb_add_rect(w, -1664, -7552, -1408, -7296)) return -1;
    if ((s = box_sector(w, CEIL, 0, -2816, -8704, -1792, -7680)) < 0) return -1;
    w->sectors[s].lotag = 1;
    if (box_sector(w, CEIL, -Z16(16), -1664, -7552, -1408, -7296) < 0) return -1;   /* P7 */

    /* красная дверь D35, зал выхода R5 с конвейером B5, выход R8 */
    if ((d35 = box_sector(w, 0, 0, 1408, -6656, 1664, -6400)) < 0) return -1;
    w->sectors[d35].lotag = 20;
    w->sectors[d35].extra = 1;                                          /* красный ключ */
    if (room(w, CEIL, 0, 512, -9216, 2560, -6656, sr5t, NO, sr3t, NO) < 0) return -1;
    if (bn_mb_add_rect(w, 1280, -8960, 1792, -7168)) return -1;
    if (box_sector(w, CEIL, 0, 1280, -8960, 1792, -7168) < 0) return -1;   /* B5 */
    if ((r8 = box_sector(w, CEIL, 0, 1280, -9728, 1792, -9216)) < 0) return -1;
    w->sectors[r8].lotag = -1;

    w->sectors[d1s].lotag = 20;
    w->sectors[d2s].lotag = 20;

    int32_t amb = 0;
    bn_mb_link_portals(w, &amb);
    if (amb || bn_world_rebuild_derived(w)) return -1;

    /* текстуры и свет */
    for (int32_t k = 0; k < w->numsectors; ++k) {
        bn_sector *sec = &w->sectors[k];
        sec->floor.picnum = BN_PIC_FLOOR_TILE;
        sec->ceiling.picnum = BN_PIC_CEIL_PANEL;
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
            w->walls[i].picnum = BN_PIC_CONCRETE;
            w->walls[i].xrepeat = w->walls[i].yrepeat = 8;
        }
    }
    const int32_t r1 = bn_updatesector(w, 1024, 800, -1), r2 = bn_updatesector(w, 1024, -1500, -1);
    const int32_t r3 = bn_updatesector(w, 600, -4000, -1), r4 = bn_updatesector(w, -800, -4000, -1);
    const int32_t r5 = bn_updatesector(w, 800, -7000, -1), r7 = bn_updatesector(w, -3000, -9000, -1);
    const int32_t l6 = bn_updatesector(w, 4000, -4500, -1), u6 = bn_updatesector(w, 4000, -6500, -1);
    const int32_t s2 = bn_updatesector(w, 0, -1800, -1), b5 = bn_updatesector(w, 1536, -8000, -1);
    if (r1 < 0 || r2 < 0 || r3 < 0 || r4 < 0 || r5 < 0 || r7 < 0 || l6 < 0 || u6 < 0 || s2 < 0 || b5 < 0) return -1;
    for (int32_t i = w->sectors[r1].wallptr; i < w->sectors[r1].wallptr + w->sectors[r1].wallnum; ++i) w->walls[i].picnum = BN_PIC_METAL;
    for (int32_t i = w->sectors[r3].wallptr; i < w->sectors[r3].wallptr + w->sectors[r3].wallnum; ++i) w->walls[i].picnum = BN_PIC_BRICK;
    for (int32_t i = w->sectors[r7].wallptr; i < w->sectors[r7].wallptr + w->sectors[r7].wallnum; ++i) w->walls[i].picnum = BN_PIC_MOSS;
    for (int32_t i = w->sectors[s2].wallptr; i < w->sectors[s2].wallptr + w->sectors[s2].wallnum; ++i) w->walls[i].picnum = BN_PIC_PLANKS;
    w->sectors[r3].floor.picnum = BN_PIC_CONCRETE;
    w->sectors[r3].ceiling.picnum = BN_PIC_SKY;
    w->sectors[r3].ceiling.stat |= BN_PLANE_PARALLAX;
    w->sectors[r5].floor.picnum = BN_PIC_METAL;
    /* коридор — тусклый, с одной капризной лампой дневного света (SE 4): заметна и тьма, и вспышка */
    w->sectors[r2].floor.shade = w->sectors[r2].ceiling.shade = 6;
    for (int32_t i = w->sectors[r2].wallptr; i < w->sectors[r2].wallptr + w->sectors[r2].wallnum; ++i) w->walls[i].shade = 6;
    for (int32_t k = 0; k < w->numsectors; ++k) {
        bn_sector *sec = &w->sectors[k];
        if (sec->lotag == 1) sec->floor.picnum = BN_PIC_WATER;
        if (sec->lotag == 2) { sec->floor.picnum = BN_PIC_MOSS; sec->ceiling.picnum = BN_PIC_WATER; sec->visibility = 40; sec->floor.shade = 8; }
        if (sec->lotag == 20) face_pics(w, k, sec->extra ? BN_PIC_DOOR_RED : BN_PIC_DOOR);
        if (sec->lotag == 17) face_pics(w, k, BN_PIC_HAZARD);
        if (sec->lotag == -1) {
            for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) if (w->walls[i].nextwall < 0) w->walls[i].picnum = BN_PIC_EXIT;
        }
        if (sec->lotag == 0 && sec->floor.z == -Z16(16) && sec->wallnum == 4) sec->floor.picnum = BN_PIC_TELEPAD;
    }
    face_pics(w, g34, BN_PIC_DOOR_BLUE);
    face_pics(w, k2, BN_PIC_CRACK);
    w->sectors[b5].floor.picnum = BN_PIC_CONVEYOR;
    const int32_t lever = wall_between(w, u6, 4224, -7168, 4352, -7168);
    if (lever < 0) return -1;
    w->walls[lever].picnum = BN_PIC_SWITCH_OFF;
    w->walls[lever].lotag = 1;
    w->walls[lever].hitag = 50;

    /* эффекторы */
    if (SE(1024, -1000, 4, 0, 0, 0, 12) ||               /* мерцание в коридоре */
        SE(640, -1792, 13, 0, 0, 640, 0) ||              /* трещина: взрыв рядом */
        SE(600, -3800, 2, 50, 0, 0, 150) ||              /* хаб трясёт, когда открываются ворота */
        SE(-1792, -4608, 7, 90, 0, 0, 0) ||              /* бассейн W4 ↔ U4a */
        SE(-7680, -4608, 7, 90, 0, 0, 0) ||
        SE(-2304, -8192, 7, 91, 0, 0, 0) ||              /* бассейн W7 ↔ U4c */
        SE(-7680, -8192, 7, 91, 0, 0, 0) ||
        SE(2688, -3712, 7, 61, 1536, 0, 0) ||            /* P3 ↔ P7 */
        SE(-1536, -7424, 7, 61, 1024, 0, 0) ||
        SE(2400, -7200, 3, 82, 0, 0, 20) ||              /* свет зала выхода до выстрела в фонарь */
        SE(1536, -8064, 24, 0, 1536, 256, 0))            /* конвейер на север */
        return -1;
    if (put(w, BN_PIC_LAMP, 2400, -6900, BN_SPR_HITSCAN, 0, 0, 82, 0, 0)) return -1;

    /* враги */
    if (FOE(BN_PIC_TROOPER_WALK_A, 1024, -2500, 512) ||
        FOE(BN_PIC_TROOPER_WALK_A, 500, -5900, 512) || FOE(BN_PIC_TROOPER_WALK_A, 2600, -5900, 512) ||
        FOE(BN_PIC_DRONE, 1536, -4000, 512) ||
        FOE(BN_PIC_TROOPER_WALK_A, 4900, -4500, 1024) || FOE(BN_PIC_DRONE, 4800, -6800, 512) ||
        FOE(BN_PIC_TROOPER_WALK_A, -2900, -5300, 0) || FOE(BN_PIC_DRONE, -1792, -3900, 0) ||
        FOE(BN_PIC_DRONE, -2304, -8950, 1536) ||
        FOE(BN_PIC_TROOPER_WALK_A, 800, -7300, 512) || FOE(BN_PIC_TROOPER_WALK_A, 2300, -8600, 512) ||
        FOE(BN_PIC_DRONE, 1536, -8300, 512))
        return -1;
    /* предметы */
    if (ITEM(BN_PIC_AMMO_PISTOL, 600, 1000) || ITEM(BN_PIC_HEALTH, 1500, 1000) ||
        ITEM(BN_PIC_HEALTH, 1024, -1200) ||
        ITEM(BN_PIC_ARMOR, 0, -1800) || ITEM(BN_PIC_WEAPON_GRENADES, -300, -1600) || ITEM(BN_PIC_AMMO_GRENADES, 300, -2000) ||
        ITEM(BN_PIC_AMMO_PISTOL, 300, -3700) || ITEM(BN_PIC_MEDKIT, 2800, -6100) ||
        ITEM(BN_PIC_HEALTH, 5000, -4400) ||
        ITEM(BN_PIC_WEAPON_LAUNCHER, 3800, -6600) || ITEM(BN_PIC_AMMO_ROCKETS, 4900, -6600) || ITEM(BN_PIC_AMMO_PISTOL, 4000, -7000) ||
        ITEM(BN_PIC_AMMO_PISTOL, -3000, -3900) || ITEM(BN_PIC_HEALTH, -600, -5400) ||
        ITEM(BN_PIC_KEY_RED, -1536, -8960) || ITEM(BN_PIC_MEDKIT, -3000, -8960) || ITEM(BN_PIC_AMMO_PISTOL, -3000, -7400) ||
        ITEM(BN_PIC_HEALTH, 700, -8900) || ITEM(BN_PIC_AMMO_ROCKETS, 2300, -7000))
        return -1;
    if (put(w, BN_PIC_BARREL, 1100, -5600, BN_SPR_HITSCAN, 0, 0, 0, 0, 0) || put(w, BN_PIC_BARREL, 2000, -4300, BN_SPR_HITSCAN, 0, 0, 0, 0, 0))
        return -1;

    w->start.x = 1024; w->start.y = 1100; w->start.z = 0;
    w->start.ang = bn_angle_from_build(1536);
    w->start.sector = r1;
    return 0;
}
