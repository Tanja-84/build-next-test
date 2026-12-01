/*
 * edit_app.h — редактор карт в приложении (M7): события платформы → bn_edui, кадр, палитра,
 * сохранение (native — файл BNMAP, web — IndexedDB), экспорт BNMAP, макросы (журнал действий).
 */
#ifndef BN_EDIT_APP_H
#define BN_EDIT_APP_H

#include <stddef.h>
#include <stdint.h>
#include "bn_platform.h"
#include "editor/bn_edui.h"
#include "render/palette.h"

typedef struct {
    bn_frame8             *frame;
    bn_sw8_renderer       *renderer;
    const bn_paldata      *paldata;    /* 3D-вид — базовая палитра */
    const bn_palette      *pal2d;      /* 2D-вид — тестовая палитра */
    const char            *save_path;  /* куда пишет Ctrl+S (web: /save/NAME.bnmap — IndexedDB) */
    const char            *export_name;/* имя файла экспорта (Ctrl+E) */
} bn_edapp_cfg;

/* w — редактируемая карта; принадлежит приложению и живёт дольше редактора. 0 — успех. */
int      bn_edapp_init(const bn_edapp_cfg *cfg, bn_world *w);
void     bn_edapp_shutdown(void);
/* События кадра; размер окна — в пикселях drawable. */
void     bn_edapp_events(const bn_plat_events *ev, int32_t win_w, int32_t win_h);
void     bn_edapp_tick(uint32_t keys);            /* раз в тик симуляции: полёт камеры 3D */
void     bn_edapp_render(void);
const bn_palette *bn_edapp_palette(void);
uint32_t bn_edapp_requests(void);                 /* BN_UI_REQ_PLAY / BN_UI_REQ_QUIT — приложению */
void     bn_edapp_message(const char *msg);
bn_edui *bn_edapp_ui(void);

/* Макрос: текст журнала проигрывается по lines_per_frame строк за кадр (0 — весь сразу).
 * Ввод пользователя на это время отключается. */
int      bn_edapp_macro(const char *text, size_t len, int32_t lines_per_frame);
int32_t  bn_edapp_macro_done(void);               /* 1 — доиграл (или макроса нет) */
int32_t  bn_edapp_macro_errors(void);             /* строк, которые не разобрались */
uint64_t bn_edapp_world_hash(void);

#endif /* BN_EDIT_APP_H */
