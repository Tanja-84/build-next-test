/*
 * sw8.h — 8-битный кадр программного рендера (ADR-0005).
 * Кадр — массив индексов палитры. Строка 0 — верх экрана. Как кадр выводится — по его форме
 * (ADR-0012, bn_frame_wide в render/vis/bn_camera.h): не шире 16:10 — растягивается до 4:3
 * (пиксель 1:1,2 у 640×400), шире — квадратный пиксель (426×240 → 16:9).
 */
#ifndef BN_SW8_H
#define BN_SW8_H

#include <stdint.h>

/* ADR-0012: кадр игры по умолчанию — 426×240 (16:9, квадратный пиксель; 1920×1080 / 4,5).
 * Классический 640×400 (вывод 4:3, пиксель 1:1,2) — редактор, эталоны M2–M9.4, --frame 640x400. */
#define BN_SW8_DEFAULT_W 426
#define BN_SW8_DEFAULT_H 240
#define BN_SW8_CLASSIC_W 640
#define BN_SW8_CLASSIC_H 400

typedef struct {
    uint8_t *pixels;
    int32_t  width;
    int32_t  height;
    int32_t  pitch;     /* байт на строку */
} bn_frame8;

/* Параметры тестового кадра M0. Все значения целые, поэтому кадр детерминирован. */
typedef struct {
    uint32_t tick;       /* текущий тик симуляции */
    int32_t  alpha_q16;  /* доля до следующего тика (интерполяция) */
    uint32_t tps;        /* измеренные тики в секунду (для подписи) */
    uint32_t fps;        /* измеренные кадры в секунду (для подписи) */
    uint32_t build_id;   /* 0 — native, 1 — web (для подписи) */
} bn_testcard_params;

/* Нарисовать тестовую таблицу M0: палитра, сетка, круг-проверка аспекта,
 * интерполируемая полоса, счётчики. */
void bn_sw8_testcard(bn_frame8 *f, const bn_testcard_params *p);

/* Утилиты рисования (целочисленные). */
void bn_sw8_fill_rect(bn_frame8 *f, int32_t x, int32_t y, int32_t w, int32_t h, uint8_t c);
void bn_sw8_text(bn_frame8 *f, int32_t x, int32_t y, int32_t scale, uint8_t c, const char *s);
/* Отрезок с отсечением по кадру (концы могут быть далеко за кадром). */
void bn_sw8_line(bn_frame8 *f, int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint8_t c);

#endif /* BN_SW8_H */
