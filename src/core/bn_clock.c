#include "bn_clock.h"

#define NS_PER_SEC UINT64_C(1000000000)

void bn_clock_init(bn_clock *c, uint32_t sim_hz, int32_t max_steps)
{
    c->acc       = 0;
    c->last_ns   = 0;
    c->sim_hz    = sim_hz;
    c->max_steps = max_steps;
    c->started   = 0;
    c->dropped   = 0;
}

int32_t bn_clock_steps_due(bn_clock *c, uint64_t now_ns)
{
    if (!c->started) {
        c->started = 1;
        c->last_ns = now_ns;
        return 0;
    }
    uint64_t dt = now_ns > c->last_ns ? now_ns - c->last_ns : 0;   /* часы не идут назад */
    c->last_ns = now_ns;

    /* Пауза вкладки или отладчик: не пытаемся «догнать» минуты за один кадр. */
    if (dt > NS_PER_SEC) dt = NS_PER_SEC;

    c->acc += dt * c->sim_hz;
    uint64_t due = c->acc / NS_PER_SEC;
    if (due > (uint64_t)c->max_steps) {
        c->dropped += (uint32_t)(due - (uint64_t)c->max_steps);
        c->acc -= (due - (uint64_t)c->max_steps) * NS_PER_SEC;    /* остаток доли сохраняется */
        due = (uint64_t)c->max_steps;
    }
    return (int32_t)due;
}

void bn_clock_consume(bn_clock *c)
{
    if (c->acc >= NS_PER_SEC) c->acc -= NS_PER_SEC;
}

int32_t bn_clock_alpha_q16(const bn_clock *c)
{
    uint64_t frac = c->acc % NS_PER_SEC;
    return (int32_t)((frac << 16) / NS_PER_SEC);
}
