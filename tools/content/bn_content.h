/*
 * bn_content.h — библиотека конвейера контента (M6, spec v2 §7 M6): картинки TGA, модели
 * OBJ/MTL и «запекание» 3D-модели в кадры спрайта. Её используют tools/tilepack,
 * tools/spritebake и тесты.
 *
 * Всё целочисленное (каталог проверяется sim_purity, как симуляция): числа из текста OBJ и
 * MTL разбираются своим парсером в фиксированную точку Q16, повороты — по таблице синусов
 * движка, растеризация — целыми рёберными функциями. Поэтому одна и та же модель даёт
 * побайтно одинаковые тайлы на native и wasm (эталон в tests/unit/test_content.c).
 *
 * Свой код (ADR-0001): форматы TGA и OBJ/MTL — открытые описания, ничего не скопировано.
 */
#ifndef BN_CONTENT_H
#define BN_CONTENT_H

#include <stddef.h>
#include <stdint.h>
#include "core/bn_buf.h"
#include "render/palette.h"
#include "render/sw8/sw8_tiles.h"

/* ---- картинки TGA (несжатые и RLE: с палитрой 8 бит, полноцветные 24/32 бита) ---- */

typedef struct {
    int32_t  w, h;
    uint8_t *rgba;           /* w·h·4, строки сверху вниз */
    uint8_t *index;          /* w·h индексов (картинка с палитрой), иначе NULL */
    uint8_t  cmap[256][3];   /* палитра картинки (index != NULL) */
    int32_t  ncmap;
} bn_image;

int  bn_tga_read(bn_image *img, const void *data, size_t size, char *err, size_t errlen);
void bn_image_free(bn_image *img);
/* TGA с палитрой (тип 1, 8 бит, строки сверху вниз) в цветах pal; индекс 255 — пурпур
 * (255, 0, 255) — прозрачный. Такой файл можно доводить вручную в редакторе с палитрой. */
void bn_tga_write_indexed(bn_wbuf *out, const uint8_t *index, int32_t w, int32_t h, const bn_palette *pal);

/* Картинка → индексы pal (w·h, строки сверху вниз):
 *   - с палитрой, совпадающей с pal, — как есть;
 *   - с другой палитрой или полноцветная — ближайший цвет среди [0, limit) (limit 240 —
 *     без fullbright, 255 — с ними); альфа < 128 и пурпур (255, 0, 255) — прозрачный 255. */
void bn_image_to_indices(const bn_image *img, const bn_palette *pal, int32_t limit, uint8_t *out);

/* Индексы (w·h, строки сверху вниз) → тайл (по столбцам, стороны — степени двойки ≤ 1024).
 * pad = 0: размеры обязаны быть степенями двойки (текстуры повторяются); pad = 1 (спрайт):
 * дополнить прозрачным сверху и поровну по бокам — низ и середина остаются на месте.
 * Память t->data выделяется (free). 0 — успех. */
int  bn_tile_from_indices(bn_tile *t, const uint8_t *idx, int32_t w, int32_t h, int pad, char *err, size_t errlen);
/* Тайл → индексы (w·h, строки сверху вниз); out — (1 << wlog)·(1 << hlog) байт. */
void bn_tile_to_indices(const bn_tile *t, uint8_t *out);

/* ---- модели OBJ/MTL ---- */

#define BN_MODEL_MATS 64

typedef struct { int64_t x, y, z; } bn_v3;          /* Q16 */

typedef struct {
    char    name[48];
    uint8_t r, g, b;         /* Kd · 255 */
    int32_t ramp;            /* рампа палитры (bn_ramp в MTL), −1 — подобрать по цвету */
    int32_t fullbright;      /* светится сам (bn_fullbright 1 или Ke ≠ 0): без тени */
} bn_material;

typedef struct { int32_t v[3]; int32_t mat; } bn_tri;

typedef struct {
    bn_v3      *verts;
    int32_t     nverts, capv;
    bn_tri     *tris;
    int32_t     ntris, capt;
    bn_material mats[BN_MODEL_MATS];
    int32_t     nmats;
} bn_model;

void bn_model_init(bn_model *m);
void bn_model_free(bn_model *m);
/* OBJ: v, f (многоугольники — веером, индексы вида a, a/b, a/b/c, a//c, отрицательные),
 * usemtl, o/g. object != NULL — только грани этого объекта или группы. 0 — успех. */
int  bn_obj_parse(bn_model *m, const char *text, size_t len, const char *object, char *err, size_t errlen);
/* MTL: newmtl, Kd, Ke; расширения Build-Next: `bn_ramp NAME` (GRAY, BRICK, … — рампа
 * палитры) и `bn_fullbright 1`. Порядок с OBJ любой: материалы связываются по имени. */
int  bn_mtl_parse(bn_model *m, const char *text, size_t len, char *err, size_t errlen);
/* Десятичное число (знак, точка, экспонента) → Q16 с округлением; без float. 0 — успех. */
int  bn_parse_q16(const char *s, const char **end, int64_t *out);
/* Имя рампы (без учёта регистра) → номер, −1 — нет такой. */
int32_t bn_ramp_by_name(const char *name);

/* ---- запекание спрайта ---- */

typedef struct {
    int32_t  views;          /* 1 (один кадр), 5 (BN_TILE_ROT5) или 8 (BN_TILE_ROT8) */
    int32_t  size;           /* высота кадра, пиксели (степень двойки) */
    int64_t  scale_q16;      /* единиц модели на пиксель (Q16); 0 — подобрать по высоте модели */
    int32_t  outline;        /* обвести силуэт самым тёмным цветом */
    int32_t  ambient;        /* рассеянный свет 0..256 (по умолчанию 96) */
    int32_t  front;          /* куда смотрит модель: 0 — −Z (как экспорт Blender), 1 — +Z, 2 — +X, 3 — −X */
} bn_bake_opts;

void bn_bake_defaults(bn_bake_opts *o);
/* Общий масштаб для нескольких поз (чтобы кадры совпадали по размеру): максимум по моделям. */
int64_t bn_bake_auto_scale(const bn_model *const *models, int32_t n, int32_t size);
/* Кадры спрайта: out[0..views) — анфас, затем по часовой стрелке (вид сверху) через 45°;
 * для ROT5 кадр 2 — правый бок, кадры 5..7 движок получает отражением. Ширина — общая для
 * всех кадров степень двойки. t->data выделяется (free). 0 — успех. */
int  bn_bake(const bn_model *m, const bn_bake_opts *o, const bn_palette *pal, bn_tile *out, char *err, size_t errlen);

/* ---- файлы ---- */

/* Весь файл (с нулём в конце: текст можно читать как строку); NULL — ошибка. free. */
uint8_t *bn_file_read(const char *path, size_t *size);
int      bn_file_write(const char *path, const void *data, size_t size);   /* 0 — успех */
/* Каталог файла с разделителем на конце ("" — текущий). */
void     bn_path_dir(const char *path, char *out, size_t cap);

#endif /* BN_CONTENT_H */
