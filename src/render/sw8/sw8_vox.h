/*
 * sw8_vox.h — воксельные модели (M9.6, ADR-0014).
 *
 * Модель — плотная сетка индексов палитры до BN_VOX_MAXDIM по каждой оси (BN_VOX_EMPTY —
 * пусто). Оси модели: X — вперёд (в сторону ang спрайта), Y — вправо, Z — вверх (z = 0 — низ).
 * Точка привязки (pivx, pivy, в вокселях Q8) ставится в (x, y) спрайта, низ модели — в z
 * спрайта. Воксель — как тексель спрайта: xrepeat/4 единиц по X и Y, yrepeat·4 Z-единиц по Z.
 *
 * Набор моделей (bn_voxset) привязывает модели к тайлам: спрайт типа BN_SPR_TYPE_VOXEL рисует
 * модель своего picnum (как tiletovox в Build), без модели — картинку тайла «лицом».
 *
 * Грань вокселя: нормаль по оси a (0 — X, 1 — Y, 2 — Z) со знаком; оси грани u = (a + 1) % 3,
 * v = (a + 2) % 3 (по возрастанию координат модели). Затенение углов (AO): у угла (iu, iv) грани —
 * соседи в слое за гранью: две стороны и угол; уровень 0..3 (3 — открыто), обе стороны заняты —
 * 0 (Lysenko, «Ambient occlusion for Minecraft-like worlds», 2013). Углы — ao[iu + 2·iv].
 *
 * Код целочисленный (проверяется sim_purity): SW8 и сетка GPU одинаковы на native и wasm.
 */
#ifndef BN_SW8_VOX_H
#define BN_SW8_VOX_H

#include <stddef.h>
#include <stdint.h>
#include "core/bn_buf.h"
#include "render/palette.h"

#define BN_VOX_MAXDIM     128
#define BN_VOX_EMPTY      255
#define BN_VOX_MAXMODELS  256
#define BN_VOX_TILES      4096        /* = BN_TILES_MAX (sw8_tiles.h) */

/* Грани: +X, −X, +Y, −Y, +Z (верх), −Z (низ) */
enum { BN_VOX_PX = 0, BN_VOX_NX, BN_VOX_PY, BN_VOX_NY, BN_VOX_PZ, BN_VOX_NZ };

/* Тень грани (строки таблицы теней, ADR-0014): верх светлее, бока по X и Y различимы, низ темнее */
#define BN_VOX_FACE_SHADE_PX 2
#define BN_VOX_FACE_SHADE_PY 4
#define BN_VOX_FACE_SHADE_PZ 0
#define BN_VOX_FACE_SHADE_NZ 6
/* AO: строки тени на уровень затенения (3 − ao) */
#define BN_VOX_AO_SHADE 2

typedef struct {
    int32_t  sx, sy, sz;          /* размеры, 1..BN_VOX_MAXDIM */
    int32_t  pivx_q8, pivy_q8;    /* точка привязки в вокселях, Q8 */
    uint8_t *data;                /* data[(x·sy + y)·sz + z] */
    /* Расстояние Чебышёва до ближайшего полного вокселя (0 — полный, не больше BN_VOX_DISTCAP):
     * куб клеток с полуразмером d − 1 вокруг клетки пуст — луч SW8 перепрыгивает его. Считается
     * bn_voxmodel_prepare (набор — при добавлении модели); NULL — без прыжков. */
    uint8_t *dist;
} bn_voxmodel;

#define BN_VOX_DISTCAP 8

typedef struct bn_voxset {
    int32_t     count;
    bn_voxmodel models[BN_VOX_MAXMODELS];
    int16_t     of_tile[BN_VOX_TILES];   /* тайл → модель, −1 — нет */
    uint32_t    gen;                     /* растёт при каждом изменении набора (GPU пересобирает сетки) */
} bn_voxset;

/* ---- модель ---- */
int  bn_voxmodel_init(bn_voxmodel *m, int32_t sx, int32_t sy, int32_t sz);   /* пустая; привязка — центр основания */
void bn_voxmodel_free(bn_voxmodel *m);
/* Карта расстояний (dist) — после того как модель заполнена. 0 — успех. */
int  bn_voxmodel_prepare(bn_voxmodel *m);

static inline int bn_vox_inside(const bn_voxmodel *m, int32_t x, int32_t y, int32_t z)
{
    return (uint32_t)x < (uint32_t)m->sx && (uint32_t)y < (uint32_t)m->sy && (uint32_t)z < (uint32_t)m->sz;
}
static inline uint8_t bn_vox_get(const bn_voxmodel *m, int32_t x, int32_t y, int32_t z)
{
    return bn_vox_inside(m, x, y, z) ? m->data[((size_t)x * (size_t)m->sy + (size_t)y) * (size_t)m->sz + (size_t)z]
                                     : BN_VOX_EMPTY;
}
static inline int bn_vox_filled(const bn_voxmodel *m, int32_t x, int32_t y, int32_t z)
{
    return bn_vox_get(m, x, y, z) != BN_VOX_EMPTY;
}
static inline void bn_vox_set(bn_voxmodel *m, int32_t x, int32_t y, int32_t z, uint8_t c)
{
    if (bn_vox_inside(m, x, y, z)) m->data[((size_t)x * (size_t)m->sy + (size_t)y) * (size_t)m->sz + (size_t)z] = c;
}

/* Оси грани: нормаль a, знак s (±1), оси u и v (см. шапку). */
static inline void bn_vox_face_axes(int32_t face, int32_t *a, int32_t *s, int32_t *u, int32_t *v)
{
    *a = face >> 1;
    *s = (face & 1) ? -1 : 1;
    *u = (*a + 1) % 3;
    *v = (*a + 2) % 3;
}
/* Тень грани в строках таблицы (BN_VOX_FACE_SHADE_*) */
static inline int32_t bn_vox_face_shade(int32_t face)
{
    switch (face) {
    case BN_VOX_PX: case BN_VOX_NX: return BN_VOX_FACE_SHADE_PX;
    case BN_VOX_PY: case BN_VOX_NY: return BN_VOX_FACE_SHADE_PY;
    case BN_VOX_PZ: return BN_VOX_FACE_SHADE_PZ;
    default: return BN_VOX_FACE_SHADE_NZ;
    }
}
/* Грань face вокселя (x, y, z) открыта: воксель полный, сосед по нормали пуст (или вне модели). */
int  bn_vox_face_open(const bn_voxmodel *m, int32_t x, int32_t y, int32_t z, int32_t face);
/* AO четырёх углов грани: ao[iu + 2·iv], 0..3. */
void bn_vox_face_ao(const bn_voxmodel *m, int32_t x, int32_t y, int32_t z, int32_t face, uint8_t ao[4]);
/* Добавка тени AO в точке грани (u, v — доли грани, Q16 0..65536): билинейно по углам,
 * (3 − ao)·BN_VOX_AO_SHADE строк, с округлением. Так же считает шейдер GPU. */
int32_t bn_vox_ao_shade(const uint8_t ao[4], int32_t u_q16, int32_t v_q16);

/* ---- набор ---- */
void bn_voxset_init(bn_voxset *vs);
void bn_voxset_free(bn_voxset *vs);
/* Забрать модель в набор (m обнуляется; карта расстояний — здесь же): номер или −1. */
int32_t bn_voxset_add(bn_voxset *vs, bn_voxmodel *m);
/* Привязать модель к тайлу (−1 — отвязать). 0 — успех. */
int  bn_voxset_bind(bn_voxset *vs, int32_t tile, int32_t model);
static inline const bn_voxmodel *bn_voxset_model(const bn_voxset *vs, int32_t picnum)
{
    if (!vs || picnum < 0 || picnum >= BN_VOX_TILES) return NULL;
    const int32_t k = vs->of_tile[picnum];
    return k >= 0 && k < vs->count ? &vs->models[k] : NULL;
}
static inline int32_t bn_voxset_index(const bn_voxset *vs, int32_t picnum)
{
    if (!vs || picnum < 0 || picnum >= BN_VOX_TILES) return -1;
    const int32_t k = vs->of_tile[picnum];
    return k >= 0 && k < vs->count ? k : -1;
}

/* Встроенные модели (генерируются кодом, ADR-0001), привязаны к тайлам своих предметов:
 * фонарь, бочка, дерево, аптечка, ящик гранат, ключи. 0 — успех. */
int  bn_voxset_make_builtin(bn_voxset *vs);

/* ---- файлы ----
 * KVX (Ken Silverman, SLAB6; BUILD-REFERENCE §4.7): первый уровень детализации; ось Z файла —
 * вниз (переворачивается), привязка X, Y — из файла (zpivot не используется: низ модели — в z
 * спрайта); палитра файла (6 бит) → ближайшие цвета pal (fullbright — только в fullbright).
 * MagicaVoxel .vox: первая модель (SIZE + XYZI), палитра RGBA обязательна; оси как в файле,
 * привязка — центр основания. Формат определяется по сигнатуре «VOX ». 0 — успех, иначе текст в err. */
int  bn_vox_read(const void *data, size_t size, const bn_palette *pal, bn_voxmodel *out, char *err, size_t errlen);
int  bn_vox_read_kvx(const void *data, size_t size, const bn_palette *pal, bn_voxmodel *out, char *err, size_t errlen);
int  bn_vox_read_magica(const void *data, size_t size, const bn_palette *pal, bn_voxmodel *out, char *err, size_t errlen);
/* Запись (палитра pal — наша): для проверок и конвертеров. 0 — успех. */
int  bn_vox_write_kvx(const bn_voxmodel *m, const bn_palette *pal, bn_wbuf *out);
int  bn_vox_write_magica(const bn_voxmodel *m, const bn_palette *pal, bn_wbuf *out);

#endif /* BN_SW8_VOX_H */
