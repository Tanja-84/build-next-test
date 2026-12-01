/*
 * sw8_pal.h — своя палитра Build-Next и таблицы SW8 (M3, spec v2 §8 «палитра»).
 *
 * Состав (как PALETTE.DAT + LOOKUP.DAT в Build, BUILD-REFERENCE §4.4–4.5, формат свой):
 *   - rgb[256]: 15 рамп по 16 оттенков (индекс r·16 + s, s = 0 — самый тёмный), 240–254 —
 *     fullbright (лампы, экраны, огонь: не темнеют), 255 — прозрачный (маркер, не выводится);
 *   - shade[32][256]: таблица теней. Тень s — цвет ×(32−s)/32 со сдвигом оттенка в холодную
 *     сторону («тёплый свет → холодная тень» бесплатно, через таблицу);
 *   - remap[n][256]: перекраски (`pal` у стен, полов, спрайтов): 0 — без перекраски, далее
 *     замена рамп (синий → красный, синий → зелёный) и тонировка (тревога, кислота, ночь, ч/б);
 *   - lookup[n][32][256] = shade[s][remap[p][c]] — готовая таблица для внутренних циклов;
 *   - transluc[fg][bg] ≈ ⅓·fg + ⅔·bg (прозрачность; «обратная» — transluc[bg][fg]).
 *
 * Генерация целочисленная и детерминированная (файл проверяется sim_purity): одинаковые
 * таблицы на native и wasm. tools/palgen сохраняет их в файл .bnpal для просмотра и ручной
 * правки; bn_pal_read читает такой файл обратно.
 */
#ifndef BN_SW8_PAL_H
#define BN_SW8_PAL_H

#include <stddef.h>
#include <stdint.h>
#include "core/bn_buf.h"
#include "render/palette.h"

#define BN_PAL_SHADES      32
#define BN_PAL_RAMPS       15
#define BN_PAL_RAMP_LEN    16
#define BN_PAL_FULLBRIGHT  240          /* 240..254 */
#define BN_PAL_TRANSPARENT 255
#define BN_PAL_MAXREMAPS   16

/* Рампы базовой палитры (индекс = рампа·16 + оттенок 0..15). */
enum {
    BN_RAMP_GRAY = 0, BN_RAMP_BRICK, BN_RAMP_SKIN, BN_RAMP_WOOD, BN_RAMP_KHAKI,
    BN_RAMP_GREEN, BN_RAMP_TEAL, BN_RAMP_SKY, BN_RAMP_STEEL, BN_RAMP_PURPLE,
    BN_RAMP_ORANGE, BN_RAMP_GOLD, BN_RAMP_CONCRETE, BN_RAMP_METAL, BN_RAMP_EARTH
};

/* Перекраски базового набора. */
enum {
    BN_REMAP_NONE = 0, BN_REMAP_BLUE_TO_RED, BN_REMAP_BLUE_TO_GREEN, BN_REMAP_RED_ALERT,
    BN_REMAP_ACID, BN_REMAP_NIGHT, BN_REMAP_GRAY, BN_REMAP_COUNT
};

typedef struct {
    bn_palette pal;
    int32_t    nremaps;
    uint8_t    shade[BN_PAL_SHADES][256];
    uint8_t    remap[BN_PAL_MAXREMAPS][256];
    uint8_t    lookup[BN_PAL_MAXREMAPS][BN_PAL_SHADES][256];
    uint8_t    transluc[256][256];
} bn_paldata;

static inline uint8_t bn_pal_index(int32_t ramp, int32_t s)
{
    if (s < 0) s = 0;
    if (s > BN_PAL_RAMP_LEN - 1) s = BN_PAL_RAMP_LEN - 1;
    return (uint8_t)(ramp * BN_PAL_RAMP_LEN + s);
}

/* Таблица для (pal, shade): pal берётся по модулю числа перекрасок, shade зажимается. */
static inline const uint8_t *bn_pal_lookup(const bn_paldata *pd, int32_t pal, int32_t shade)
{
    if (shade < 0) shade = 0;
    if (shade > BN_PAL_SHADES - 1) shade = BN_PAL_SHADES - 1;
    return pd->lookup[(uint32_t)pal % (uint32_t)pd->nremaps][shade];
}

/* Базовая палитра Build-Next и все таблицы. pd ≈ 400 КБ — держите в куче или static. */
void bn_pal_make_base(bn_paldata *pd);

/* Ближайший цвет палитры среди индексов [0, limit) (взвешенное «redmean»-расстояние). */
uint8_t bn_pal_nearest(const bn_palette *p, int32_t r, int32_t g, int32_t b, int32_t limit);

/* Пересобрать lookup из shade и remap (после загрузки или ручной правки). */
void bn_pal_build_lookup(bn_paldata *pd);

/* Файл .bnpal (little-endian): "BNPAL\0\0\0", u32 версия (1), u32 число теней (32),
 * u32 число перекрасок, rgb[256][3], shade[32][256], remap[n][256], transluc[256][256]. */
void bn_pal_write(const bn_paldata *pd, bn_wbuf *out);
int  bn_pal_read(bn_paldata *pd, const void *data, size_t size);   /* 0 — успех */

#endif /* BN_SW8_PAL_H */
