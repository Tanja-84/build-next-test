/*
 * bn_edit.h — ядро редактора карт (M7, spec v2 §7 M7): операции над миром, которые сохраняют
 * инварианты (HANDBOOK §6), и отмена/повтор.
 *
 * Операции (как в редакторе Build: рисование секторов, разбиение, соединение, перетаскивание
 * точек — поведение и код свои, ADR-0001):
 *   - нарисовать сектор: в пустоте (новая комната; общие рёбра с соседями становятся порталами)
 *     или целиком внутри сектора (внутренний сектор: у внешнего появляется остров-портал);
 *   - разбить сектор линией от вершины к вершине его контура; соединить два соседних;
 *   - удалить сектор; передвинуть, вставить, удалить точку (у обеих сторон портала сразу);
 *   - спрайты; поля секторов, стен, спрайтов и старта.
 * Геометрические операции идут через «модель»: мир раскладывается на секторы и контуры,
 * правится и собирается заново — индексы стен, point2 и порталы пересчитываются, свойства
 * стен едут вместе со своими рёбрами. После операции — валидатор и проверка пересечений
 * стен; если стало хуже, мир возвращается как был, а причина — в bn_edit_error.
 *
 * Отмена — снимки BNMAP до каждой операции (или группы операций), до 256 шагов и 64 МБ.
 * Код целочисленный (проверяется sim_purity): одни и те же действия дают одну и ту же карту
 * на native и wasm.
 */
#ifndef BN_EDIT_H
#define BN_EDIT_H

#include <stddef.h>
#include <stdint.h>
#include "world/bn_world.h"
#include "world/bn_map_builder.h"

typedef struct bn_edit bn_edit;

/* Новый сектор в пустоте — эти высоты (как у тестовых карт). */
#define BN_EDIT_DEFAULT_CEILZ (-16384)
#define BN_EDIT_DEFAULT_FLOORZ 0

bn_edit    *bn_edit_create(bn_world *w);          /* редактирует w на месте */
void        bn_edit_destroy(bn_edit *ed);
bn_world   *bn_edit_world(bn_edit *ed);
const char *bn_edit_error(const bn_edit *ed);
uint32_t    bn_edit_revision(const bn_edit *ed);  /* растёт при каждом изменении */

/* ---- отмена ---- */
int     bn_edit_undo(bn_edit *ed);                /* 0 — отменено, −1 — нечего */
int     bn_edit_redo(bn_edit *ed);
int32_t bn_edit_undo_count(const bn_edit *ed);
int32_t bn_edit_redo_count(const bn_edit *ed);
/* Группа: несколько операций — один шаг отмены (вложенность допускается). */
void    bn_edit_group_begin(bn_edit *ed);
void    bn_edit_group_end(bn_edit *ed);
/* Начать с чистого листа (новая карта или загрузка): история отмены очищается. */
void    bn_edit_reset_history(bn_edit *ed);

/* ---- геометрия (0 — успех; −1 — отказ, мир не изменён) ---- */
int bn_edit_add_sector(bn_edit *ed, const bn_point *pts, int32_t n, int32_t *out_sector);
/* path[0] и path[n−1] — вершины одного контура сектора, остальные — внутри него. */
int bn_edit_split_sector(bn_edit *ed, int32_t sector, const bn_point *path, int32_t n);
int bn_edit_join_sectors(bn_edit *ed, int32_t a, int32_t b);   /* результат — сектор a (индекс может сдвинуться) */
int bn_edit_delete_sector(bn_edit *ed, int32_t sector);
int bn_edit_move_point(bn_edit *ed, bn_coord x, bn_coord y, bn_coord nx, bn_coord ny);
int bn_edit_insert_point(bn_edit *ed, int32_t wall, bn_coord x, bn_coord y);
int bn_edit_delete_point(bn_edit *ed, bn_coord x, bn_coord y);

/* ---- спрайты ---- */
int bn_edit_add_sprite(bn_edit *ed, bn_coord x, bn_coord y, int32_t picnum, int32_t *out_sprite);
int bn_edit_delete_sprite(bn_edit *ed, int32_t sprite);
int bn_edit_move_sprite(bn_edit *ed, int32_t sprite, bn_coord x, bn_coord y, bn_coord z);

/* ---- поля ---- */
enum { BN_EK_SECTOR = 0, BN_EK_WALL, BN_EK_SPRITE, BN_EK_START, BN_EK_COUNT };
enum {   /* поля сектора */
    BN_EF_S_CEILZ = 0, BN_EF_S_FLOORZ, BN_EF_S_CEILPIC, BN_EF_S_FLOORPIC, BN_EF_S_CEILSHADE, BN_EF_S_FLOORSHADE,
    BN_EF_S_CEILPAL, BN_EF_S_FLOORPAL, BN_EF_S_CEILSTAT, BN_EF_S_FLOORSTAT, BN_EF_S_CEILHEI, BN_EF_S_FLOORHEI,
    BN_EF_S_CEILXPAN, BN_EF_S_CEILYPAN, BN_EF_S_FLOORXPAN, BN_EF_S_FLOORYPAN, BN_EF_S_VISIBILITY,
    BN_EF_S_LOTAG, BN_EF_S_HITAG, BN_EF_S_EXTRA, BN_EF_S_COUNT
};
enum {   /* поля стены */
    BN_EF_W_PICNUM = 0, BN_EF_W_OVERPIC, BN_EF_W_SHADE, BN_EF_W_PAL, BN_EF_W_XREPEAT, BN_EF_W_YREPEAT,
    BN_EF_W_XPAN, BN_EF_W_YPAN, BN_EF_W_CSTAT, BN_EF_W_LOTAG, BN_EF_W_HITAG, BN_EF_W_EXTRA, BN_EF_W_COUNT
};
enum {   /* поля спрайта */
    BN_EF_P_X = 0, BN_EF_P_Y, BN_EF_P_Z, BN_EF_P_PICNUM, BN_EF_P_CSTAT, BN_EF_P_SHADE, BN_EF_P_PAL,
    BN_EF_P_XREPEAT, BN_EF_P_YREPEAT, BN_EF_P_CLIPDIST, BN_EF_P_XOFFSET, BN_EF_P_YOFFSET, BN_EF_P_ANG,
    BN_EF_P_STATNUM, BN_EF_P_LOTAG, BN_EF_P_HITAG, BN_EF_P_EXTRA, BN_EF_P_XVEL, BN_EF_P_YVEL, BN_EF_P_ZVEL,
    BN_EF_P_COUNT
};
enum { BN_EF_T_X = 0, BN_EF_T_Y, BN_EF_T_Z, BN_EF_T_ANG, BN_EF_T_COUNT };   /* старт игрока */

int32_t     bn_edit_field_count(int kind);
const char *bn_edit_field_name(int kind, int field);          /* латиница, для панели свойств */
/* Значение поля; углы — в единицах Build 0..2047. 0 — успех. */
int         bn_edit_get(const bn_world *w, int kind, int32_t index, int field, int32_t *value);
int         bn_edit_set(bn_edit *ed, int kind, int32_t index, int field, int32_t value);
/* Старт игрока целиком (точка должна быть внутри сектора; угол — Build 0..2047). */
int         bn_edit_set_start(bn_edit *ed, bn_coord x, bn_coord y, bn_coord z, int32_t ang);

/* ---- запросы ---- */
/* Стены, начинающиеся в точке (x, y), — до max индексов; возвращает их число. */
int32_t bn_edit_walls_at(const bn_world *w, bn_coord x, bn_coord y, int32_t *out, int32_t max);
/* Сектор, внутри которого точка (−1 — нигде). */
int32_t bn_edit_sector_at(const bn_world *w, bn_coord x, bn_coord y);
/* Проверка, как перед сохранением: число ошибок валидатора и пересечений стен. */
int32_t bn_edit_check(const bn_world *w, char *msg, size_t msglen);

#endif /* BN_EDIT_H */
