/*
 * test_clock.c — критерий приёмки M0 «ровно 60 тиков в секунду» на синтетических
 * кадрах: частота экрана и рывки не должны влиять на число шагов симуляции.
 */
#include "bn_test.h"
#include "core/bn_clock.h"

#define NS UINT64_C(1000000000)

/* Прогнать seconds секунд при заданной частоте кадров (в мГц, чтобы задать 59.94). */
static uint32_t run_fixed_rate(uint32_t fps_milli, uint32_t seconds)
{
    bn_clock c;
    bn_clock_init(&c, BN_SIM_HZ, BN_MAX_STEPS_PER_FRAME);
    uint64_t t = UINT64_C(123456789);               /* произвольное начало */
    uint32_t ticks = 0;
    bn_clock_steps_due(&c, t);
    uint64_t frames = (uint64_t)fps_milli * seconds / 1000u;
    for (uint64_t f = 1; f <= frames; ++f) {
        uint64_t now = t + f * NS * 1000u / fps_milli;
        int32_t n = bn_clock_steps_due(&c, now);
        for (int32_t i = 0; i < n; ++i) { bn_clock_consume(&c); ticks++; }
    }
    return ticks;
}

static void test_exact_rate_various_displays(void)
{
    static const uint32_t rates[] = { 30000, 59940, 60000, 75000, 120000, 144000, 165000, 240000 };
    for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; ++i) {
        uint32_t ticks = run_fixed_rate(rates[i], 10);
        printf("display %3u.%03u Hz -> %u ticks / 10 s\n", rates[i] / 1000u, rates[i] % 1000u, ticks);
        /* последний кадр может не дойти до границы секунды ровно — допуск 1 тик */
        BN_CHECK(ticks >= 599 && ticks <= 600);
    }
}

static void test_no_drift_one_hour(void)
{
    /* 60 Гц экран в течение часа: без накопленной ошибки */
    uint32_t ticks = run_fixed_rate(60000, 3600);
    BN_CHECK_EQ_I64(ticks, 60u * 3600u);
}

static void test_jitter_and_spiral_guard(void)
{
    bn_clock c;
    bn_clock_init(&c, BN_SIM_HZ, BN_MAX_STEPS_PER_FRAME);
    uint64_t t = 0;
    bn_clock_steps_due(&c, t);
    uint32_t ticks = 0;
    /* неровные кадры 5..30 мс, суммарно ровно 2 секунды */
    static const uint32_t dts_ms[] = { 5, 30, 12, 21, 16, 9, 27, 18, 14, 22, 16, 10 };   /* сумма 200 мс */
    for (int rep = 0; rep < 10; ++rep)
        for (unsigned i = 0; i < sizeof dts_ms / sizeof dts_ms[0]; ++i) {
            t += (uint64_t)dts_ms[i] * 1000000u;
            int32_t n = bn_clock_steps_due(&c, t);
            BN_CHECK(n >= 0 && n <= BN_MAX_STEPS_PER_FRAME);
            for (int32_t k = 0; k < n; ++k) { bn_clock_consume(&c); ticks++; }
        }
    BN_CHECK_EQ_I64(ticks, 120);

    /* «спираль смерти»: кадр 500 мс → не более 8 шагов, остальное отбрасывается */
    t += 500u * 1000000u;
    int32_t n = bn_clock_steps_due(&c, t);
    BN_CHECK_EQ_I64(n, BN_MAX_STEPS_PER_FRAME);
    BN_CHECK(c.dropped > 0);
    for (int32_t k = 0; k < n; ++k) bn_clock_consume(&c);

    /* время назад (смена часов) не ломает аккумулятор */
    BN_CHECK_EQ_I64(bn_clock_steps_due(&c, t - 1000000u), 0);
}

static void test_alpha(void)
{
    bn_clock c;
    bn_clock_init(&c, BN_SIM_HZ, BN_MAX_STEPS_PER_FRAME);
    bn_clock_steps_due(&c, 0);
    /* половина шага: 1/120 с */
    BN_CHECK_EQ_I64(bn_clock_steps_due(&c, NS / 120u), 0);
    int32_t a = bn_clock_alpha_q16(&c);
    BN_CHECK(a >= 32766 && a <= 32768);
    BN_CHECK_EQ_I64(bn_ms_to_ticks(1000), 60);
    BN_CHECK_EQ_I64(bn_ms_to_ticks(250), 15);
    BN_CHECK_EQ_I64(BN_CLOCKS_PER_TICK, 2);
}

int main(void)
{
    BN_RUN(test_exact_rate_various_displays);
    BN_RUN(test_no_drift_one_hour);
    BN_RUN(test_jitter_and_spiral_guard);
    BN_RUN(test_alpha);
    BN_TEST_MAIN_END();
}
