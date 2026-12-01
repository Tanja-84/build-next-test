/*
 * bn_world.h — модель мира Build-Next (spec v2 §3.3, ADR-0002, -0004, -0006).
 *
 * По смыслу совпадает с Build (секторы, стены, спрайты, теги, флаги cstat). Отличия:
 * индексы int32, углы BAM (uint32), панорамирование 8.8, порталы с целочисленной
 * трансформацией. Код целочисленный: директория проверяется тестом sim_purity.
 *
 * Состояние мира (массивы sectors/walls/sprites/portals, списки спрайтов, start) —
 * часть состояния симуляции. Производные данные (wall_sect, bbox, сетка) считаются
 * функцией bn_world_rebuild_derived() и не сериализуются.
 *
 * Инварианты — HANDBOOK §6. Проверка — bn_map_validate() (bn_map_validate.h).
 */
#ifndef BN_WORLD_H
#define BN_WORLD_H

#include <stdint.h>
#include "core/bn_angle.h"

/* Лимиты — параметры сборки (EDuke32 v8: 4096 / 16384 / 16384, Duke3D: 1024 / 8192 / 4096). */
#define BN_MAXSECTORS  16384
#define BN_MAXWALLS    65536
#define BN_MAXSPRITES  65536
#define BN_MAXPORTALS  4096
#define BN_MAXSTATUS   1024
#define BN_STAT_FREE   BN_MAXSTATUS          /* список свободных слотов спрайтов */

/* Безопасный диапазон координат: внутри него int64-произведения не переполняются.
 * Рекомендуемый (как в редакторе Build) — ±BN_WORLD_EXTENT из core/bn_fixed.h. */
#define BN_COORD_HARD_LIMIT (1 << 24)

typedef int32_t bn_coord;   /* X/Y — единицы Build; Z — единицы Build ×16, ось вниз */

/* ceiling/floor stat (совместимо с ceilingstat/floorstat Build) */
#define BN_PLANE_PARALLAX     (1u << 0)
#define BN_PLANE_SLOPED       (1u << 1)
#define BN_PLANE_SWAPXY       (1u << 2)
#define BN_PLANE_DOUBLE       (1u << 3)
#define BN_PLANE_XFLIP        (1u << 4)
#define BN_PLANE_YFLIP        (1u << 5)
#define BN_PLANE_ALIGN        (1u << 6)

/* wall.cstat (совместимо с Build) */
#define BN_WALL_BLOCK         (1u << 0)
#define BN_WALL_BOTTOM_SWAP   (1u << 1)
#define BN_WALL_ALIGN_BOTTOM  (1u << 2)
#define BN_WALL_XFLIP         (1u << 3)
#define BN_WALL_MASKED        (1u << 4)
#define BN_WALL_ONEWAY        (1u << 5)
#define BN_WALL_HITSCAN       (1u << 6)
#define BN_WALL_TRANS         (1u << 7)
#define BN_WALL_YFLIP         (1u << 8)
#define BN_WALL_TRANS_REV     (1u << 9)

/* sprite.cstat (совместимо с Build) */
#define BN_SPR_BLOCK          (1u << 0)
#define BN_SPR_TRANS          (1u << 1)
#define BN_SPR_XFLIP          (1u << 2)
#define BN_SPR_YFLIP          (1u << 3)
#define BN_SPR_TYPE_MASK      (3u << 4)
#define BN_SPR_TYPE_FACE      (0u << 4)
#define BN_SPR_TYPE_WALL      (1u << 4)
#define BN_SPR_TYPE_FLOOR     (2u << 4)
#define BN_SPR_TYPE_VOXEL     (3u << 4)     /* M9.6 (ADR-0014): модель вокселей тайла picnum */
#define BN_SPR_ONESIDED       (1u << 6)
#define BN_SPR_CENTER         (1u << 7)
#define BN_SPR_HITSCAN        (1u << 8)
#define BN_SPR_TRANS_REV      (1u << 9)
#define BN_SPR_INVISIBLE      (1u << 15)

typedef struct {
    bn_coord z;          /* высота у первой стены сектора */
    int16_t  heinum;     /* наклон rise/run: 4096 = 45° (действует при BN_PLANE_SLOPED) */
    uint16_t stat;
    int32_t  picnum;
    int8_t   shade;
    uint8_t  pal;
    uint16_t xpan, ypan; /* 8.8 */
    int32_t  portal;     /* TROR (M8): индекс в portals[] или -1 */
} bn_plane;

typedef struct {
    int32_t  wallptr, wallnum;
    bn_plane ceiling, floor;
    uint8_t  visibility;
    uint8_t  flags;
    int16_t  lotag, hitag;
    int32_t  extra;
} bn_sector;

typedef struct {
    bn_coord x, y;                   /* начальная точка; конец = walls[point2] */
    int32_t  point2, nextwall, nextsector;
    uint16_t cstat;
    int32_t  picnum, overpicnum;
    int8_t   shade;
    uint8_t  pal, xrepeat, yrepeat;
    uint16_t xpan, ypan;             /* 8.8 */
    int32_t  portal;                 /* неевклидов стеновой портал (M8) или -1 */
    int16_t  lotag, hitag;
    int32_t  extra;
} bn_wall;

typedef struct {
    bn_coord x, y, z;
    uint16_t cstat;
    int32_t  picnum;
    int8_t   shade;
    uint8_t  pal, clipdist, xrepeat, yrepeat;
    int8_t   xoffset, yoffset;
    int32_t  sectnum;
    int16_t  statnum;                /* BN_STAT_FREE — слот свободен */
    bn_angle ang;
    int32_t  owner;
    int32_t  xvel, yvel, zvel;
    int16_t  lotag, hitag;
    int32_t  extra;
} bn_sprite;

typedef struct {                     /* M8; в M1 только хранится и сериализуется */
    int32_t  dst_sector, dst_wall;
    bn_coord dx, dy, dz;
    bn_angle rot;
    uint16_t flags;
} bn_portal;

typedef struct {
    bn_coord x, y, z;
    bn_angle ang;
    int32_t  sector;
} bn_spawn;

typedef struct { bn_coord x0, y0, x1, y1; } bn_bbox;   /* включительно */

typedef struct bn_world {
    int32_t    numsectors, numwalls, numportals;
    bn_spawn   start;
    bn_sector *sectors;     /* [BN_MAXSECTORS] */
    bn_wall   *walls;       /* [BN_MAXWALLS]   */
    bn_sprite *sprites;     /* [BN_MAXSPRITES] */
    bn_portal *portals;     /* [BN_MAXPORTALS] */

    /* Списки спрайтов (как headspritesect/headspritestat в Build), часть состояния. */
    int32_t   *head_sect;   /* [BN_MAXSECTORS] */
    int32_t   *head_stat;   /* [BN_MAXSTATUS + 1], последний — свободные слоты */
    int32_t   *prev_sect, *next_sect, *prev_stat, *next_stat;   /* [BN_MAXSPRITES] */
    int32_t    sprites_used;
    int32_t    sprite_hiwater;   /* 1 + наибольший когда-либо занятый индекс */

    /* Производные данные (bn_world_rebuild_derived). */
    int32_t   *wall_sect;   /* [BN_MAXWALLS] стена → сектор */
    bn_bbox   *sect_bbox;   /* [BN_MAXSECTORS] */
    bn_bbox   *sect_reach;  /* [BN_MAXSECTORS] куда сектор может дойти (≥ bbox): по ним строится сетка */
    bn_bbox    map_bbox;
    int32_t    grid_n;      /* сетка grid_n × grid_n поверх map_bbox */
    int32_t    grid_cell;   /* размер ячейки в единицах мира */
    int32_t   *grid_start;  /* [grid_n*grid_n + 1] — CSR */
    int32_t   *grid_items;  /* секторы по возрастанию индекса */
    int32_t    derived_ok;
} bn_world;

/* ---- жизненный цикл ---- */
bn_world *bn_world_create(void);            /* NULL при нехватке памяти */
void      bn_world_destroy(bn_world *w);
void      bn_world_clear(bn_world *w);      /* пустой мир, все слоты спрайтов свободны */

/* ---- спрайты (аналог insertsprite/deletesprite/changespritesect/changespritestat) ---- */
int32_t bn_sprite_insert(bn_world *w, int32_t sectnum, int16_t statnum);  /* индекс или -1 */
int     bn_sprite_delete(bn_world *w, int32_t i);                         /* 0 — успех */
int     bn_sprite_change_sect(bn_world *w, int32_t i, int32_t sectnum);
int     bn_sprite_change_stat(bn_world *w, int32_t i, int16_t statnum);
/* Сдвинуть спрайт и пересчитать сектор (2D, с подсказкой — текущим сектором).
 * -1, если точка вне карты (спрайт не двигается). */
int     bn_sprite_set_pos(bn_world *w, int32_t i, bn_coord x, bn_coord y, bn_coord z);
static inline int bn_sprite_is_used(const bn_world *w, int32_t i)
{
    return i >= 0 && i < BN_MAXSPRITES && w->sprites[i].statnum != BN_STAT_FREE;
}
/* Перестроить списки по массиву sprites[0..n-1] (загрузка карты): спрайты 0..n-1
 * заняты, остальные свободны. 0 — успех, -1 — неверный sectnum или statnum. */
int     bn_world_relink_sprites(bn_world *w, int32_t n);
/* После перестройки секторов (редактор, M7): новый сектор каждого занятого спрайта —
 * newsect[старый sectnum]; −1 — удалить спрайт, −2 — найти по положению (bn_updatesector,
 * нужны производные данные; не нашёлся — удалить). Индексы спрайтов не меняются.
 * Возвращает число удалённых спрайтов. */
int32_t bn_world_resector_sprites(bn_world *w, const int32_t *newsect, int32_t old_numsectors);
/* Полная проверка целостности списков (тесты, debug). 0 — всё в порядке. */
int     bn_world_check_lists(const bn_world *w);

/* Обход: for (int32_t i = w->head_sect[s]; i >= 0; i = w->next_sect[i]) … */

/* Полная копия мира src в dst (оба созданы bn_world_create): секторы, стены, спрайты, списки,
 * старт; производные данные пересчитываются. Повтор (replay) и перезапуск уровня берут
 * свежую копию карты. 0 — успех. */
int     bn_world_copy(bn_world *dst, const bn_world *src);

/* FNV-1a всего состояния мира: секторы, стены, занятые спрайты и порядок их списков
 * (M5: эффекты меняют мир, поэтому он входит в хэш симуляции). Производные данные не
 * входят. Поля хэшируются явно — паддинг и порядок байтов не влияют. */
uint64_t bn_world_hash(uint64_t h, const bn_world *w);

#endif /* BN_WORLD_H */
