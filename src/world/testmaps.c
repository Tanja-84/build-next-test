#include "bn_testmaps.h"
#include "bn_map_builder.h"
#include "bn_geom.h"
#include "bn_pics.h"
#include "core/bn_rng.h"
#include <string.h>

#define ROOM_CEIL   (-16384)   /* 1024 единиц XY × 16 */
#define DOOR_CEIL   (-12288)

static int add_sprite(bn_world *w, bn_coord x, bn_coord y, bn_coord z, uint32_t cstat,
                      int32_t picnum, int16_t stat, uint32_t ang_build, int16_t lotag)
{
    int32_t s = bn_updatesector(w, x, y, -1);
    if (s < 0) return -1;
    int32_t i = bn_sprite_insert(w, s, stat);
    if (i < 0) return -1;
    bn_sprite *sp = &w->sprites[i];
    sp->x = x; sp->y = y; sp->z = z;
    sp->cstat = (uint16_t)cstat;
    sp->picnum = picnum;
    sp->ang = bn_angle_from_build((int32_t)ang_build);
    sp->clipdist = 32;
    sp->lotag = lotag;
    return 0;
}

/* Текстура всех стен сектора начиная со стены first (контуры подряд). */
static void set_wall_pics(bn_world *w, int32_t s, int32_t first, int32_t picnum)
{
    const bn_sector *sec = &w->sectors[s];
    for (int32_t i = sec->wallptr + first; i < sec->wallptr + sec->wallnum; ++i) w->walls[i].picnum = picnum;
}

static void set_planes(bn_world *w, int32_t s, int32_t floor_pic, int32_t ceil_pic)
{
    w->sectors[s].floor.picnum = floor_pic;
    w->sectors[s].ceiling.picnum = ceil_pic;
}

static int build_testbed(bn_world *w)
{
    /* Комнаты 2048×2048, проёмы шириной 256. Порядок точек — как удобно: билдер сам
     * нормализует ориентацию. Вершины проёмов есть в обоих смежных контурах. */
    static const bn_point room_a[] = { {0,0},{2048,0},{2048,896},{2048,1152},{2048,2048},{0,2048} };
    static const bn_point pillar[] = { {768,768},{1280,768},{1280,1280},{768,1280} };
    static const bn_point door_ab[] = { {2048,896},{2560,896},{2560,1152},{2048,1152} };
    static const bn_point room_b[] = { {2560,0},{4608,0},{4608,896},{4608,1152},{4608,2048},
                                       {3712,2048},{3456,2048},{2560,2048},{2560,1152},{2560,896} };
    static const bn_point door_bc[] = { {4608,896},{5120,896},{5120,1152},{4608,1152} };
    static const bn_point room_c[] = { {5120,0},{7168,0},{7168,2048},{5120,2048},{5120,1152},{5120,896} };
    static const bn_point door_bd[] = { {3456,2048},{3712,2048},{3712,2560},{3456,2560} };
    static const bn_point room_d[] = { {2560,2560},{3456,2560},{3712,2560},{4608,2560},{4608,4608},{2560,4608} };

    int32_t s;
    /* A: колонна-остров */
    if ((s = bn_mb_begin_sector(w, ROOM_CEIL, 0)) < 0) return -1;
    if (bn_mb_add_loop(w, room_a, 6) || bn_mb_add_loop(w, pillar, 4)) return -1;
    set_planes(w, s, 1, 2);
    set_wall_pics(w, s, 6, 8);                       /* колонна — тестовый тайл «F» */
    /* проём A–B */
    if ((s = bn_mb_begin_sector(w, DOOR_CEIL, 0)) < 0 || bn_mb_add_loop(w, door_ab, 4)) return -1;
    set_planes(w, s, 7, 7);
    set_wall_pics(w, s, 0, 7);
    /* B: наклонный пол (heinum 512 ≈ 7°: у дальней стены пол ниже на 4096) */
    if ((s = bn_mb_begin_sector(w, ROOM_CEIL, 0)) < 0 || bn_mb_add_loop(w, room_b, 10)) return -1;
    w->sectors[s].floor.stat |= BN_PLANE_SLOPED;
    w->sectors[s].floor.heinum = 512;
    set_planes(w, s, 3, 2);
    set_wall_pics(w, s, 0, 5);
    w->sectors[s].lotag = 0;
    /* проём B–C */
    if ((s = bn_mb_begin_sector(w, DOOR_CEIL, 0)) < 0 || bn_mb_add_loop(w, door_bc, 4)) return -1;
    set_planes(w, s, 7, 7);
    set_wall_pics(w, s, 0, 7);
    /* C: ступень вверх, потолок ниже */
    if ((s = bn_mb_begin_sector(w, ROOM_CEIL - 1024, -1024)) < 0 || bn_mb_add_loop(w, room_c, 6)) return -1;
    set_planes(w, s, 1, 2);
    set_wall_pics(w, s, 0, 6);
    w->sectors[s].floor.shade = 8;
    w->sectors[s].visibility = 16;
    /* проём B–D (у нижней стены B пол наклонного сектора на 4096 ниже) */
    if ((s = bn_mb_begin_sector(w, DOOR_CEIL + 4096, 4096)) < 0 || bn_mb_add_loop(w, door_bd, 4)) return -1;
    set_planes(w, s, 7, 7);
    set_wall_pics(w, s, 0, 7);
    /* D: небо */
    if ((s = bn_mb_begin_sector(w, -32768, 4096)) < 0 || bn_mb_add_loop(w, room_d, 6)) return -1;
    set_planes(w, s, 5, 4);
    w->sectors[s].ceiling.stat |= BN_PLANE_PARALLAX;
    w->sectors[s].ceiling.picnum = 4;

    int32_t amb = 0;
    if (bn_mb_link_portals(w, &amb) != 6 || amb != 0) return -1;   /* 3 проёма × 2 стены */
    if (bn_world_rebuild_derived(w)) return -1;

    /* Спрайты всех типов и несколько статусов */
    if (add_sprite(w, 400, 400, 0, 0, 10, 0, 512, 0)) return -1;                          /* FACE */
    if (add_sprite(w, 1024, 300, -4096, BN_SPR_TYPE_WALL, 11, 0, 0, 0)) return -1;        /* WALL */
    if (add_sprite(w, 1024, 1700, 0, BN_SPR_TYPE_FLOOR, 12, 0, 0, 0)) return -1;          /* FLOOR */
    if (add_sprite(w, 3584, 1024, 0, BN_SPR_BLOCK, 20, 1, 1024, 0)) return -1;            /* «враг» */
    if (add_sprite(w, 6144, 1024, -1024, BN_SPR_BLOCK, 20, 2, 1536, 0)) return -1;        /* «спящий» */
    if (add_sprite(w, 3584, 3584, 4096, 0, 30, 0, 0, 7)) return -1;                       /* «предмет» */

    w->start.x = 512;
    w->start.y = 1024;
    w->start.z = -(40 << 8);
    w->start.ang = bn_angle_from_build(0);
    w->start.sector = bn_updatesector(w, w->start.x, w->start.y, -1);
    return w->start.sector >= 0 ? 0 : -1;
}

static int build_overlap(bn_world *w)
{
    /* нижний «этаж» */
    int32_t s;
    if ((s = bn_mb_begin_sector(w, -8192, 0)) < 0 || bn_mb_add_rect(w, 0, 0, 1024, 1024)) return -1;
    set_planes(w, s, 1, 2);
    set_wall_pics(w, s, 0, 5);
    /* верхний «этаж» с тем же контуром (не связан: рёбра одинаково направлены) */
    if ((s = bn_mb_begin_sector(w, -24576, -16384)) < 0 || bn_mb_add_rect(w, 0, 0, 1024, 1024)) return -1;
    set_planes(w, s, 3, 7);
    set_wall_pics(w, s, 0, 6);
    /* обычный соседний сектор справа, связан с нижним «этажом» */
    if ((s = bn_mb_begin_sector(w, -8192, 0)) < 0 || bn_mb_add_rect(w, 1024, 0, 2048, 1024)) return -1;
    set_planes(w, s, 1, 2);
    int32_t amb = 0;
    int32_t linked = bn_mb_link_portals(w, &amb);
    /* ребро x=1024 есть у обоих «этажей»: кандидатов два, связывается первый (нижний) */
    if (linked != 1 || amb != 1) return -1;
    if (bn_world_rebuild_derived(w)) return -1;
    w->start.x = 512; w->start.y = 512; w->start.z = -(40 << 8);
    w->start.ang = 0; w->start.sector = 0;
    return 0;
}

/* M9.4: «спираль» — перекрывающиеся секторы на одной высоте без порталов (приём Build): коридор
 * из пяти колен выходит из комнаты A на восток, обходит её по кругу и последним коленом C5 входит
 * в тот же участок плоскости, где стоит A, — на той же высоте, но с A не связан. Из A коридора C5
 * не видно, из C5 не видно A; рендер с одним буфером глубины рисует их друг в друге. */
static int build_spiral(bn_world *w)
{
    static const bn_point room[] = { {0, 0}, {1536, 0}, {1536, 512}, {1536, 1024}, {1536, 1536}, {0, 1536} };
    static const bn_point c1[] = { {1536, 512}, {3072, 512}, {3072, 1024}, {2560, 1024}, {1536, 1024} };
    static const bn_point c3[] = { {-1024, 2560}, {-512, 2560}, {2560, 2560}, {3072, 2560}, {3072, 3072}, {-1024, 3072} };
    static const bn_point c4[] = { {-1024, 512}, {-512, 512}, {-512, 1024}, {-512, 2560}, {-1024, 2560} };
    int32_t s;
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_loop(w, room, 6)) return -1;          /* A */
    set_planes(w, s, 1, 2);
    set_wall_pics(w, s, 0, 5);
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_loop(w, c1, 5)) return -1;            /* C1 → восток */
    set_planes(w, s, 3, 7);
    set_wall_pics(w, s, 0, 6);
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_rect(w, 2560, 1024, 3072, 2560)) return -1;  /* C2 */
    set_planes(w, s, 3, 7);
    set_wall_pics(w, s, 0, 6);
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_loop(w, c3, 6)) return -1;            /* C3 → запад */
    set_planes(w, s, 3, 7);
    set_wall_pics(w, s, 0, 6);
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_loop(w, c4, 5)) return -1;            /* C4 */
    set_planes(w, s, 3, 7);
    set_wall_pics(w, s, 0, 6);
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_rect(w, -512, 512, 1024, 1024)) return -1;   /* C5 — внутри A */
    set_planes(w, s, 3, 7);
    set_wall_pics(w, s, 0, 6);
    int32_t amb = 0;
    if (bn_mb_link_portals(w, &amb) != 5 || amb != 0) return -1;
    if (bn_world_rebuild_derived(w)) return -1;
    /* «предметы»: в A и в C5 (в общем участке плоскости) — каждый виден только из своего сектора */
    static const bn_coord items[2][3] = { { 0, 400, 1300 }, { 5, 600, 768 } };   /* сектор, x, y */
    for (int k = 0; k < 2; ++k) {
        const int32_t i = bn_sprite_insert(w, items[k][0], 0);
        if (i < 0) return -1;
        bn_sprite *sp = &w->sprites[i];
        sp->x = items[k][1]; sp->y = items[k][2]; sp->z = 0;
        sp->picnum = 30;
        sp->xrepeat = sp->yrepeat = 64;
        sp->clipdist = 32;
    }
    w->start.x = 1300; w->start.y = 768; w->start.z = -(40 << 8);
    w->start.ang = bn_angle_from_build(1024);
    w->start.sector = 0;
    return 0;
}

static int build_grid(bn_world *w, int32_t n)
{
    if (n < 2 || n > 120) return -1;
    bn_rng r;
    bn_rng_seed(&r, (uint64_t)n, 7u);
    const bn_coord cell = 1024;
    const bn_coord origin = -(n * cell) / 2;
    for (int32_t j = 0; j < n; ++j)
        for (int32_t i = 0; i < n; ++i) {
            bn_coord fz = (bn_coord)bn_rng_range(&r, 0, 8) * 256;
            int32_t s = bn_mb_begin_sector(w, fz - 16384, fz);
            if (s < 0) return -1;
            bn_coord x0 = origin + i * cell, y0 = origin + j * cell;
            if (bn_mb_add_rect(w, x0, y0, x0 + cell, y0 + cell)) return -1;
            set_planes(w, s, 1, 2);
            w->sectors[s].floor.shade = (int8_t)bn_rng_range(&r, 0, 12);
        }
    int32_t amb = 0;
    int32_t expect = 2 * n * (n - 1);
    if (bn_mb_link_portals(w, &amb) != expect || amb != 0) return -1;
    if (bn_world_rebuild_derived(w)) return -1;
    w->start.x = origin + cell / 2;
    w->start.y = origin + cell / 2;
    w->start.z = -(40 << 8);
    w->start.ang = 0;
    w->start.sector = 0;
    return 0;
}

/* ---- SHOWCASE (M3) ---- */

/* Короткие имена тайлов (номера — world/bn_pics.h). */
enum { PIC_BRICK = BN_PIC_BRICK, PIC_FLOOR = BN_PIC_FLOOR_TILE, PIC_CEIL = BN_PIC_CEIL_PANEL, PIC_MOSS = BN_PIC_MOSS,
       PIC_SKY = BN_PIC_SKY, PIC_CONCRETE = BN_PIC_CONCRETE, PIC_PLANKS = BN_PIC_PLANKS, PIC_METAL = BN_PIC_METAL,
       PIC_F = BN_PIC_TEST_F, PIC_GRATE = BN_PIC_GRATE, PIC_GLASS = BN_PIC_GLASS, PIC_MIRROR = BN_PIC_MIRROR,
       PIC_POSTER = BN_PIC_POSTER, PIC_RUG = BN_PIC_RUG, PIC_LAMP = BN_PIC_LAMP, PIC_BARREL = BN_PIC_BARREL,
       PIC_SENTRY = BN_PIC_SENTRY, PIC_TREE = BN_PIC_TREE, PIC_VIEWSCREEN = BN_PIC_VIEWSCREEN };

/* Стена сектора s с концами (x1,y1)–(x2,y2) в любом направлении, −1 — нет. */
static int32_t find_sector_wall(const bn_world *w, int32_t s, bn_coord x1, bn_coord y1, bn_coord x2, bn_coord y2)
{
    const bn_sector *sec = &w->sectors[s];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
        if ((a->x == x1 && a->y == y1 && b->x == x2 && b->y == y2) || (a->x == x2 && a->y == y2 && b->x == x1 && b->y == y1))
            return i;
    }
    return -1;
}

/* Задать стене (и её паре по ту сторону портала) cstat, picnum и overpicnum. */
static int set_wall(bn_world *w, int32_t s, bn_coord x1, bn_coord y1, bn_coord x2, bn_coord y2,
                    uint16_t cstat, int32_t picnum, int32_t overpicnum, int both_sides)
{
    int32_t i = find_sector_wall(w, s, x1, y1, x2, y2);
    if (i < 0) return -1;
    w->walls[i].cstat = cstat;
    w->walls[i].picnum = picnum;
    w->walls[i].overpicnum = overpicnum;
    if (both_sides && w->walls[i].nextwall >= 0) {
        bn_wall *o = &w->walls[w->walls[i].nextwall];
        o->cstat = cstat;
        o->overpicnum = overpicnum;
    }
    return 0;
}

static int add_sprite_r(bn_world *w, bn_coord x, bn_coord y, bn_coord z, uint32_t cstat, int32_t picnum,
                        uint32_t ang_build, uint8_t repeat, int8_t shade, uint8_t pal)
{
    int32_t sect = bn_updatesector(w, x, y, -1);
    int32_t i = sect >= 0 ? bn_sprite_insert(w, sect, 0) : -1;
    if (i < 0) return -1;
    bn_sprite *sp = &w->sprites[i];
    sp->x = x; sp->y = y; sp->z = z;
    sp->cstat = (uint16_t)cstat;
    sp->picnum = picnum;
    sp->ang = bn_angle_from_build((int32_t)ang_build);
    sp->clipdist = 32;
    sp->xrepeat = sp->yrepeat = repeat;
    sp->shade = shade;
    sp->pal = pal;
    return 0;
}

static int build_showcase(bn_world *w)
{
    int32_t s;
    /* двор 4096×4096 под небом: стены 1024 единиц, в северной стене — три проёма в дом */
    static const bn_point yard[] = { {0,0},{1024,0},{1536,0},{2560,0},{3072,0},{4096,0},{4096,4096},
                                     {0,4096},{0,2304},{0,1792} };
    static const bn_point ramp[] = { {2560,1536},{3584,1536},{3584,2560},{2560,2560} };
    static const bn_point pav[]  = { {512,1536},{1536,1536},{1536,2560},{512,2560} };
    static const bn_point house[] = { {1024,-2048},{1536,-2048},{2560,-2048},{3072,-2048},{3072,0},{2560,0},
                                      {1536,0},{1024,0} };
    static const bn_point door[] = { {-256,1792},{0,1792},{0,2304},{-256,2304} };
    static const bn_point hall[] = { {-2304,1024},{-1792,1024},{-768,1024},{-256,1024},{-256,1792},
                                     {-256,2304},{-256,3072},{-768,3072},{-1792,3072},{-2304,3072} };
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0) return -1;                       /* 0: двор */
    if (bn_mb_add_loop(w, yard, 10) || bn_mb_add_loop(w, ramp, 4) || bn_mb_add_loop(w, pav, 4)) return -1;
    set_planes(w, s, PIC_CONCRETE, PIC_SKY);
    w->sectors[s].ceiling.stat |= BN_PLANE_PARALLAX;
    set_wall_pics(w, s, 0, PIC_BRICK);
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_loop(w, ramp, 4)) return -1;   /* 1: пандус */
    set_planes(w, s, PIC_F, PIC_SKY);
    w->sectors[s].ceiling.stat |= BN_PLANE_PARALLAX;
    w->sectors[s].floor.stat |= BN_PLANE_SLOPED | BN_PLANE_ALIGN;
    w->sectors[s].floor.heinum = -1536;
    set_wall_pics(w, s, 0, PIC_CONCRETE);
    if ((s = bn_mb_begin_sector(w, -9216, 0)) < 0 || bn_mb_add_loop(w, pav, 4)) return -1;    /* 2: навес */
    set_planes(w, s, PIC_FLOOR, PIC_F);
    w->sectors[s].floor.pal = 3;                                                      /* «тревога» */
    w->sectors[s].ceiling.stat |= BN_PLANE_SLOPED | BN_PLANE_ALIGN;
    w->sectors[s].ceiling.heinum = 1024;
    set_wall_pics(w, s, 0, PIC_METAL);
    if ((s = bn_mb_begin_sector(w, -12288, 0)) < 0 || bn_mb_add_loop(w, house, 8)) return -1; /* 3: дом */
    set_planes(w, s, PIC_PLANKS, PIC_CEIL);
    set_wall_pics(w, s, 0, PIC_METAL);
    if ((s = bn_mb_begin_sector(w, -10240, 0)) < 0 || bn_mb_add_loop(w, door, 4)) return -1;  /* 4: проход */
    set_planes(w, s, PIC_METAL, PIC_METAL);
    set_wall_pics(w, s, 0, PIC_METAL);
    if ((s = bn_mb_begin_sector(w, -12288, 0)) < 0 || bn_mb_add_loop(w, hall, 10)) return -1; /* 5: зал зеркал */
    set_planes(w, s, PIC_CONCRETE, PIC_CEIL);
    set_wall_pics(w, s, 0, PIC_PLANKS);
    w->sectors[s].visibility = 8;

    int32_t amb = 0;
    if (bn_mb_link_portals(w, &amb) != 13 || amb != 0) return -1;
    if (bn_world_rebuild_derived(w)) return -1;

    /* решётка, стекло (полупрозрачно), зеркала */
    if (set_wall(w, 0, 1024, 0, 1536, 0, BN_WALL_MASKED | BN_WALL_BLOCK, PIC_BRICK, PIC_GRATE, 1)) return -1;
    if (set_wall(w, 0, 1536, 0, 2560, 0, BN_WALL_MASKED | BN_WALL_TRANS | BN_WALL_BLOCK, PIC_BRICK, PIC_GLASS, 1)) return -1;
    if (set_wall(w, 3, 1536, -2048, 2560, -2048, BN_WALL_BLOCK, PIC_MIRROR, 0, 0)) return -1;
    if (set_wall(w, 5, -1792, 1024, -768, 1024, BN_WALL_BLOCK, PIC_MIRROR, 0, 0)) return -1;
    if (set_wall(w, 5, -1792, 3072, -768, 3072, BN_WALL_BLOCK, PIC_MIRROR, 0, 0)) return -1;

    /* спрайты: деревья, фонари, бочки (одна полупрозрачная), три «часовых» в разные стороны,
     * красный «часовой» (перекраска 1), коврики на полу, двусторонний и односторонний плакаты */
    const uint32_t F = BN_SPR_TYPE_FACE, WS = BN_SPR_TYPE_WALL, FS = BN_SPR_TYPE_FLOOR;
    if (add_sprite_r(w, 400, 3700, 0, F, PIC_TREE, 0, 32, 0, 0) ||
        add_sprite_r(w, 3700, 3700, 0, F, PIC_TREE, 0, 32, 2, 0) ||
        add_sprite_r(w, 3700, 600, 0, F, PIC_TREE, 0, 28, 0, 0) ||
        add_sprite_r(w, 2048, 3300, 0, F, PIC_LAMP, 0, 32, 0, 0) ||
        add_sprite_r(w, 3300, 1000, 0, F, PIC_LAMP, 0, 32, 0, 0) ||
        add_sprite_r(w, 1700, 3000, 0, F, PIC_BARREL, 0, 24, 0, 0) ||
        add_sprite_r(w, 1900, 3050, 0, F | BN_SPR_TRANS, PIC_BARREL, 0, 24, 0, 0) ||
        add_sprite_r(w, 1000, 3400, 0, F, PIC_SENTRY, 0, 24, 0, 0) ||
        add_sprite_r(w, 1300, 3400, 0, F, PIC_SENTRY, 512, 24, 0, 0) ||
        add_sprite_r(w, 1600, 3400, 0, F, PIC_SENTRY, 1024, 24, 0, 0) ||
        add_sprite_r(w, 2600, 3400, 0, F, PIC_SENTRY, 1536, 24, 0, 1) ||
        add_sprite_r(w, 2048, 2048, 0, FS, PIC_RUG, 1536, 32, 0, 0) ||
        add_sprite_r(w, 3000, 3000, 0, FS | BN_SPR_TRANS, PIC_RUG, 0, 24, 0, 0) ||
        add_sprite_r(w, 900, 700, 0, WS, PIC_POSTER, 512, 32, 0, 0) ||
        add_sprite_r(w, 3064, -1024, -1024, WS | BN_SPR_ONESIDED, PIC_POSTER, 1024, 24, 0, 0) ||
        add_sprite_r(w, 2048, -1024, 0, F, PIC_SENTRY, 512, 24, 0, 0) ||
        add_sprite_r(w, 1300, -1700, 0, F, PIC_LAMP, 0, 32, 0, 0) ||
        add_sprite_r(w, 2700, -500, 0, F | BN_SPR_TRANS, PIC_BARREL, 0, 24, 0, 0) ||
        add_sprite_r(w, -1280, 2048, 0, F, PIC_SENTRY, 1536, 24, 0, 0) ||
        add_sprite_r(w, -2000, 1400, 0, F, PIC_LAMP, 0, 32, 0, 0) ||
        add_sprite_r(w, 1032, -1024, -2048, WS | BN_SPR_ONESIDED, PIC_VIEWSCREEN, 0, 16, 0, 0) ||
        add_sprite_r(w, 3900, 3900, -12000, F | BN_SPR_INVISIBLE, PIC_LAMP, 1280, 32, 0, 0))
        return -1;
    /* камера наблюдения (lotag 101, hitag — тайл-экран): последний спрайт */
    for (int32_t i = 0; i < w->sprite_hiwater; ++i)
        if (bn_sprite_is_used(w, i) && w->sprites[i].x == 3900 && w->sprites[i].y == 3900) {
            w->sprites[i].lotag = 101;
            w->sprites[i].hitag = PIC_VIEWSCREEN;
        }

    w->start.x = 2048;
    w->start.y = 3800;
    w->start.z = -8192;
    w->start.ang = bn_angle_from_build(1536);
    w->start.sector = bn_updatesector(w, w->start.x, w->start.y, -1);
    return w->start.sector >= 0 ? 0 : -1;
}

/* ---- TRAPS (M4): карта-ловушка для физики ---- */

#define TR_CEIL (-24000)

static int tr_room(bn_world *w, bn_coord ceil, bn_coord floor, const bn_point *pts, int32_t n, int32_t floor_pic)
{
    int32_t s = bn_mb_begin_sector(w, ceil, floor);
    if (s < 0 || bn_mb_add_loop(w, pts, n)) return -1;
    set_planes(w, s, floor_pic, PIC_CEIL);
    return s;
}

static int build_traps(bn_world *w)
{
    /* зал 0..12288 × 0..1024; на северной стене — основания комнат (общие рёбра = порталы) */
    static const bn_point hall[] = {
        {0,0},{1024,0},{1280,0},{2304,0},{2560,0},{3584,0},{3840,0},{4040,0},{4296,0},{4486,0},
        {4742,0},{4942,0},{6000,0},{7024,0},{7280,0},{8304,0},{8560,0},{9584,0},{10048,0},{10560,0},
        {11072,0},{12288,0},{12288,1024},{0,1024} };
    int32_t s;
    if ((s = tr_room(w, TR_CEIL, 0, hall, (int32_t)(sizeof hall / sizeof hall[0]), PIC_FLOOR)) < 0) return -1;
    /* R1, R2: клинья — угол при вершине ≈14° и ≈6° */
    static const bn_point r1[] = { {0,0},{1024,0},{512,-4096} };
    static const bn_point r2[] = { {1280,0},{2304,0},{1792,-10000} };
    if (tr_room(w, TR_CEIL, 0, r1, 3, PIC_CONCRETE) < 0 || tr_room(w, TR_CEIL, 0, r2, 3, PIC_CONCRETE) < 0) return -1;
    /* R3: тонкие колонны (2 единицы), крошечная 2×2, длинная стенка толщиной 2 */
    static const bn_point r3[] = { {2560,0},{3584,0},{3584,-2048},{2560,-2048} };
    static const bn_point p1[] = { {3000,-1200},{3002,-1200},{3002,-800},{3000,-800} };
    static const bn_point p2[] = { {2800,-502},{2802,-502},{2802,-500},{2800,-500} };
    static const bn_point p3[] = { {2700,-1602},{3400,-1602},{3400,-1600},{2700,-1600} };
    if ((s = bn_mb_begin_sector(w, TR_CEIL, 0)) < 0 || bn_mb_add_loop(w, r3, 4) || bn_mb_add_loop(w, p1, 4) ||
        bn_mb_add_loop(w, p2, 4) || bn_mb_add_loop(w, p3, 4)) return -1;
    set_planes(w, s, PIC_FLOOR, PIC_CEIL);
    /* R4: коридоры шириной 200 (тело 192 проходит) и 190 (не проходит), Г-образный 200 */
    static const bn_point c1[] = { {3840,0},{4040,0},{4040,-2048},{3840,-2048} };
    static const bn_point c2[] = { {4296,0},{4486,0},{4486,-2048},{4296,-2048} };
    static const bn_point c3[] = { {4742,0},{4942,0},{4942,-800},{5742,-800},{5742,-1000},{4742,-1000} };
    if (tr_room(w, TR_CEIL, 0, c1, 4, PIC_METAL) < 0 || tr_room(w, TR_CEIL, 0, c2, 4, PIC_METAL) < 0 ||
        tr_room(w, TR_CEIL, 0, c3, 6, PIC_METAL) < 0) return -1;
    /* R5: полоса-сектор шириной 4 единицы (пол на 32 выше) поперёк комнаты */
    static const bn_point r5a[] = { {6000,0},{7024,0},{7024,-1000},{6000,-1000} };
    static const bn_point r5b[] = { {6000,-1000},{7024,-1000},{7024,-1004},{6000,-1004} };
    static const bn_point r5c[] = { {6000,-1004},{7024,-1004},{7024,-2048},{6000,-2048} };
    if (tr_room(w, TR_CEIL, 0, r5a, 4, PIC_FLOOR) < 0 || tr_room(w, TR_CEIL, -512, r5b, 4, PIC_METAL) < 0 ||
        tr_room(w, TR_CEIL, 0, r5c, 4, PIC_FLOOR) < 0) return -1;
    /* R6: яма на 256 ниже, лестница из 6 ступенек к площадке на уровне зала */
    static const bn_point pit[] = { {7280,0},{8304,0},{8304,-1024},{7280,-1024} };
    if (tr_room(w, TR_CEIL, 4096, pit, 4, PIC_MOSS) < 0) return -1;
    for (int32_t k = 0; k < 6; ++k) {
        const bn_point st[] = { {7280,-1024 - 128 * k},{8304,-1024 - 128 * k},{8304,-1152 - 128 * k},{7280,-1152 - 128 * k} };
        if (tr_room(w, TR_CEIL, 4096 - 683 * (k + 1), st, 4, PIC_PLANKS) < 0) return -1;
    }
    /* R7: крутой наклон (≈27°, heinum 2048) от зала на север */
    static const bn_point r7[] = { {8560,0},{9584,0},{9584,-1024},{8560,-1024} };
    if ((s = tr_room(w, TR_CEIL, 0, r7, 4, PIC_F)) < 0) return -1;
    w->sectors[s].floor.stat |= BN_PLANE_SLOPED;
    {   /* знак наклона — так, чтобы пол поднимался вглубь комнаты (на север) */
        w->sectors[s].floor.heinum = 2048;
        if (bn_world_rebuild_derived(w)) return -1;
        if (bn_plane_z_at(w, s, &w->sectors[s].floor, 9000, -900) > 0) w->sectors[s].floor.heinum = -2048;
    }
    /* R8: «веер» из 8 треугольников вокруг (10560, −512), пол через один на 16 выше */
    static const bn_point ring[] = { {10048,0},{10560,0},{11072,0},{11072,-512},{11072,-1024},{10560,-1024},
                                     {10048,-1024},{10048,-512} };
    for (int32_t k = 0; k < 8; ++k) {
        const bn_point tri[] = { ring[k], ring[(k + 1) % 8], {10560,-512} };
        if (tr_room(w, TR_CEIL, (k & 1) ? -256 : 0, tri, 3, (k & 1) ? PIC_METAL : PIC_FLOOR) < 0) return -1;
    }
    int32_t amb = 0;
    bn_mb_link_portals(w, &amb);
    if (amb) return -1;
    if (bn_world_rebuild_derived(w)) return -1;
    w->start.x = 512;
    w->start.y = 600;
    w->start.z = -(40 << 8);
    w->start.ang = bn_angle_from_build(1536);
    w->start.sector = 0;
    return 0;
}

/* ---- VOXELS (M9.6, ADR-0014): галерея воксельных моделей ----
 * Зал 4096×3072 (полутёмный, shade 6) с колонной и зеркалом в северной стене, ниша на востоке
 * с низким потолком (фонарь в ней выше потолка — проверка отсечения по потолку). Встроенные
 * модели под разными углами, полупрозрачная бочка, обычная бочка-«лицо» рядом с воксельной
 * (одного размера), спрайт типа 3 без модели (рисуется «лицом»). */
static int build_voxels(bn_world *w)
{
    static const bn_point hall[] = { {0,0},{1024,0},{3072,0},{4096,0},{4096,1024},{4096,2048},{4096,3072},{0,3072} };
    static const bn_point pillar[] = { {1792,1152},{2304,1152},{2304,1664},{1792,1664} };
    static const bn_point alcove[] = { {4096,1024},{5120,1024},{5120,2048},{4096,2048} };
    int32_t s;
    if ((s = bn_mb_begin_sector(w, -16384, 0)) < 0 || bn_mb_add_loop(w, hall, 8) || bn_mb_add_loop(w, pillar, 4)) return -1;
    set_planes(w, s, PIC_FLOOR, PIC_CEIL);
    set_wall_pics(w, s, 0, PIC_BRICK);
    set_wall_pics(w, s, 8, PIC_METAL);                                   /* колонна */
    if ((s = bn_mb_begin_sector(w, -8192, 0)) < 0 || bn_mb_add_loop(w, alcove, 4)) return -1;
    set_planes(w, s, PIC_CONCRETE, PIC_CEIL);
    set_wall_pics(w, s, 0, PIC_CONCRETE);
    int32_t amb = 0;
    if (bn_mb_link_portals(w, &amb) != 1 || amb != 0) return -1;        /* зал ↔ ниша */
    if (bn_world_rebuild_derived(w)) return -1;
    if (set_wall(w, 0, 1024, 0, 3072, 0, BN_WALL_BLOCK, PIC_MIRROR, 0, 0)) return -1;
    for (int32_t k = 0; k < 2; ++k) {                                    /* полутьма: свет ламп заметен */
        bn_sector *sec = &w->sectors[k];
        sec->floor.shade = sec->ceiling.shade = 6;
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) w->walls[i].shade = 6;
    }
    const uint32_t V = BN_SPR_TYPE_VOXEL, F = BN_SPR_TYPE_FACE;
    if (add_sprite_r(w, 700, 2400, 0, V, PIC_LAMP, 0, 32, 0, 0) ||
        add_sprite_r(w, 1200, 2200, 0, V, PIC_BARREL, 0, 32, 0, 0) ||
        add_sprite_r(w, 1500, 2550, 0, V, PIC_BARREL, 300, 32, 0, 0) ||
        add_sprite_r(w, 900, 1800, 0, F, PIC_BARREL, 0, 32, 0, 0) ||
        add_sprite_r(w, 2700, 2450, 0, V | BN_SPR_TRANS, PIC_BARREL, 100, 32, 0, 0) ||
        add_sprite_r(w, 2600, 1900, 0, V, BN_PIC_WEAPON_GRENADES, 0, 32, 0, 0) ||
        add_sprite_r(w, 3200, 2300, 0, V, BN_PIC_WEAPON_GRENADES, 256, 32, 0, 0) ||
        add_sprite_r(w, 2000, 2650, 0, V, BN_PIC_MEDKIT, 512, 32, 0, 0) ||
        add_sprite_r(w, 1650, 1400, 0, V, BN_PIC_MEDKIT, 128, 32, 0, 0) ||
        add_sprite_r(w, 3400, 1500, -2048, V, BN_PIC_KEY_RED, 1024, 32, 0, 0) ||
        add_sprite_r(w, 3650, 1650, -2048, V, BN_PIC_KEY_BLUE, 1300, 32, 0, 0) ||
        add_sprite_r(w, 3300, 700, 0, V, PIC_TREE, 0, 24, 0, 0) ||
        add_sprite_r(w, 600, 1000, 0, V, PIC_SENTRY, 512, 24, 0, 0) ||      /* без модели — «лицо» */
        add_sprite_r(w, 4650, 1500, 0, V, PIC_LAMP, 700, 40, 0, 0))         /* в нише, выше её потолка */
        return -1;
    w->start.x = 2048;
    w->start.y = 2950;
    w->start.z = -6144;
    w->start.ang = bn_angle_from_build(1536);
    w->start.sector = bn_updatesector(w, w->start.x, w->start.y, -1);
    return w->start.sector >= 0 ? 0 : -1;
}

int bn_testmap_build_zoo(bn_world *w);   /* testmap_zoo.c */
int bn_testmap_build_slice(bn_world *w); /* testmap_slice.c */
int bn_testmap_build_portals(bn_world *w); /* testmap_portals.c */

int bn_testmap_build(bn_world *w, bn_testmap_id id, int32_t param)
{
    bn_world_clear(w);
    int rc;
    switch (id) {
    case BN_TESTMAP_TESTBED: rc = build_testbed(w); break;
    case BN_TESTMAP_OVERLAP: rc = build_overlap(w); break;
    case BN_TESTMAP_GRID:    rc = build_grid(w, param); break;
    case BN_TESTMAP_SHOWCASE: rc = build_showcase(w); break;
    case BN_TESTMAP_TRAPS:   rc = build_traps(w); break;
    case BN_TESTMAP_ZOO:     rc = bn_testmap_build_zoo(w); break;
    case BN_TESTMAP_SLICE:   rc = bn_testmap_build_slice(w); break;
    case BN_TESTMAP_PORTALS: rc = bn_testmap_build_portals(w); break;
    case BN_TESTMAP_SPIRAL:  rc = build_spiral(w); break;
    case BN_TESTMAP_VOXELS:  rc = build_voxels(w); break;
    default:                 rc = -1; break;
    }
    if (rc) bn_world_clear(w);
    return rc;
}

int bn_testmap_parse(const char *name, bn_testmap_id *id, int32_t *param)
{
    *param = 0;
    if (!strcmp(name, "testbed")) { *id = BN_TESTMAP_TESTBED; return 0; }
    if (!strcmp(name, "overlap")) { *id = BN_TESTMAP_OVERLAP; return 0; }
    if (!strcmp(name, "showcase")) { *id = BN_TESTMAP_SHOWCASE; return 0; }
    if (!strcmp(name, "traps")) { *id = BN_TESTMAP_TRAPS; return 0; }
    if (!strcmp(name, "zoo")) { *id = BN_TESTMAP_ZOO; return 0; }
    if (!strcmp(name, "slice")) { *id = BN_TESTMAP_SLICE; return 0; }
    if (!strcmp(name, "portals")) { *id = BN_TESTMAP_PORTALS; return 0; }
    if (!strcmp(name, "spiral")) { *id = BN_TESTMAP_SPIRAL; return 0; }
    if (!strcmp(name, "voxels")) { *id = BN_TESTMAP_VOXELS; return 0; }
    if (!strncmp(name, "grid", 4)) {
        *id = BN_TESTMAP_GRID;
        *param = 16;
        if (name[4] == ':') {
            int32_t v = 0;
            const char *p = name + 5;
            if (!*p) return -1;
            for (; *p; ++p) {
                if (*p < '0' || *p > '9' || v > 1000) return -1;
                v = v * 10 + (*p - '0');
            }
            *param = v;
        } else if (name[4] != 0) {
            return -1;
        }
        return (*param >= 2 && *param <= 120) ? 0 : -1;
    }
    return -1;
}
