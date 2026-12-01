/*
 * palette.h — палитра на 256 цветов (RGB8) и тестовая палитра M0.
 * Своя палитра с рампами тени — задача M3 (tools/palgen). Пока используется
 * процедурная тестовая: 15 рамп по 16 оттенков и служебные цвета.
 */
#ifndef BN_PALETTE_H
#define BN_PALETTE_H

#include <stdint.h>

typedef struct {
    uint8_t rgb[256][3];
} bn_palette;

#define BN_COLOR_TRANSPARENT 255   /* как в Build: индекс 255 — прозрачный */

/* Индексы служебных цветов тестовой палитры. */
enum {
    BN_TC_BLACK  = 0,
    BN_TC_WHITE  = 15,
    BN_TC_RAMP_GRAY = 0,     /* рампа r: индексы r*16 .. r*16+15 (тёмный → светлый) */
    BN_TC_RAMPS  = 15,
    BN_TC_ACCENT = 240,      /* 240..254 — яркие «fullbright» акценты */
};

void bn_palette_make_test(bn_palette *p);

#endif /* BN_PALETTE_H */
