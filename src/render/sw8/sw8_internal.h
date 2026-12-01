/*
 * sw8_internal.h — внутреннее устройство рендерера SW8 (только для sw8_render.c и
 * sw8_masks.c). Публичный интерфейс — sw8_render.h.
 *
 * Кадр рисуется в два прохода, как в Build (drawrooms → drawmasks):
 *   1. sw8_render.c — твёрдая геометрия «спереди назад» по bunches: стены, ступени,
 *      полы, потолки, небо. Для каждой нарисованной стены запоминается **силуэт** —
 *      окно колонок [umost, dmost] после неё (у глухой — пусто). Порталы с флагом MASKED
 *      запоминаются как маскированные стены (их окно — проём).
 *   2. sw8_masks.c — спрайты и маскированные стены «сзади вперёд». Спрайт обрезается по
 *      силуэтам тех стен, перед которыми он не стоит (тест стороны и глубины), и по
 *      плоскому полу и потолку своего сектора. Z-буфера нет (ADR-0005, spec v2 §4):
 *      перекрывающиеся секторы остаются корректными.
 */
#ifndef BN_SW8_INTERNAL_H
#define BN_SW8_INTERNAL_H

#include "sw8_render.h"
#include "render/vis/bn_vis.h"
#include "core/bn_fixed.h"
#include "world/bn_geom.h"
#include "sw8_vox.h"

/* «Бесконечная» глубина строки у горизонта (Q8, 2^28 единиц): тень там максимальная. */
#define BN_SW8_FAR_Q8      ((int64_t)1 << 36)
/* Ограничение экранного смещения (Q16) до сложения, чтобы не переполнить int64. */
#define BN_SW8_YOFF_LIMIT  ((int64_t)1 << 40)

#define BN_SW8_MAXSILS     16384       /* силуэтов стен за кадр */
#define BN_SW8_SILPOOL     (1 << 18)   /* колонок во всех силуэтах */
#define BN_SW8_MAXMASKS    2048        /* маскированных стен за кадр */
#define BN_SW8_MAXVSPR     4096        /* видимых спрайтов за кадр */
#define BN_SW8_MAXVIEWS    32          /* вложенных видов за кадр (зеркала и порталы, на уровень) */
#define BN_SW8_MIRROR_DEPTH 2          /* глубина рекурсии зеркал (зеркало в зеркале — 2) */
#define BN_SW8_PORTAL_DEPTH 3          /* M8: глубина вложенных видов через порталы (ADR-0009) */

/* Вложенный вид: зеркало, стена-портал или плоскость-портал (M8). */
enum { BN_SW8_VIEW_MIRROR = 0, BN_SW8_VIEW_WALL, BN_SW8_VIEW_PLANE };

typedef struct {
    int32_t vwall;            /* индекс в vis.walls */
    int32_t x1, x2;
    int32_t off;              /* начало колонок в sil_top/sil_bot */
} bn_sw8_sil;

typedef struct {
    bn_sw8_sil sil;           /* колонки окна; строки — в sil_top/sil_bot */
    int32_t    kind;          /* BN_SW8_VIEW_* */
    int32_t    portal;        /* портал (стена или плоскость), −1 у зеркала */
    int32_t    sector, floor; /* плоскость: сектор и какая (1 — пол) — для воды */
} bn_sw8_view;

typedef struct {
    int32_t sprite;           /* индекс спрайта мира */
    int64_t f, r;             /* позиция в пространстве камеры, Q8 */
} bn_sw8_vspr;

struct bn_sw8_renderer {
    const bn_tileset  *ts;
    const bn_paldata  *pd;
    const bn_world    *w;
    const bn_camera   *cam;
    bn_frame8         *f;
    bn_view            view;
    int64_t            fy16;         /* focal_y_q16 · 16: Z-единицы → экранные строки */
    int32_t            open;         /* открытых колонок */
    bn_sw8_stats       stats;
    int32_t umost[BN_SW8_MAXW], dmost[BN_SW8_MAXW];
    int32_t ctop[BN_SW8_MAXW], cbot[BN_SW8_MAXW], ftop[BN_SW8_MAXW], fbot[BN_SW8_MAXW];
    int32_t clip_top[BN_SW8_MAXW], clip_bot[BN_SW8_MAXW];   /* окно отсечения спрайта */
    int32_t spanstart[BN_SW8_MAXH];
    uint32_t col_ang[BN_SW8_MAXW];   /* угол центра колонки относительно взгляда (BAM) */
    /* силуэты стен и маски (проход 1 → проход 2) */
    bn_sw8_sil sils[BN_SW8_MAXSILS];
    int32_t    nsils, sil_used;
    int16_t    sil_top[BN_SW8_SILPOOL], sil_bot[BN_SW8_SILPOOL];
    int32_t    masks[BN_SW8_MAXMASKS];  /* индексы силуэтов маскированных стен, порядок рисования */
    int32_t    nmasks;
    bn_sw8_vspr vspr[BN_SW8_MAXVSPR];
    int32_t     nvspr;
    /* вложенные виды: окна по колонкам (в sil_top/sil_bot), рисуются после твёрдого прохода */
    bn_sw8_view views[BN_SW8_MAXVIEWS];
    int32_t     nviews;
    int32_t     depth;                  /* 0 — основной вид, 1.. — вложенный (зеркало, портал) */
    /* M8: вид через плоскость-портал: 1 — сверху (камера над потолками этого вида), 2 — снизу */
    int32_t     plane_view;
    /* M8: вид через стену-портал — линия отсечения для фронтенда (ставит родитель) */
    int32_t     clip_on;
    bn_coord    clip_ax, clip_ay, clip_bx, clip_by;
    int32_t     square_pixels;          /* рендер в тайл: пиксель 1:1 */
    struct bn_sw8_renderer *child;      /* рендерер следующего уровня вложенных видов (лениво) */
    uint8_t    *scratch;                /* кадр для вложенного вида */
    size_t      scratch_size;
    /* M9.4 (ADR-0011): владельцы пикселей для GPU-бэкенда */
    bn_sw8_visibility *vout;            /* NULL — не нужны */
    int32_t     owner_only;             /* только видимость: пиксели не пишутся */
    int32_t     vid;                    /* номер этого вида в vout (−1 — владельцы не выдаются) */
    int32_t     mirrored;               /* вид отражён по X относительно экрана */
    uint32_t    own_cur;                /* владелец, который сейчас выдаётся */
    int64_t     vox_row[4][BN_SW8_MAXH]; /* M9.6: воксели — по строкам: Z луча, шаг сетки, вход и выход по Z */
    bn_vis  vis;                     /* ~1 МБ: поэтому рендерер живёт в куче */
};

/* Множитель «тумана» сектора: 0 → 16 (обычный), 1..239 → сильнее, 240..255 → слабее
 * (как знаковая visibility в Build). */
static inline int32_t bn_sw8i_vis_factor(uint8_t visibility)
{
    int32_t v = visibility;
    if (v >= 240) v -= 256;
    return v + 16;
}

/* Таблица (перекраска pal, тень): базовая тень + 1 на каждые 256 единиц глубины при factor 16. */
static inline const uint8_t *bn_sw8i_shade(const bn_sw8_renderer *r, int32_t pal, int32_t shade,
                                           int64_t depth_q8, int32_t factor)
{
    int64_t s = shade + (((depth_q8 >> BN_VIS_Q) * factor) >> 12);
    if (s > BN_PAL_SHADES - 1) s = BN_PAL_SHADES - 1;
    return bn_pal_lookup(r->pd, pal, (int32_t)s);
}

/* Экранная Y (Q16) высоты z на глубине d, с ограничением от переполнения. */
static inline int64_t bn_sw8i_y_of_z(const bn_sw8_renderer *r, int64_t z, int64_t d_q8)
{
    int64_t off = bn_muldiv64(z - r->cam->z, r->fy16, d_q8);
    if (off > BN_SW8_YOFF_LIMIT) off = BN_SW8_YOFF_LIMIT;
    if (off < -BN_SW8_YOFF_LIMIT) off = -BN_SW8_YOFF_LIMIT;
    return bn_shl64(r->view.horizon, 16) + off;
}

/* Первая строка (колонка), центр которой не выше (не левее) координаты v (Q16),
 * в пределах [−1, lim + 1]. */
static inline int32_t bn_sw8i_first_at(int64_t v_q16, int32_t lim)
{
    int64_t c = (v_q16 + 32767) >> 16;
    if (c < -1) c = -1;
    if (c > lim + 1) c = lim + 1;
    return (int32_t)c;
}

/* Первая строка, центр которой не выше линии высоты z на глубине d (правило центра). */
static inline int32_t bn_sw8i_row_of_z(const bn_sw8_renderer *r, bn_coord z, int64_t d_q8)
{
    return bn_sw8i_first_at(bn_sw8i_y_of_z(r, z, d_q8), r->view.h);
}

/* Столбец тайла для параметра t вдоль стены (Q16): xrepeat·8 текселей на стену, xpan 8.8. */
static inline int32_t bn_sw8i_wall_u(const bn_tile *t, int32_t t_q16, uint8_t xrepeat, uint16_t xpan, uint16_t cstat)
{
    /* xrepeat · 8 текселей на всю длину стены (как в Build), xpan — 8.8 текселя */
    int64_t u = ((((int64_t)t_q16 * xrepeat * 8 * 256) >> 16) + xpan) >> 8;
    if (cstat & BN_WALL_XFLIP) u = ~u;
    return (int32_t)(u & ((1 << t->wlog) - 1));
}

/* Проход 2: маскированные стены и спрайты (sw8_masks.c). */
void bn_sw8i_draw_masks(bn_sw8_renderer *r);
/* Окно отсечения спрайта-точки (sw8_masks.c): экран [top, bot] ∩ силуэты стен перед точкой. */
void bn_sw8i_clip_point(bn_sw8_renderer *r, int32_t x1, int32_t x2, int32_t top, int32_t bot, int64_t px, int64_t py,
                        int64_t f);
/* M9.6 (ADR-0014): воксельный спрайт — обход модели лучом пикселя (sw8_voxdraw.c). */
void bn_sw8i_draw_voxel(bn_sw8_renderer *r, const bn_sw8_vspr *vs, const bn_voxmodel *m);

#endif /* BN_SW8_INTERNAL_H */
