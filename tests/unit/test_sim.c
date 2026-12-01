/*
 * test_sim.c — replay-детерминизм: одинаковый ввод → одинаковый хэш на каждом тике.
 * Контрольный хэш BN_SIM_REPLAY_FNV зафиксирован константой, поэтому тест
 * проверяет и совпадение native и wasm.
 */
#include "bn_test.h"
#include <string.h>
#include "sim/bn_sim.h"
#include "core/bn_rng.h"

#define BN_SIM_REPLAY_FNV UINT64_C(0xde32b5c8e8d007ec)
#define REPLAY_TICKS 3600u     /* минута игры */

/* Детерминированный «игрок»: ввод из отдельного ГПСЧ (не из симуляции). */
static void scripted_inputs(bn_rng *gen, bn_input in[BN_MAX_PLAYERS], uint32_t np)
{
    memset(in, 0, sizeof(bn_input) * BN_MAX_PLAYERS);
    for (uint32_t p = 0; p < np; ++p) {
        in[p].fvel    = (int16_t)bn_rng_range(gen, -2048, 2048);
        in[p].svel    = (int16_t)bn_rng_range(gen, -2048, 2048);
        in[p].ang     = (uint16_t)bn_rng_u32(gen);
        in[p].horiz   = (int16_t)bn_rng_range(gen, -100, 100);
        in[p].buttons = bn_rng_u32(gen) & 0x3FFu;
    }
}

static uint64_t run_replay(uint64_t *hash_at_1000)
{
    static bn_sim_state s;
    bn_rng gen;
    bn_input in[BN_MAX_PLAYERS];
    bn_sim_init(&s, UINT64_C(0xB01D0000), 4);
    bn_rng_seed(&gen, 2026u, 11u);
    for (uint32_t t = 0; t < REPLAY_TICKS; ++t) {
        scripted_inputs(&gen, in, 4);
        bn_sim_tick(&s, in);
        if (t + 1 == 1000u && hash_at_1000) *hash_at_1000 = bn_sim_hash(&s);
    }
    BN_CHECK_EQ_I64(s.tick, REPLAY_TICKS);
    BN_CHECK_EQ_I64(bn_sim_clock(&s), REPLAY_TICKS * 2u);
    return bn_sim_hash(&s);
}

static void test_replay_stable(void)
{
    uint64_t h1000a = 0, h1000b = 0;
    uint64_t a = run_replay(&h1000a);
    uint64_t b = run_replay(&h1000b);
    BN_CHECK_EQ_U64(a, b);
    BN_CHECK_EQ_U64(h1000a, h1000b);
    printf("replay FNV-1a64 after %u ticks = 0x%016llx\n", REPLAY_TICKS, (unsigned long long)a);
    BN_CHECK_EQ_U64(a, BN_SIM_REPLAY_FNV);
}

static void test_input_changes_hash(void)
{
    static bn_sim_state s1, s2;
    bn_input in[BN_MAX_PLAYERS];
    memset(in, 0, sizeof in);
    bn_sim_init(&s1, 1u, 2);
    bn_sim_init(&s2, 1u, 2);
    bn_sim_tick(&s1, in);
    in[1].buttons = 1u;                     /* единственное отличие — бит у второго игрока */
    bn_sim_tick(&s2, in);
    BN_CHECK(bn_sim_hash(&s1) != bn_sim_hash(&s2));
}

int main(void)
{
    BN_RUN(test_replay_stable);
    BN_RUN(test_input_changes_hash);
    BN_TEST_MAIN_END();
}
