/*
 * bn_camera.h — камера и параметры проекции (общие для SW8 и будущего GPU-бэкенда).
 *
 * Система координат мира как в Build: X вправо, Y вниз (на карте), Z вниз, Z ×16 к XY.
 * Угол — BAM (ADR-0004): 0 — вдоль +X, рост по часовой стрелке (на карте с Y вниз).
 * Вперёд = (cos, sin), вправо = (−sin, cos).
 *
 * Проекция зависит от того, как кадр выводится на экран (ADR-0012):
 *   - классический кадр (не шире 16:10: 640×400, 320×200, 640×480) выводится в 4:3, пиксель
 *     непрямоугольный (1:1,2 у 640×400); горизонтальный угол обзора 90° (фокус = W/2),
 *     вертикальный фокус focal_y = focal · 4H / (3W) (spec v2 §4.2);
 *   - широкий кадр (шире 16:10; по умолчанию 426×240 — 16:9, как 1920×1080 / 4,5) выводится с
 *     квадратным пикселем; вертикальный угол обзора тот же, что у 4:3 (tg = 0,75), горизонтальный
 *     шире (Hor+, ≈106° у 16:9): focal = focal_y = 2H/3.
 * Наклон взгляда — Y-shearing: horizon = H/2 + сдвиг. camera.horiz — в «опорных» пикселях кадра
 * 640×400 (как в симуляции, weapons.c), в кадре другой высоты сдвиг масштабируется по focal_y:
 * угол наклона не зависит от разрешения. Тайл-экран («камера в тайл») — квадратный пиксель,
 * обзор 90°, сдвиг без масштаба (bn_view_setup_square).
 */
#ifndef BN_CAMERA_H
#define BN_CAMERA_H

#include <stdint.h>
#include "core/bn_angle.h"
#include "world/bn_world.h"

typedef struct {
    bn_coord x, y, z;
    bn_angle ang;
    int32_t  horiz;      /* сдвиг горизонта в опорных пикселях (кадр 640×400): + вниз (взгляд вверх) */
    int32_t  sector;     /* сектор камеры (bn_updatesector*), −1 — вне карты */
} bn_camera;

typedef struct {
    int32_t w, h;
    int32_t cx;          /* центр по X, пиксели */
    int32_t focal;       /* горизонтальный фокус, пиксели (классика: W/2 → 90°; широкий: 2H/3) */
    int64_t focal_y_q16; /* вертикальный фокус, Q16 */
    int32_t horizon;     /* строка горизонта: h/2 + horiz (в пикселях этого кадра) */
    int64_t cos_q30, sin_q30;
    int64_t cos_q16, sin_q16;
} bn_view;

/* Кадр шире 16:10 — широкий: квадратный пиксель, вывод в W:H (ADR-0012). */
static inline int bn_frame_wide(int32_t w, int32_t h)
{
    return (int64_t)w * 10 > (int64_t)h * 16;
}

/* Вертикальный фокус опорного кадра 640×400 (Q16) — единица camera.horiz. */
#define BN_VIEW_REF_FOCAL_Y_Q16 (((int64_t)320 << 16) * 4 * 400 / (3 * 640))

static inline void bn_view_setup(bn_view *v, const bn_camera *c, int32_t w, int32_t h)
{
    v->w = w;
    v->h = h;
    v->cx = w / 2;
    if (bn_frame_wide(w, h)) {
        v->focal = (2 * h + 1) / 3;
        v->focal_y_q16 = (int64_t)v->focal << 16;
    } else {
        v->focal = w / 2;
        v->focal_y_q16 = ((int64_t)v->focal << 16) * 4 * h / (3 * (int64_t)w);
    }
    /* сдвиг горизонта — в опорных пикселях; у 640×400 множитель ровно 1 */
    const int64_t num = (int64_t)c->horiz * v->focal_y_q16;
    const int64_t sh = num >= 0 ? (num + BN_VIEW_REF_FOCAL_Y_Q16 / 2) / BN_VIEW_REF_FOCAL_Y_Q16
                                : -((-num + BN_VIEW_REF_FOCAL_Y_Q16 / 2) / BN_VIEW_REF_FOCAL_Y_Q16);
    v->horizon = h / 2 + (int32_t)sh;
    v->cos_q30 = bn_cos_lerp(c->ang);
    v->sin_q30 = bn_sin_lerp(c->ang);
    v->cos_q16 = v->cos_q30 >> 14;
    v->sin_q16 = v->sin_q30 >> 14;
}

/* Квадратный пиксель и обзор 90° по горизонтали — «камера в тайл» (тайл — текстура). */
static inline void bn_view_setup_square(bn_view *v, const bn_camera *c, int32_t w, int32_t h)
{
    v->w = w;
    v->h = h;
    v->cx = w / 2;
    v->focal = w / 2;
    v->focal_y_q16 = (int64_t)v->focal << 16;
    v->horizon = h / 2 + c->horiz;
    v->cos_q30 = bn_cos_lerp(c->ang);
    v->sin_q30 = bn_sin_lerp(c->ang);
    v->cos_q16 = v->cos_q30 >> 14;
    v->sin_q16 = v->sin_q30 >> 14;
}

#endif /* BN_CAMERA_H */
