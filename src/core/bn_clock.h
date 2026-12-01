/*
 * bn_clock.h — фиксированный шаг симуляции (ADR-0003, «Fix Your Timestep»).
 *
 * Модуль чистый: системные часы сам не читает, время приходит параметром.
 * Поэтому его можно тестировать на синтетических кадрах (30/60/144/240 Гц, рывки).
 *
 * Чтобы при 60 Гц не было дрейфа (1e9/60 — не целое число), время накапливается в
 * единицах «нс × sim_hz», а один шаг равен 1e9 таких единиц. За ровно секунду
 * реального времени получается ровно sim_hz шагов.
 */
#ifndef BN_CLOCK_H
#define BN_CLOCK_H

#include <stdint.h>

#define BN_CLOCK_HZ             120   /* «часы» движка, как TICRATE в Build */
#define BN_SIM_HZ               60    /* шаг симуляции */
#define BN_CLOCKS_PER_TICK      (BN_CLOCK_HZ / BN_SIM_HZ)
#define BN_MAX_STEPS_PER_FRAME  8     /* защита от «спирали смерти» */

_Static_assert(BN_CLOCK_HZ % BN_SIM_HZ == 0, "BN_CLOCK_HZ must be a multiple of BN_SIM_HZ");

typedef struct {
    uint64_t acc;          /* накоплено, единицы: нс × sim_hz */
    uint64_t last_ns;
    uint32_t sim_hz;
    int32_t  max_steps;
    int32_t  started;
    uint32_t dropped;      /* сколько шагов отброшено защитой от спирали (диагностика) */
} bn_clock;

void    bn_clock_init(bn_clock *c, uint32_t sim_hz, int32_t max_steps);

/* Учесть текущее время и вернуть число шагов, которые нужно выполнить в этом
 * кадре (не больше max_steps; лишнее отбрасывается и считается в dropped). */
int32_t bn_clock_steps_due(bn_clock *c, uint64_t now_ns);

/* Отметить выполненный шаг. Вызывать после каждого bn_sim_tick. */
void    bn_clock_consume(bn_clock *c);

/* Доля между последним и следующим тиком, Q16 (0..65535), для интерполяции рендера. */
int32_t bn_clock_alpha_q16(const bn_clock *c);

/* Перевод времени из данных в тики симуляции (с округлением к ближайшему). */
static inline uint32_t bn_ms_to_ticks(uint32_t ms)
{
    return (uint32_t)(((uint64_t)ms * BN_SIM_HZ + 500u) / 1000u);
}

#endif /* BN_CLOCK_H */
