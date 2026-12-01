/*
 * sw8_hud.h — 2D-вывод поверх кадра SW8: аналог rotatesprite из Build (реализация своя).
 *
 * Источник — тайл (по столбцам) или другой кадр (по строкам): bn_sw8_src. Точка привязки
 * (x, y), масштаб и угол; координаты по умолчанию — «виртуальный экран» 320×200 в 16.16,
 * как HUD в Build (на 640×400 одна единица — 2 пикселя), с флагом BN_RS_NOSCALE — пиксели
 * кадра. Поворот учитывает непрямоугольный пиксель (кадр выводится в 4:3), поэтому круг
 * остаётся кругом при любом угле. У широкого кадра (ADR-0012, 426×240) пиксель квадратный, а
 * виртуальные 320×200 — область 4:3 по центру. Пиксель 255 прозрачен (кроме BN_RS_NOMASK).
 *
 * Наклон экрана (как TILE_TILT в Duke3D): 3D-вид рисуется в отдельный кадр, а потом
 * выводится в основной этим же блиттером с углом.
 */
#ifndef BN_SW8_HUD_H
#define BN_SW8_HUD_H

#include <stdint.h>
#include "sw8.h"
#include "sw8_tiles.h"
#include "sw8_pal.h"

#define BN_RS_TRANS     (1u << 0)   /* полупрозрачно: ⅓ источника */
#define BN_RS_TRANS_REV (1u << 1)   /* вместе с BN_RS_TRANS: ⅔ источника */
#define BN_RS_TOPLEFT   (1u << 2)   /* (x, y) — левый верхний угол, иначе центр (+ xoff/yoff тайла) */
#define BN_RS_NOSCALE   (1u << 3)   /* координаты и масштаб — в пикселях кадра */
#define BN_RS_NOMASK    (1u << 4)   /* рисовать и пиксели 255 */
#define BN_RS_XFLIP     (1u << 5)
#define BN_RS_NOSHADE   (1u << 6)   /* без таблицы теней (кадр-источник уже готов) */

typedef struct {
    const uint8_t *data;
    int32_t w, h;
    int32_t su, sv;          /* шаг в data по u и по v: тайл — (h, 1), кадр — (1, pitch) */
    int8_t  xoff, yoff;
} bn_sw8_src;

bn_sw8_src bn_sw8_src_tile(const bn_tile *t);
bn_sw8_src bn_sw8_src_frame(const bn_frame8 *f);

typedef struct { int32_t x1, y1, x2, y2; } bn_sw8_rect;   /* включительно, в пикселях кадра */

/* Нарисовать src в dst. scale_q16: 65536 — тексель = единица координат (виртуальная или
 * пиксель). ang — поворот по часовой стрелке. clip == NULL — весь кадр. */
void bn_sw8_rotatesprite(bn_frame8 *dst, const bn_sw8_src *src, const bn_paldata *pd,
                         int32_t x_q16, int32_t y_q16, int32_t scale_q16, bn_angle ang,
                         int32_t shade, int32_t pal, uint32_t flags, const bn_sw8_rect *clip);

#endif /* BN_SW8_HUD_H */
