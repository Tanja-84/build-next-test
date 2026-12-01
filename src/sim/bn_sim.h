/*
 * bn_sim.h — состояние и шаг симуляции.
 *
 * Правила (HANDBOOK §6, ADR-0002): только целые числа, никаких системных часов,
 * ввод приходит параметром, ГПСЧ входит в состояние. Всё состояние — один блок,
 * поэтому его можно хэшировать, сохранять и сравнивать между native и wasm.
 *
 * M0: счётчик тиков, ГПСЧ и свёртка ввода. M4: к симуляции подключается мир
 * (bn_sim_attach_world) и появляются игроки — каждый тик игрок p получает inputs[p].
 * Без мира симуляция ведёт себя как в M0 (эталон replay M0 не меняется).
 * M5: с миром тик ведёт игровой слой (bn_game: эффекты, актёры, оружие), а мир входит в
 * хэш — эффекты его меняют. Мир принадлежит вызывающему: для повтора берите свежую копию
 * карты (bn_world_copy), иначе второй прогон начнётся с изменённого мира.
 * M6: поведение врагов, оружия и предметов — в сценариях (bn_scripts.h, ADR-0008).
 */
#ifndef BN_SIM_H
#define BN_SIM_H

#include <stdint.h>
#include "bn_input.h"
#include "core/bn_rng.h"
#include "core/bn_clock.h"
#include "bn_player.h"
#include "world/bn_world.h"
#include "bn_game.h"


typedef struct bn_sim_state {
    uint32_t tick;            /* номер выполненного шага, 60 в секунду */
    uint32_t nplayers;
    bn_rng   rng;
    uint64_t input_digest;    /* свёртка всего ввода с начала сессии */
    uint32_t last_roll;       /* последнее значение ГПСЧ (чтобы ГПСЧ реально работал) */
    /* M4 */
    bn_world        *world;   /* NULL — без мира (M0) */
    bn_player_tuning tuning;
    bn_player        players[BN_MAX_PLAYERS];
    /* M5: игровой слой (эффекты, актёры, оружие). Большой: bn_sim_state — в static или куче. */
    bn_game          game;
    /* M6: сценарии (bn_scripts.h) — содержимое, как карта; не в хэше. NULL — bn_scripts_active(),
     * выбирается при подключении мира. */
    struct bn_scripts *scripts;
} bn_sim_state;

void     bn_sim_init(bn_sim_state *s, uint64_t seed, uint32_t nplayers);
/* Подключить мир и поставить игроков на старт карты (params NULL — по умолчанию). */
void     bn_sim_attach_world(bn_sim_state *s, bn_world *w, const bn_player_params *params);
void     bn_sim_tick(bn_sim_state *s, const bn_input inputs[BN_MAX_PLAYERS]);
uint64_t bn_sim_hash(const bn_sim_state *s);

/* Время симуляции в «часах» движка (120 Гц), для таймеров в стиле Build. */
static inline uint32_t bn_sim_clock(const bn_sim_state *s) { return s->tick * (uint32_t)BN_CLOCKS_PER_TICK; }

#endif /* BN_SIM_H */
