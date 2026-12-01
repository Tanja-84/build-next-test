/*
 * testmap_zoo.c — «Зоопарк эффектов» M5 (spec v2 §7 M5): каждый эффект в своей комнате.
 *
 * Длинный коридор вдоль X (y 0…768), с севера (y < 0) — 13 комнат шириной 1024 через
 * 1280, у каждой проём 256 × 256 (у распашной двери — глубже, у раздвижной — с «карманом»
 * в стене). Номера комнат — BN_ZOO_* в bn_testmaps.h. Теги — docs/formats/TAGS.md.
 */
#include "bn_testmaps.h"
#include "bn_map_builder.h"
#include "bn_geom.h"
#include "bn_pics.h"
#include <string.h>

#define CEIL      (-16384)
#define LINTEL    (-12288)
#define Z16(u)    ((u) * 16)

/* Прямоугольник с дополнительными точками на верхней (y0) и нижней (y1) сторонах (по
 * возрастанию X): так у смежных секторов совпадают вершины проёмов. */
static int rect_split(bn_world *w, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1,
                      const bn_coord *top, int ntop, const bn_coord *bot, int nbot)
{
    bn_point p[32];
    int n = 0;
    p[n].x = x0; p[n].y = y0; ++n;
    for (int i = 0; i < ntop; ++i) { p[n].x = top[i]; p[n].y = y0; ++n; }
    p[n].x = x1; p[n].y = y0; ++n;
    p[n].x = x1; p[n].y = y1; ++n;
    for (int i = nbot - 1; i >= 0; --i) { p[n].x = bot[i]; p[n].y = y1; ++n; }
    p[n].x = x0; p[n].y = y1; ++n;
    return bn_mb_add_loop(w, p, n);
}

static int32_t sector_rect(bn_world *w, bn_coord ceilz, bn_coord floorz, bn_coord x0, bn_coord y0, bn_coord x1, bn_coord y1,
                           const bn_coord *top, int ntop, const bn_coord *bot, int nbot)
{
    const int32_t s = bn_mb_begin_sector(w, ceilz, floorz);
    if (s < 0 || rect_split(w, x0, y0, x1, y1, top, ntop, bot, nbot)) return -1;
    return s;
}

/* Стена сектора s с концами a и b (в любом направлении), −1 — нет. */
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

/* Все стены сектора и обращённые к нему стены соседей — тайл pic (дверные панели). */
static void face_pics(bn_world *w, int32_t s, int32_t pic)
{
    const bn_sector *sec = &w->sectors[s];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        w->walls[i].picnum = pic;
        if (w->walls[i].nextwall >= 0) w->walls[w->walls[i].nextwall].picnum = pic;
    }
}

static int add_marker(bn_world *w, int32_t pic, bn_coord x, bn_coord y, int16_t lotag, int16_t hitag,
                      int32_t ang_build, int32_t xvel, int32_t extra)
{
    const int32_t s = bn_updatesector(w, x, y, -1);
    if (s < 0) return -1;
    const int32_t i = bn_sprite_insert(w, s, 0);
    if (i < 0) return -1;
    bn_sprite *sp = &w->sprites[i];
    sp->x = x; sp->y = y; sp->z = w->sectors[s].floor.z;
    sp->picnum = pic;
    sp->cstat = BN_SPR_INVISIBLE;
    sp->xrepeat = sp->yrepeat = 16;
    sp->ang = bn_angle_from_build(ang_build);
    sp->lotag = lotag;
    sp->hitag = hitag;
    sp->xvel = xvel;
    sp->extra = extra;
    return 0;
}

static int add_thing(bn_world *w, int32_t pic, bn_coord x, bn_coord y, uint16_t cstat, int16_t hitag)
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
    sp->hitag = hitag;
    return 0;
}

int bn_testmap_build_zoo(bn_world *w);
int bn_testmap_build_zoo(bn_world *w)
{
    int32_t s;
    const int nrooms = BN_ZOO_ROOMS;
    bn_coord ctop[2 * BN_ZOO_ROOMS];
    for (int i = 0; i < nrooms; ++i) { ctop[2 * i] = BN_ZOO_XC(i) - 128; ctop[2 * i + 1] = BN_ZOO_XC(i) + 128; }

    /* коридор + площадка телепорта (остров) */
    if ((s = sector_rect(w, CEIL, 0, 0, 0, BN_ZOO_LENGTH, 768, ctop, 2 * nrooms, NULL, 0)) < 0) return -1;
    if (bn_mb_add_rect(w, 96, 256, 352, 512)) return -1;
    if (sector_rect(w, CEIL, -Z16(16), 96, 256, 352, 512, NULL, 0, NULL, 0) < 0) return -1;   /* P0 */

    int32_t door[BN_ZOO_ROOMS];
    for (int i = 0; i < nrooms; ++i) {
        const bn_coord xc = BN_ZOO_XC(i), x0 = BN_ZOO_X0(i), x1 = x0 + 1024;
        const bn_coord dw[2] = { xc - 128, xc + 128 };
        /* проём */
        if (i == BN_ZOO_SLIDE) {
            static const int32_t px[8] = { -128, 128, 128, 400, 400, 128, 128, -128 };
            static const int32_t py[8] = { 0, 0, -80, -80, -176, -176, -256, -256 };
            bn_point p[8];
            for (int k = 0; k < 8; ++k) { p[k].x = xc + px[k]; p[k].y = py[k]; }
            if ((door[i] = bn_mb_begin_sector(w, LINTEL, 0)) < 0 || bn_mb_add_loop(w, p, 8)) return -1;
            if (bn_mb_add_rect(w, xc - 124, -144, xc + 124, -112)) return -1;
            if ((s = sector_rect(w, LINTEL, LINTEL, xc - 124, -144, xc + 124, -112, NULL, 0, NULL, 0)) < 0) return -1;
            w->sectors[s].lotag = 25 /* ST 25: раздвижная */;
        } else if (i == BN_ZOO_SWING) {
            if ((door[i] = sector_rect(w, LINTEL, 0, xc - 128, -512, xc + 128, 0, NULL, 0, NULL, 0)) < 0) return -1;
            if (bn_mb_add_rect(w, xc - 120, -272, xc + 120, -240)) return -1;
            if ((s = sector_rect(w, LINTEL, LINTEL, xc - 120, -272, xc + 120, -240, NULL, 0, NULL, 0)) < 0) return -1;
            w->sectors[s].lotag = 23 /* ST 23: распашная */;
        } else {
            bn_coord c = LINTEL, f = 0;
            if (i == BN_ZOO_DOOR_UP) c = 0;                         /* закрыта: потолок = пол */
            if (i == BN_ZOO_DOOR_SPLIT) c = f = -Z16(384);          /* закрыта: створки посередине */
            if ((door[i] = sector_rect(w, c, f, xc - 128, -256, xc + 128, 0, NULL, 0, NULL, 0)) < 0) return -1;
        }
        const bn_coord ry0 = i == BN_ZOO_TRAIN ? -2816 : -1536, ry1 = i == BN_ZOO_SWING ? -512 : -256;
        if (i == BN_ZOO_LIFT) {
            /* низ — платформа ST 17 — верхний ярус на 384 выше */
            if (sector_rect(w, CEIL, 0, x0, -768, x1, ry1, dw, 2, dw, 2) < 0) return -1;
            if ((s = sector_rect(w, -Z16(1408), 0, xc - 128, -1024, xc + 128, -768, NULL, 0, NULL, 0)) < 0) return -1;
            w->sectors[s].lotag = 17;
            if (sector_rect(w, -Z16(1408), -Z16(384), x0, ry0, x1, -1024, NULL, 0, dw, 2) < 0) return -1;
            continue;
        }
        if (i == BN_ZOO_LIGHTS) {
            const bn_coord sw[2] = { xc - 64, xc + 64 };
            if (sector_rect(w, CEIL, 0, x0, ry0, x1, ry1, sw, 2, dw, 2) < 0) return -1;
            continue;
        }
        if (i == BN_ZOO_QUAKE) {
            const bn_coord top[6] = { x0 + 128, x0 + 256, xc - 128, xc + 128, x0 + 768, x0 + 896 };
            if (sector_rect(w, CEIL, 0, x0, ry0, x1, ry1, top, 6, dw, 2) < 0) return -1;
            if ((s = sector_rect(w, 0, 0, xc - 128, -1792, xc + 128, ry0, NULL, 0, NULL, 0)) < 0) return -1;   /* трещина */
            if ((s = sector_rect(w, CEIL, 0, xc - 256, -2304, xc + 256, -1792, NULL, 0, dw, 2)) < 0) return -1; /* тайник */
            w->sectors[s].lotag = 32767 /* секрет */;
            continue;
        }
        if ((s = sector_rect(w, CEIL, 0, x0, ry0, x1, ry1, NULL, 0, dw, 2)) < 0) return -1;
        switch (i) {
        case BN_ZOO_ROTATE:
            if (bn_mb_add_rect(w, xc - 224, -1120, xc + 224, -672)) return -1;
            if (sector_rect(w, CEIL, -Z16(64), xc - 224, -1120, xc + 224, -672, NULL, 0, NULL, 0) < 0) return -1;
            break;
        case BN_ZOO_TRAIN:
            if (bn_mb_add_rect(w, xc - 192, -960, xc + 192, -576)) return -1;
            if (sector_rect(w, CEIL, -Z16(64), xc - 192, -960, xc + 192, -576, NULL, 0, NULL, 0) < 0) return -1;
            break;
        case BN_ZOO_WATER:
            if (bn_mb_add_rect(w, xc - 256, -1152, xc + 256, -640) || bn_mb_add_rect(w, x0 + 64, -1472, x0 + 320, -1216)) return -1;
            if ((s = sector_rect(w, CEIL, 0, xc - 256, -1152, xc + 256, -640, NULL, 0, NULL, 0)) < 0) return -1;
            w->sectors[s].lotag = 1 /* поверхность воды */;
            if (sector_rect(w, CEIL, -Z16(16), x0 + 64, -1472, x0 + 320, -1216, NULL, 0, NULL, 0) < 0) return -1;   /* P9 */
            break;
        case BN_ZOO_CONVEYOR:
            if (bn_mb_add_rect(w, x0 + 64, -1024, x0 + 960, -768)) return -1;
            if (sector_rect(w, CEIL, 0, x0 + 64, -1024, x0 + 960, -768, NULL, 0, NULL, 0) < 0) return -1;
            break;
        case BN_ZOO_TRANSPORT:
            w->sectors[s].lotag = 15;
            w->sectors[s].hitag = 7;
            break;
        case BN_ZOO_EXIT:
            w->sectors[s].lotag = -1;
            break;
        default:
            break;
        }
    }
    /* отдельные места: под водой и вторая кабина транспорта */
    const bn_coord wx = BN_ZOO_XC(BN_ZOO_WATER);
    if ((s = sector_rect(w, 0, Z16(1024), wx - 256, 2048, wx + 256, 2560, NULL, 0, NULL, 0)) < 0) return -1;
    w->sectors[s].lotag = 2;
    if ((s = sector_rect(w, CEIL, 0, BN_ZOO_FAR_X, -1536, BN_ZOO_FAR_X + 1024, -512, NULL, 0, NULL, 0)) < 0) return -1;
    w->sectors[s].lotag = 15;
    w->sectors[s].hitag = 7;

    int32_t amb = 0;
    bn_mb_link_portals(w, &amb);
    if (amb || bn_world_rebuild_derived(w)) return -1;

    /* текстуры: пол, потолок, стены; двери, вода, конвейер, телепорты */
    for (int32_t k = 0; k < w->numsectors; ++k) {
        w->sectors[k].floor.picnum = BN_PIC_FLOOR_TILE;
        w->sectors[k].ceiling.picnum = BN_PIC_CEIL_PANEL;
    }
    for (int32_t k = 0; k < w->numwalls; ++k) { w->walls[k].picnum = BN_PIC_CONCRETE; w->walls[k].xrepeat = w->walls[k].yrepeat = 8; }
    face_pics(w, door[BN_ZOO_DOOR_UP], BN_PIC_DOOR);
    face_pics(w, door[BN_ZOO_DOOR_SPLIT], BN_PIC_DOOR_RED);
    w->sectors[door[BN_ZOO_DOOR_UP]].lotag = 20;
    w->sectors[door[BN_ZOO_DOOR_SPLIT]].lotag = 22;
    w->sectors[door[BN_ZOO_DOOR_SPLIT]].extra = 1;                /* красный ключ */
    w->sectors[door[BN_ZOO_EXIT]].lotag = (int16_t)(10000 + 34);  /* разовый звук BN_SND_HUM */
    for (int32_t k = 0; k < w->numsectors; ++k) {
        bn_sector *sec = &w->sectors[k];
        if (sec->lotag == 23 /* ST 23: распашная */ || sec->lotag == 25 /* ST 25: раздвижная */) face_pics(w, k, BN_PIC_DOOR);
        if (sec->lotag == 17) face_pics(w, k, BN_PIC_HAZARD);
        if (sec->lotag == 1 /* поверхность воды */) sec->floor.picnum = BN_PIC_WATER;
        if (sec->lotag == 2) { sec->floor.picnum = BN_PIC_MOSS; sec->ceiling.picnum = BN_PIC_WATER; sec->visibility = 40; }
        if (sec->lotag == -1) { for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) if (w->walls[i].nextwall < 0) w->walls[i].picnum = BN_PIC_EXIT; }
    }
    const bn_coord xl = BN_ZOO_XC(BN_ZOO_LIGHTS), xq = BN_ZOO_XC(BN_ZOO_QUAKE), q0 = BN_ZOO_X0(BN_ZOO_QUAKE);
    const int32_t rl = bn_updatesector(w, xl, -900, -1), rq = bn_updatesector(w, xq, -900, -1);
    const int32_t swl = wall_between(w, rl, xl - 64, -1536, xl + 64, -1536);
    const int32_t swq1 = wall_between(w, rq, q0 + 128, -1536, q0 + 256, -1536), swq2 = wall_between(w, rq, q0 + 768, -1536, q0 + 896, -1536);
    if (swl < 0 || swq1 < 0 || swq2 < 0) return -1;
    w->walls[swl].picnum = BN_PIC_SWITCH_OFF; w->walls[swl].lotag = 1; w->walls[swl].hitag = 70;
    w->walls[swq1].picnum = BN_PIC_SWITCH_OFF; w->walls[swq1].lotag = 1; w->walls[swq1].hitag = 80;
    w->walls[swq2].picnum = BN_PIC_SWITCH_OFF; w->walls[swq2].lotag = 1; w->walls[swq2].hitag = 81;
    const int32_t crack = bn_updatesector(w, xq, -1664, -1);
    if (crack < 0) return -1;
    face_pics(w, crack, BN_PIC_CRACK);
    for (int32_t k = 0; k < w->numsectors; ++k) {
        bn_sector *sec = &w->sectors[k];
        if (k == 1 || (sec->lotag == 0 && sec->floor.z == -Z16(16) && sec->wallnum == 4)) sec->floor.picnum = BN_PIC_TELEPAD;
    }
    const int32_t belt = bn_updatesector(w, BN_ZOO_X0(BN_ZOO_CONVEYOR) + 512, -896, -1);
    if (belt < 0) return -1;
    w->sectors[belt].floor.picnum = BN_PIC_CONVEYOR;

    /* эффекторы, локаторы, предметы */
    const bn_coord xs = BN_ZOO_XC(BN_ZOO_SWING), xd = BN_ZOO_XC(BN_ZOO_SLIDE), xr = BN_ZOO_XC(BN_ZOO_ROTATE);
    const bn_coord xt = BN_ZOO_XC(BN_ZOO_TRAIN), xw = BN_ZOO_XC(BN_ZOO_WATER), w0 = BN_ZOO_X0(BN_ZOO_WATER);
    const bn_coord xc10 = BN_ZOO_X0(BN_ZOO_CONVEYOR) + 512;
    if (add_marker(w, BN_PIC_EFFECTOR, xs - 104, -256, 11, 0, 0, -512, 0) ||            /* ось распашной двери */
        add_marker(w, BN_PIC_EFFECTOR, xs - 100, -256, 10, 0, 0, 0, 180) ||             /* она же закрывается сама */
        add_marker(w, BN_PIC_EFFECTOR, xd, -128, 15, 0, 0, 264, 0) ||                   /* раздвижная: вправо на 264 */
        add_marker(w, BN_PIC_EFFECTOR, xr, -896, 0, 0, 0, 128, 0) ||                    /* вращение 22,5°/с */
        add_marker(w, BN_PIC_EFFECTOR, xt, -768, 6, 60, 0, 384, 0) ||                   /* поезд */
        add_marker(w, BN_PIC_LOCATOR, xt, -768, 0, 60, 0, 0, 60) ||
        add_marker(w, BN_PIC_LOCATOR, xt, -2304, 1, 60, 0, 0, 60) ||
        add_marker(w, BN_PIC_EFFECTOR, xl, -900, 12, 70, 0, 0, 20) ||                   /* выключатель света */
        add_marker(w, BN_PIC_EFFECTOR, xl, -128, 4, 0, 0, 0, 14) ||                     /* мерцание в проёме */
        add_marker(w, BN_PIC_EFFECTOR, xq, -900, 2, 80, 0, 0, 120) ||                   /* землетрясение */
        add_marker(w, BN_PIC_EFFECTOR, xq - 300, -900, 3, 82, 0, 0, 18) ||              /* свет до первого выстрела */
        add_marker(w, BN_PIC_EFFECTOR, xq, -1664, 13, 81, 0, 0, 0) ||                   /* подрыв трещины */
        add_marker(w, BN_PIC_EFFECTOR, xw, -896, 7, 90, 0, 0, 0) ||                     /* вода ↔ под водой */
        add_marker(w, BN_PIC_EFFECTOR, xw, 2304, 7, 90, 0, 0, 0) ||
        add_marker(w, BN_PIC_EFFECTOR, w0 + 192, -1344, 7, 91, 512, 0, 0) ||            /* телепорт ↔ коридор */
        add_marker(w, BN_PIC_EFFECTOR, 224, 384, 7, 91, 0, 0, 0) ||
        add_marker(w, BN_PIC_EFFECTOR, xc10, -896, 24, 0, 0, 256, 0) ||                 /* конвейер на восток */
        add_thing(w, BN_PIC_LAMP, BN_ZOO_X0(BN_ZOO_QUAKE) + 128, -1408, BN_SPR_HITSCAN, 82))
        return -1;

    w->start.x = 600; w->start.y = 384; w->start.z = 0;
    w->start.ang = 0;
    w->start.sector = 0;
    return 0;
}
