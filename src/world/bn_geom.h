/*
 * bn_geom.h — геометрические запросы к миру (аналоги inside/updatesector/getzsofslope Build).
 *
 * Правило принадлежности точки (детерминированно и без зазоров):
 *   точка на общей стене двух соседних секторов принадлежит ровно одному из них.
 *   Используется полуоткрытое правило чётности пересечений с целочисленным
 *   векторным произведением (int64), без деления.
 *
 * Порядок поиска в bn_updatesector: подсказка → соседи подсказки через порталы
 * (в порядке стен) → кандидаты из сетки по возрастанию индекса. Если секторы
 * перекрываются (неевклидовы карты), побеждает первый найденный. Сравните:
 * Build при полном переборе возвращает наибольший индекс. Для перекрытий
 * используйте bn_updatesector_z.
 */
#ifndef BN_GEOM_H
#define BN_GEOM_H

#include "bn_world.h"

/* 1 — внутри, 0 — снаружи (в том числе неверный индекс). Острова учитываются. */
int      bn_inside(const bn_world *w, bn_coord x, bn_coord y, int32_t sect);

/* Сектор, содержащий точку (x, y), или -1. hint — предполагаемый сектор (может быть -1). */
int32_t  bn_updatesector(const bn_world *w, bn_coord x, bn_coord y, int32_t hint);

/* То же с учётом Z: точка должна лежать между потолком и полом (включительно). */
int32_t  bn_updatesector_z(const bn_world *w, bn_coord x, bn_coord y, bn_coord z, int32_t hint);

/* Высота плоскости в точке: с наклоном относительно первой стены сектора,
 * z = z0 + heinum·((dx·(y−y0) − dy·(x−x0))) / (|d|·256), как getzsofslope Build. */
bn_coord bn_plane_z_at(const bn_world *w, int32_t sect, const bn_plane *pl, bn_coord x, bn_coord y);
void     bn_getzsofslope(const bn_world *w, int32_t sect, bn_coord x, bn_coord y,
                         bn_coord *ceilz, bn_coord *florz);

/* Сектор стены (через производный массив wall_sect). -1 для неверного индекса. */
int32_t  bn_wall_sector(const bn_world *w, int32_t wall);

/* Пересчитать производные данные: wall_sect, bbox секторов и карты, сетку для
 * bn_updatesector. Вызывать после загрузки и после любой правки геометрии XY.
 * Требует, чтобы wallptr/wallnum/point2 были в границах (это проверяют загрузчики).
 * 0 — успех, -1 — нет памяти или неверные границы. */
int      bn_world_rebuild_derived(bn_world *w);

/* M5, движущаяся геометрия. После сдвига точек сектора s: пересчитать его bbox; если он вышел
 * за «зону досягаемости» (sect_reach), зона расширяется и сетка перестраивается. Стены,
 * через которые сектор связан с соседями, двигает вызывающий (bn_vertex_walls); bbox
 * соседей тоже обновляет он. 0 — сетка не менялась, 1 — перестроена, −1 — ошибка. */
int      bn_world_sector_moved(bn_world *w, int32_t s);
/* Заранее расширить зону сектора (весь путь поезда, круг вращения) и один раз перестроить
 * сетку bn_world_rebuild_grid — тогда bn_world_sector_moved не перестраивает её по ходу. */
void     bn_world_extend_reach(bn_world *w, int32_t s, const bn_bbox *b);
int      bn_world_rebuild_grid(bn_world *w);

/* Ближайшая высота пола (which = 1) или потолка (which = 0) соседей сектора s через порталы:
 * dir < 0 — выше ref (z < ref, ближайшая), dir > 0 — ниже (z > ref). Наклоны не учитываются
 * (как nextsectorneighborz в Build). 1 — найдено, *out — высота. */
int      bn_neighbor_z(const bn_world *w, int32_t s, bn_coord ref, int which, int dir, bn_coord *out);

/* Все стены, начинающиеся в той же вершине, что wall: обход по цепочке порталов в обе
 * стороны (как dragpoint в Build). Сдвиг вершины = сдвиг x, y у всех этих стен. Первой
 * идёт wall. Возвращает число стен (≤ max). Нужны производные данные. */
int32_t  bn_vertex_walls(const bn_world *w, int32_t wall, int32_t *out, int32_t max);

/* Ориентированная площадь контура (удвоенная, формула шнурка), начиная со стены loop_start. */
int64_t  bn_loop_area2(const bn_world *w, int32_t loop_start, int32_t *loop_len);

#endif /* BN_GEOM_H */
