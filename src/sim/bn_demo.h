/*
 * bn_demo.h — запись ввода (демо) и бот для replay-тестов (M4, spec v2 §6 «replay»).
 *
 * Демо — это только ввод по тикам (как .DMO в Duke3D): при полном детерминизме он
 * восстанавливает всю игру. Файл .bndemo (little-endian): "BNDEMO\0\0", u32 версия (1),
 * u64 seed симуляции, u32 число игроков, u64 хэш карты (FNV-1a BNMAP), u32 число тиков,
 * затем на каждый тик и игрока: i16 fvel, i16 svel, u16 ang, i16 horiz, u32 buttons.
 *
 * Бот — детерминированный «игрок» для тестов: цель — центр случайного сектора, поворот к
 * ней с ограниченной скоростью, бег, приседание, стрейф; застрял — прыжок, потом джетпак.
 * Бот читает состояние игрока, поэтому без записи его ввод не повторить — это и проверяет
 * replay: запись → повтор → тот же хэш на каждом тике.
 */
#ifndef BN_DEMO_H
#define BN_DEMO_H

#include <stddef.h>
#include <stdint.h>
#include "bn_sim.h"
#include "core/bn_buf.h"
#include "core/bn_rng.h"

typedef struct {
    uint64_t  seed;
    uint32_t  nplayers;
    uint64_t  map_hash;
    uint32_t  ticks;
    uint32_t  cap;          /* тиков в inputs */
    bn_input *inputs;       /* ticks × nplayers */
} bn_demo;

void bn_demo_init(bn_demo *d, uint64_t seed, uint32_t nplayers, uint64_t map_hash);
void bn_demo_free(bn_demo *d);
int  bn_demo_append(bn_demo *d, const bn_input in[BN_MAX_PLAYERS]);   /* 0 — успех */
void bn_demo_write(const bn_demo *d, bn_wbuf *out);
int  bn_demo_read(bn_demo *d, const void *data, size_t size);         /* 0 — успех */

/* FNV-1a сериализации мира в BNMAP: демо привязано к карте. */
uint64_t bn_demo_map_hash(const bn_world *w);

typedef struct {
    bn_rng   rng;
    int32_t  goal_x, goal_y, goal_ticks;
    int64_t  last_x, last_y;
    int32_t  still_ticks;     /* тиков почти без движения */
    int32_t  jet_ticks;       /* > 0 — летим на джетпаке */
    int32_t  strafe, strafe_ticks, crouch_ticks;
    uint32_t run;
    uint32_t last_buttons;
} bn_bot;

void bn_bot_init(bn_bot *b, uint64_t seed);
void bn_bot_input(bn_bot *b, const bn_world *w, const bn_player *pl, bn_input *out);

/* ---- replay ---- */

/* Рабочая копия карты для повторов и прохождений: одна на процесс, перезаписывается при
 * каждом вызове (свежая копия map). NULL при нехватке памяти. */
bn_world *bn_demo_work_world(const bn_world *map);

/* Проверка на каждом тике (тесты): состояние после тика tick. */
typedef void (*bn_replay_check_fn)(void *ctx, const bn_sim_state *s, uint32_t tick);

/* Игра ботов: ticks тиков, nplayers игроков (бот p — сид seed + p) на карте map. Игра идёт
 * на копии карты (M5: мир меняется), сама map не меняется. Ввод пишется в rec (может быть
 * NULL), хэш состояния после каждого тика — в per_tick (может быть NULL). Возвращает
 * свёртку FNV-1a всех хэшей по тикам. s — рабочее состояние; s->world после вызова —
 * внутренняя копия (живёт до следующего вызова). 0 при нехватке памяти. */
uint64_t bn_replay_record_bots(bn_sim_state *s, const bn_world *map, uint64_t seed, uint32_t nplayers, uint32_t ticks,
                               bn_demo *rec, uint64_t *per_tick, bn_replay_check_fn check, void *ctx);

/* Проиграть демо на копии карты map. expect (может быть NULL) — хэши по тикам:
 * *first_mismatch — первый тик с расхождением или d->ticks, если расхождений нет. */
uint64_t bn_replay_play(bn_sim_state *s, const bn_world *map, const bn_demo *d, const uint64_t *expect,
                        uint32_t *first_mismatch);

#endif /* BN_DEMO_H */
