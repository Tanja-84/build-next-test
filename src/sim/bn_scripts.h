/*
 * bn_scripts.h — сценарии игры (ADR-0008, spec v2 §7 M6): описания врагов, оружия и предметов
 * на Lua и их хуки.
 *
 * Набор сценариев загружается в свою VM (src/script), регистрирует описания (bn.actor,
 * bn.weapon, bn.item) и «замораживается». Дальше симуляция только вызывает хуки: «мозг» врага
 * (think), «проснулся» (wake), «больно» (pain), «погиб» (die), выстрел оружия (fire), подбор
 * предмета (pickup). Своего состояния у сценариев нет — всё в данных движка (bn_actor,
 * bn_pgame), поэтому хэш симуляции, сохранения и lockstep работают как раньше.
 *
 * Сценарии — содержимое, как карта: симуляция держит указатель (bn_sim_state.scripts), в хэш
 * он не входит; одинаковость набора у всех участников сверяет bn_scripts_hash. По умолчанию —
 * встроенные сценарии game/scripts (*.lua; они вшиты в исполняемый файл и одинаковы на native и web).
 *
 * Документация для сценариста — docs/scripting.md.
 */
#ifndef BN_SCRIPTS_H
#define BN_SCRIPTS_H

#include <stddef.h>
#include <stdint.h>

#define BN_SCRIPT_NAME      24
#define BN_MAX_ENEMY_DEFS   64
#define BN_MAX_WEAPON_DEFS  8      /* = BN_WPN_MAX (bn_game.h) */
#define BN_MAX_ITEM_DEFS    64

typedef struct { const char *name; const char *src; size_t len; } bn_script_src;

/* Описание врага (bn.actor): данные для движка; решения — в хуках. */
typedef struct {
    char    name[BN_SCRIPT_NAME];
    int32_t pic;              /* спрайт с этим тайлом на карте — этот враг */
    int32_t health, radius, height, repeat;
    int32_t step;             /* высота ступеньки при ходьбе (Z-единицы) */
    int32_t lift;             /* на карте у пола — поднять на столько (летающие) */
    int32_t flies;            /* не падает, «на земле» не бывает */
    int32_t falls;            /* гибель: падает и взрывается; иначе — труп */
    int32_t die_pic, die_count;
    int32_t snd_die;
    int     hook_think, hook_wake, hook_pain, hook_die;   /* ссылки VM, 0 — нет */
} bn_enemy_def;

/* Описание оружия (bn.weapon): номер слота — порядок регистрации. */
typedef struct {
    char    name[BN_SCRIPT_NAME];  /* для HUD (латиница) */
    int32_t interval;         /* тиков между выстрелами */
    int32_t max_ammo;
    int32_t start_ammo;       /* ≥ 0 — есть с начала уровня с этим запасом; −1 — нет */
    int32_t view, view_fire;  /* тайлы «в руках»: покой и выстрел */
    int32_t fire_time;        /* сколько тиков после выстрела показывать view_fire */
    int32_t hide_empty;       /* без патронов в руках ничего нет (гранаты) */
    int     hook_fire;
} bn_weapon_def;

/* Описание предмета (bn.item). */
typedef struct {
    int32_t pic;
    int     hook_pickup;
} bn_item_def;

typedef struct bn_scripts bn_scripts;

/* Загрузить набор (по порядку) и заморозить. При ошибке — NULL и текст в err. */
bn_scripts *bn_scripts_load(const bn_script_src *src, int32_t n, char *err, size_t errlen);
void        bn_scripts_free(bn_scripts *sc);

/* Встроенные сценарии (game/scripts), загружаются при первом обращении. */
bn_scripts *bn_scripts_builtin(void);
/* Их исходники — чтобы собрать набор «встроенные + мод» (bn_scripts_load по порядку). */
const bn_script_src *bn_scripts_builtin_sources(int32_t *n);
/* Набор для новых симуляций (bn_game_init): заданный bn_scripts_set_active или встроенный. */
bn_scripts *bn_scripts_active(void);
void        bn_scripts_set_active(bn_scripts *sc);

int32_t              bn_scripts_enemy_count(const bn_scripts *sc);
const bn_enemy_def  *bn_scripts_enemy(const bn_scripts *sc, int32_t i);
int32_t              bn_scripts_enemy_by_pic(const bn_scripts *sc, int32_t pic);   /* −1 — нет */
int32_t              bn_scripts_weapon_count(const bn_scripts *sc);
const bn_weapon_def *bn_scripts_weapon(const bn_scripts *sc, int32_t slot);
int32_t              bn_scripts_item_by_pic(const bn_scripts *sc, int32_t pic);    /* −1 — нет */

/* Хэш исходников набора (сверка содержимого у участников сетевой игры). */
uint64_t    bn_scripts_hash(const bn_scripts *sc);
/* Окружение не изменилось с загрузки: 0; сценарий сохранил состояние: −1 (ADR-0008, п. 3). */
int         bn_scripts_check(bn_scripts *sc);
/* Ошибки хуков во время игры (детерминированы: одинаковы на всех платформах). */
uint32_t    bn_scripts_errors(const bn_scripts *sc);
const char *bn_scripts_last_error(const bn_scripts *sc);
/* Вывод print и ошибок сценариев (NULL — stdout). */
void        bn_scripts_set_log(bn_scripts *sc, void (*fn)(void *ud, const char *msg), void *ud);

#endif /* BN_SCRIPTS_H */
