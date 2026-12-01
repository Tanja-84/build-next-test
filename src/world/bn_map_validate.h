/*
 * bn_map_validate.h — проверка инвариантов карты (HANDBOOK §6, BUILD-REFERENCE §3.4).
 *
 * Ошибки (ERROR) — карта нарушает инварианты, работать с ней нельзя: сохранение
 * запрещено, а в debug-сборке загрузка тоже.
 * Предупреждения (WARN) — допустимые странности, типичные для старых карт Build:
 * спрайт чуть вне своего сектора, потолок ниже пола (закрытая дверь), координаты
 * за пределами ±131072, вырожденные секторы нулевой площади (встречаются даже в
 * демо-картах Кена Сильвермана), несколько внешних контуров.
 */
#ifndef BN_MAP_VALIDATE_H
#define BN_MAP_VALIDATE_H

#include "bn_world.h"

typedef enum { BN_VAL_ERROR = 0, BN_VAL_WARN = 1 } bn_val_level;

typedef enum {
    BN_VE_COUNTS = 1,          /* число секторов/стен/спрайтов вне лимитов */
    BN_VE_WALL_RANGE,          /* стены сектора не образуют непрерывное разбиение */
    BN_VE_POINT2,              /* point2 вне сектора или контуры не «подряд» */
    BN_VE_ORIENTATION_UNUSED,  /* (зарезервировано) */
    BN_VE_ORIENTATION,         /* нет внешнего контура при наличии островов — сектор «вывернут» */
    BN_VE_DEGENERATE,          /* стена нулевой длины */
    BN_VE_COORD_RANGE,         /* |x|,|y| > BN_COORD_HARD_LIMIT */
    BN_VE_PORTAL_PAIR,         /* nextwall/nextsector неполные или несимметричные */
    BN_VE_PORTAL_GEOM,         /* стены портала не совпадают геометрически (обратное ребро) */
    BN_VE_SPRITE_SECT,         /* sectnum спрайта вне диапазона */
    BN_VE_SPRITE_STAT,         /* statnum вне диапазона */
    BN_VE_PLANE_PORTAL,        /* ссылка plane.portal/wall.portal вне диапазона */
    BN_VE_PORTAL_TARGET,       /* портал ссылается на несуществующий сектор или стену */
    BN_VE_START,               /* стартовый сектор вне диапазона */
    BN_VE_LISTS,               /* списки спрайтов повреждены */
    BN_VE_XPORTAL_PAIR,        /* M8: портал стены/плоскости без парной записи или с необратным преобразованием */
    BN_VE_XPORTAL_GEOM,        /* M8: стык портала не совпадает (рёбра, высоты, контуры, наклон) */
    BN_VE_XPORTAL_ROT,         /* M8: поворот портала не кратен 90° (ADR-0009) */
    /* предупреждения */
    BN_VW_COORD_EXTENT = 100,  /* координаты вне ±131072 */
    BN_VW_SPRITE_OUTSIDE,      /* спрайт вне своего сектора по XY */
    BN_VW_CEIL_BELOW_FLOOR,    /* потолок ниже пола у первой стены */
    BN_VW_START_OUTSIDE,       /* старт вне стартового сектора */
    BN_VW_HOLE_OUTSIDE,        /* остров не внутри внешнего контура (проверка по первой вершине) */
    BN_VW_DEGENERATE_SECTOR,   /* контуры < 3 стен или нулевой площади (бывают в картах Build) */
    BN_VW_MULTI_OUTER          /* несколько внешних контуров (Build допускает: правило чётности) */
} bn_val_code;

typedef struct {
    uint8_t  level;     /* bn_val_level */
    uint16_t code;      /* bn_val_code */
    int32_t  index;     /* сектор/стена/спрайт, к которому относится проблема (или -1) */
    char     msg[88];
} bn_val_issue;

#define BN_VAL_MAX_ISSUES 64

typedef struct {
    int32_t      errors, warnings;
    int32_t      stored;                     /* сохранено в issues (первые BN_VAL_MAX_ISSUES) */
    bn_val_issue issues[BN_VAL_MAX_ISSUES];
} bn_val_report;

/* Проверить карту. Возвращает число ошибок (0 — карта корректна).
 * Производные данные не требуются и не изменяются. */
int32_t bn_map_validate(const bn_world *w, bn_val_report *r);

/* Починка импортированных карт (только по явному запросу, например `bnmaptool import --repair`):
 * разрывает несимметричные или геометрически неверные порталы-стены (в демо-картах Build
 * встречаются односторонние ссылки у вырожденных секторов). Возвращает число разорванных
 * ссылок. Требует корректного разбиения стен (bn_map_validate без ошибок wall_range/point2). */
int32_t bn_map_repair_portals(bn_world *w);

/* Человекочитаемое имя кода (для отчётов). */
const char *bn_val_code_name(int code);

#endif /* BN_MAP_VALIDATE_H */
