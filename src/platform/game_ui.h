/*
 * game_ui.h — игровой интерфейс приложения (M5): звук по событиям симуляции, HUD (оружие в
 * руках, здоровье, броня, патроны, ключи, счётчики, сообщения, экраны смерти и конца уровня),
 * вспышки палитры (урон, подбор, вода).
 *
 * Это слой приложения, не симуляции: читает bn_sim_state, ничего в нём не меняет, поэтому
 * на хэш и повтор не влияет.
 */
#ifndef BN_GAME_UI_H
#define BN_GAME_UI_H

#include <stdint.h>
#include "audio/bn_audio.h"
#include "render/palette.h"
#include "render/sw8/sw8.h"
#include "render/sw8/sw8_pal.h"
#include "render/sw8/sw8_tiles.h"
#include "render/vis/bn_camera.h"
#include "sim/bn_sim.h"

typedef struct {
    bn_soundbank bank;
    bn_mixer     mixer;
    int32_t      audio_ok;            /* устройство открыто */
    int32_t      bank_ok;
    char         msg[48];
    int32_t      msg_ticks;
    bn_palette   flash;               /* палитра с вспышкой этого кадра */
    int32_t      flash_on;
    int32_t      flash_rgbk[4];       /* та же вспышка цветом и долей (из 256) — для кадра true color (M9.5) */
} bn_ui;

/* Создать банк звуков и микшер; audio — открыть устройство вывода. 0 — успех. */
int  bn_ui_init(bn_ui *ui, int audio);
void bn_ui_shutdown(bn_ui *ui);
/* Перезапуск уровня: тишина, без сообщений. */
void bn_ui_reset(bn_ui *ui);

/* После каждого тика: события симуляции → звук (с прямой видимостью от слушателя) и
 * сообщения для игрока me. */
void bn_ui_tick_events(bn_ui *ui, const bn_sim_state *s, int32_t me, const bn_camera *listener);
/* Раз в кадр: слушатель, звуки за спрайтами, подкачка в устройство. */
void bn_ui_audio_frame(bn_ui *ui, const bn_sim_state *s, const bn_camera *listener, int32_t underwater);
/* HUD поверх 3D-кадра; t_q16 — время (тик и доля) для покачивания оружия. */
void bn_ui_draw_hud(bn_ui *ui, bn_frame8 *f, const bn_tileset *ts, const bn_paldata *pd,
                    const bn_sim_state *s, int32_t me, int64_t t_q16);
/* Палитра кадра: базовая или со вспышкой. Возвращает &ui->flash или base. */
const bn_palette *bn_ui_palette(bn_ui *ui, const bn_sim_state *s, int32_t me, int32_t underwater, const bn_palette *base);

#endif /* BN_GAME_UI_H */
