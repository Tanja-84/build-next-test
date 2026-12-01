/*
 * sw8_tiles.h — набор тайлов (текстур и спрайтов) SW8.
 *
 * Тайл хранится по столбцам, как в ART (BUILD-REFERENCE §4.2): пиксель (u, v) лежит в
 * data[(u << hlog) | v]. Стороны — степени двойки, поэтому повтор считается маской.
 * Индекс 255 — прозрачный (маски, спрайты).
 *
 * Метаданные — аналог picanm Build: смещение точки привязки спрайта (xoff, yoff) и флаги:
 *   BN_TILE_ROT5   — тайл и следующие 4 — кадры «8 направлений» (5 кадров + отражение);
 *   BN_TILE_ROT8   — тайл и следующие 7 — все 8 направлений (несимметричные модели, M6);
 *   BN_TILE_MIRROR — стена с этим тайлом рисуется как зеркало (как MIRROR в Duke3D);
 *   BN_TILE_MASKED — в тайле есть прозрачные пиксели (справочно).
 *
 * Базовый набор генерируется процедурно и детерминированно в цветах базовой палитры
 * (sw8_pal.h); номера закреплены в BN_PIC_*: карты и тесты ссылаются на них. Поверх него во
 * время работы загружаются пакеты BNTILES (M6, docs/formats/BNTILES.md): они заменяют или
 * добавляют тайлы с любыми номерами до BN_TILES_MAX — свой арт и моды без пересборки.
 * Делают пакеты tools/tilepack (картинки TGA) и tools/spritebake (3D-модели OBJ).
 */
#ifndef BN_SW8_TILES_H
#define BN_SW8_TILES_H

#include <stddef.h>
#include <stdint.h>
#include "sw8_pal.h"
#include "core/bn_buf.h"
#include "core/bn_angle.h"
#include "world/bn_pics.h"

#define BN_TILES_MAX       4096       /* как MAXTILES Build по порядку величины (BUILD-REFERENCE §4.2) */
#define BN_TILE_LOG_MAX    10         /* сторона тайла ≤ 1024 */
#define BN_TILE_PACKS_MAX  16

#define BN_TILE_ROT5   (1u << 0)
#define BN_TILE_MIRROR (1u << 1)
#define BN_TILE_MASKED (1u << 2)
#define BN_TILE_ROT8   (1u << 3)

/* Номера тайлов (BN_PIC_*) — в world/bn_pics.h: их используют и карты, и игра. */

typedef struct {
    uint8_t  wlog, hlog;     /* ширина = 1 << wlog, высота = 1 << hlog */
    uint16_t flags;          /* BN_TILE_* */
    int8_t   xoff, yoff;     /* смещение точки привязки спрайта, пиксели тайла */
    uint8_t *data;           /* по столбцам */
} bn_tile;

typedef struct {
    int32_t  count;
    bn_tile  tiles[BN_TILES_MAX];
    uint8_t *storage;                     /* базовый набор */
    int32_t  npacks;
    uint8_t *packs[BN_TILE_PACKS_MAX];    /* пиксели загруженных пакетов */
    /* M9.6 (ADR-0014): воксельные модели тайлов (спрайт типа 3) — набор не принадлежит
     * тайлам (его хранит приложение); NULL — моделей нет, спрайт типа 3 рисуется «лицом» */
    const struct bn_voxset *vox;
} bn_tileset;

/* Тестовые тайлы (номера BN_PIC_*). 0 — успех. */
int  bn_tileset_make_test(bn_tileset *ts);
/* Кадр «8 направлений» для тайла ROT5: угол от спрайта к камере view и направление
 * спрайта ang → номер кадра 0..4 (0 — анфас, 2 — профиль, 4 — спина), *flip — отразить. */
static inline int32_t bn_tile_rot_frame(bn_angle view, bn_angle ang, int *flip)
{
    uint32_t k = ((uint32_t)(view - ang) + 0x10000000u) >> 29;
    *flip = k > 4;
    return (int32_t)(k > 4 ? 8 - k : k);
}
/* ROT8: номер кадра 0..7 без отражения (0 — анфас, 4 — спина). */
static inline int32_t bn_tile_rot_frame8(bn_angle view, bn_angle ang)
{
    return (int32_t)(((uint32_t)(view - ang) + 0x10000000u) >> 29);
}
void bn_tileset_free(bn_tileset *ts);

/* Пакет BNTILES поверх набора: тайлы [first, first + count) с флагом «есть» заменяются или
 * добавляются (пропуски до first заполняются тайлом BN_PIC_TEST_F — «нет арта»). Всё или
 * ничего: при ошибке набор не меняется, текст — в err. 0 — успех. */
int  bn_tileset_load_pack(bn_tileset *ts, const void *data, size_t size, char *err, size_t errlen);
/* Записать тайлы в пакет: tiles[i] — номер first + i; data == NULL — тайла в пакете нет. */
int  bn_tilepack_write(const bn_tile *tiles, int32_t first, int32_t count, bn_wbuf *out);

static inline const bn_tile *bn_tileset_get(const bn_tileset *ts, int32_t picnum)
{
    return &ts->tiles[(uint32_t)picnum % (uint32_t)ts->count];
}

#endif /* BN_SW8_TILES_H */
