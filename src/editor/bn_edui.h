/*
 * bn_edui.h — интерфейс редактора карт (M7): режимы 2D и 3D, ввод, оверлеи, панель свойств,
 * журнал действий. Без SDL и без часов: платформа переводит свои события в bn_ui_event и
 * раз в кадр зовёт bn_edui_hold/bn_edui_draw. Код целочисленный (sim_purity): записанный
 * журнал воспроизводится одинаково на native и в браузере.
 *
 * Раскладка — docs/editor.md (по мотивам BUILD.EXE и Mapster32, своя: ADR-0001).
 * Enter переключает 2D ↔ 3D.
 *
 * Журнал — текст, строка на событие (запись — bn_edui_journal, воспроизведение — bn_edui_play):
 *   key NAME [ctrl] [shift] [alt]     клавиша (имена — bn_ui_key_name: A..Z, 0..9, SPACE, ENTER, …)
 *   ptr X Y                           курсор 2D в точке мира (без привязки к сетке)
 *   look X Y Z ANG HORIZ              камера 3D (угол Build 0..2047)
 *   view CX CY SCALE                  вид 2D: центр и масштаб (Q16) — от него зависит радиус наведения
 *   btn N 1|0                         кнопка указателя нажата / отпущена (перетаскивание)
 *   text 1234                         набор числа (панель свойств)
 *   wait N                            пауза N кадров при показе журнала (при мгновенном — ничего)
 *   # …                               комментарий
 */
#ifndef BN_EDUI_H
#define BN_EDUI_H

#include <stddef.h>
#include <stdint.h>
#include "core/bn_keys.h"
#include "editor/bn_edit.h"
#include "render/sw8/sw8.h"
#include "render/sw8/sw8_pal.h"
#include "render/sw8/sw8_render.h"
#include "render/sw8/sw8_tiles.h"

/* Клавиши — core/bn_keys.h (BN_K_*), модификаторы — BN_UI_CTRL/SHIFT/ALT = BN_KM_*. */
#define BN_UI_CTRL  BN_KM_CTRL
#define BN_UI_SHIFT BN_KM_SHIFT
#define BN_UI_ALT   BN_KM_ALT

enum {
    BN_UI_KEY = 1,        /* key, mods */
    BN_UI_PTR,            /* x, y — экран (пиксели кадра) */
    BN_UI_PTR_WORLD,      /* x, y — мир (журнал) */
    BN_UI_BUTTON,         /* key: 1 — левая, 2 — правая; a: 1 — нажата, 0 — отпущена */
    BN_UI_WHEEL,          /* a: +вверх / −вниз */
    BN_UI_LOOK,           /* x, y, z, a (угол Build), b (horiz) — камера 3D (журнал) */
    BN_UI_TEXT,           /* text: цифры и минус */
    BN_UI_VIEW            /* x, y — центр вида 2D в мире, a — масштаб Q16 (журнал) */
};

typedef struct {
    uint8_t  type;
    int32_t  key;
    uint32_t mods;
    int32_t  x, y, z, a, b;
    char     text[16];
} bn_ui_event;

/* Удерживаемые клавиши (полёт камеры в 3D, прокрутка в 2D) — раз в кадр. */
#define BN_UI_HOLD_FWD    (1u << 0)
#define BN_UI_HOLD_BACK   (1u << 1)
#define BN_UI_HOLD_LEFT   (1u << 2)
#define BN_UI_HOLD_RIGHT  (1u << 3)
#define BN_UI_HOLD_UP     (1u << 4)
#define BN_UI_HOLD_DOWN   (1u << 5)
#define BN_UI_HOLD_TURNL  (1u << 6)
#define BN_UI_HOLD_TURNR  (1u << 7)
#define BN_UI_HOLD_FAST   (1u << 8)

/* Запросы к приложению (bn_edui_requests): сохранить, экспорт BNMAP, играть, выйти. */
#define BN_UI_REQ_SAVE   (1u << 0)
#define BN_UI_REQ_EXPORT (1u << 1)
#define BN_UI_REQ_PLAY   (1u << 2)
#define BN_UI_REQ_QUIT   (1u << 3)

enum { BN_UI_MODE_2D = 0, BN_UI_MODE_3D = 1 };

/* Что под курсором 2D: вершина (индекс — стена, начинающаяся в ней), стена, спрайт, сектор. */
enum { BN_UI_HOVER_NONE = 0, BN_UI_HOVER_VERTEX, BN_UI_HOVER_WALL, BN_UI_HOVER_SPRITE, BN_UI_HOVER_SECTOR };

typedef struct bn_edui bn_edui;

bn_edui  *bn_edui_create(bn_world *w, int32_t frame_w, int32_t frame_h);
void      bn_edui_destroy(bn_edui *ui);
bn_edit  *bn_edui_edit(bn_edui *ui);
int32_t   bn_edui_mode(const bn_edui *ui);
void      bn_edui_event(bn_edui *ui, const bn_ui_event *e);
void      bn_edui_hold(bn_edui *ui, uint32_t hold);          /* раз в кадр (тик приложения) */
void      bn_edui_draw(bn_edui *ui, bn_frame8 *f, bn_sw8_renderer *r, const bn_paldata *pd);
uint32_t  bn_edui_requests(bn_edui *ui);                     /* и сбросить */
void      bn_edui_message(bn_edui *ui, const char *msg);     /* строка состояния (сохранено и т. п.) */
/* Камера 3D (для рендера приложением и тестов). */
void      bn_edui_camera(const bn_edui *ui, bn_camera *out);
/* Вписать карту в 2D-вид (после загрузки). */
void      bn_edui_fit(bn_edui *ui);
/* Наведение в 2D: BN_UI_HOVER_*, индекс объекта и сектор под курсором (−1 — нет). */
int32_t   bn_edui_hover(const bn_edui *ui, int32_t *index, int32_t *sector);
/* Курсор 2D в мире. */
void      bn_edui_cursor(const bn_edui *ui, bn_coord *x, bn_coord *y);

/* Журнал: начать запись (NULL — остановить); строки копятся во внутреннем буфере. */
void        bn_edui_record(bn_edui *ui, int on);
const char *bn_edui_journal(const bn_edui *ui, size_t *len);
/* Дописать в журнал строку как есть (при записи), например «wait 30». */
void        bn_edui_note(bn_edui *ui, const char *line);
/* Воспроизвести одну строку журнала. 0 — успех, −1 — непонятная строка. */
int         bn_edui_play_line(bn_edui *ui, const char *line);
/* Воспроизвести весь текст журнала. Возвращает число строк с ошибками разбора. */
int32_t     bn_edui_play(bn_edui *ui, const char *text, size_t len);
/* Ошибки операций редактора за всё время (отказы ядра: «стены пересеклись бы» и т. п.). */
uint32_t    bn_edui_refusals(const bn_edui *ui);

const char *bn_ui_key_name(int32_t key);
int32_t     bn_ui_key_by_name(const char *name);

#endif /* BN_EDUI_H */
