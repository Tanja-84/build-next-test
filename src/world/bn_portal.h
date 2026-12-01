/*
 * bn_portal.h — порталы в полу и потолке (TROR) и стеновые порталы с преобразованием (M8,
 * ADR-0009). Здесь — целочисленные преобразования между пространствами секторов и запросы,
 * общие для рендера, физики, лучей и ИИ.
 *
 * Преобразование из пространства S в пространство T: (x, y) → R·(x, y) + (dx, dy),
 * z → z + dz, угол a → a + q·90°. R — поворот на q четвертей оборота (90°: (x, y) → (−y, x);
 * ось Y вниз, угол растёт по часовой, ADR-0004). Только кратные 90°: тогда преобразование
 * точно обратимо и тело, прошедшее портал туда и обратно, возвращается в ту же точку.
 *
 * Код целочисленный (sim_purity).
 */
#ifndef BN_PORTAL_H
#define BN_PORTAL_H

#include <stdint.h>
#include "bn_world.h"

#define BN_PORTAL_BLOCK  (1u << 0)   /* только окно: тела и лучи не проходят */
#define BN_PORTAL_WATER  (1u << 1)   /* поверхность воды: плоскость рисуется полупрозрачной */

#define BN_ANG_QUARTER   ((bn_angle)1 << 30)

typedef struct {
    int32_t  q;              /* поворот: четверти оборота 0..3 */
    bn_coord dx, dy, dz;
} bn_xform;

static inline void bn_xform_identity(bn_xform *t) { t->q = 0; t->dx = t->dy = t->dz = 0; }
static inline int  bn_xform_is_identity(const bn_xform *t) { return !t->q && !t->dx && !t->dy && !t->dz; }
static inline bn_angle bn_xform_angle(const bn_xform *t, bn_angle a) { return a + (bn_angle)t->q * BN_ANG_QUARTER; }

/* Поворот кратен 90° (только такие допустимы, ADR-0009). */
static inline int bn_portal_rot_ok(bn_angle rot) { return (rot & (BN_ANG_QUARTER - 1)) == 0; }

void bn_xform_of_portal(const bn_portal *p, bn_xform *t);
/* Вектор (без переноса). */
void bn_xform_rotate(int32_t q, int64_t x, int64_t y, int64_t *ox, int64_t *oy);
/* Точка в единицах мира и в Q8. */
void bn_xform_xy(const bn_xform *t, bn_coord x, bn_coord y, bn_coord *ox, bn_coord *oy);
void bn_xform_q8(const bn_xform *t, int64_t x_q8, int64_t y_q8, int64_t *ox, int64_t *oy);
void bn_xform_invert(const bn_xform *t, bn_xform *out);
/* out = second ∘ first: сначала first, потом second. */
void bn_xform_then(const bn_xform *first, const bn_xform *second, bn_xform *out);
int  bn_xform_equal(const bn_xform *a, const bn_xform *b);

/* Портал стены или плоскости (floor = 1 — пол, 0 — потолок); NULL — нет. */
const bn_portal *bn_wall_xportal(const bn_world *w, int32_t wall);
const bn_portal *bn_plane_xportal(const bn_world *w, int32_t sector, int floor);

/* Точка ушла за плоскость-портал своего сектора (ниже пола-портала или выше потолка-портала)?
 * Тогда перенести её в сектор за порталом (через несколько этажей — до 8 раз). Порталы с
 * BLOCK не проходятся. x, y — Q8. Возвращает итоговый сектор; *acc (может быть NULL) —
 * накопленное преобразование. */
int32_t bn_portal_settle_z(const bn_world *w, int32_t sector, int64_t *x_q8, int64_t *y_q8, int32_t *z, bn_xform *acc);

/* Преобразование из пространства сектора from в пространство сектора to: поиск в ширину по
 * обычным порталам (тождество) и порталам стен и плоскостей (их преобразования), не больше
 * max_sectors секторов. Видимое из to положение точки сектора from — out(точка).
 * 0 — путь найден, −1 — нет. */
int bn_portal_path(const bn_world *w, int32_t from, int32_t to, int32_t max_sectors, bn_xform *out);

#endif /* BN_PORTAL_H */
