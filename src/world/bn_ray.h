/*
 * bn_ray.h — лучи по миру (M4, spec v2 §3.5): аналоги hitscan / cansee / neartag Build,
 * реализация своя. Луч «шагает» по секторам: в текущем секторе ищется ближайшее событие —
 * стена, через которую луч выходит, потолок, пол (с наклоном), спрайт. Через портал луч
 * проходит, если высота в точке пересечения попадает в проём соседа; иначе это попадание
 * в ступеньку (стену). Всё целочисленное (int64, 128-битные muldiv), проверяется sim_purity.
 *
 * Параметр луча t — в Q16 длины вектора направления: точка луча = старт + v·t/65536.
 */
#ifndef BN_RAY_H
#define BN_RAY_H

#include <stdint.h>
#include "bn_world.h"
#include "bn_clip.h"   /* BN_HIT_* */
#include "bn_portal.h"

#define BN_RAY_SPRITES  (1u << 0)   /* спрайты с cstat HITSCAN */
#define BN_RAY_MASKED   (1u << 1)   /* стены-порталы с cstat HITSCAN (решётки) останавливают */

enum { BN_PLANE_NONE = 0, BN_PLANE_CEIL = 1, BN_PLANE_FLOOR = 2 };

typedef struct {
    int32_t  type;          /* BN_HIT_NONE / WALL / SPRITE / SECTOR (плоскость) */
    int32_t  sector;        /* сектор, где произошло попадание (последний сектор луча) */
    int32_t  wall, sprite;  /* −1, если не они */
    int32_t  plane;         /* BN_PLANE_* при попадании в пол или потолок */
    int32_t  sky;           /* 1 — попали в небо (плоскость с PARALLAX) */
    bn_coord x, y, z;
    int64_t  t_q16;
    bn_xform xf;            /* M8: преобразование пройденных порталов (точка и сектор — уже за ними) */
} bn_rayhit;

/* Луч из (x, y, z) сектора sect в направлении (vx, vy, vz) — vz в Z-единицах на тот же
 * шаг, что vx, vy в единицах XY. range — предел по XY в единицах (0 — без предела).
 * Возвращает hit->type. */
int32_t bn_hitscan(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t sect,
                   int32_t vx, int32_t vy, int32_t vz, uint32_t mask, int32_t range, bn_rayhit *hit);

/* То же, но луч не попадает в спрайт ignore_sprite (стрелок; −1 — нет). M5. */
int32_t bn_hitscan_ex(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t sect,
                      int32_t vx, int32_t vy, int32_t vz, uint32_t mask, int32_t range, int32_t ignore_sprite,
                      bn_rayhit *hit);

/* Прямая видимость между двумя точками (только стены и плоскости). 1 — видно.
 * M8: лучи проходят порталы стен и плоскостей (кроме BN_PORTAL_BLOCK); точка 2 задаётся в
 * пространстве точки 1 (видимое положение, bn_portal_path), s2 — её настоящий сектор. */
int bn_cansee(const bn_world *w, bn_coord x1, bn_coord y1, bn_coord z1, int32_t s1,
              bn_coord x2, bn_coord y2, bn_coord z2, int32_t s2);

typedef struct {
    int32_t wall, sector, sprite;     /* ближайшие с тегами (lotag или hitag ≠ 0), −1 — нет */
    int32_t wall_dist, sprite_dist;   /* расстояние по XY, единицы */
} bn_neartag_result;

/* Что с тегами перед телом на расстоянии range («кнопка Use»): горизонтальный луч на высоте z
 * в направлении ang. Сектор — по ту сторону ближайшего портала или свой, если у него теги. */
void bn_neartag(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t sect, bn_angle ang,
                int32_t range, bn_neartag_result *out);

#endif /* BN_RAY_H */
