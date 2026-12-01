/*
 * test_audio.c — звук M5: банк синтезированных звуков, 3D-панорама и затухание, «за
 * стеной» (тише и глуше), под водой, вытеснение голосов; эталонные хэши банка и смешанного
 * фрагмента со звуками и музыкой — одинаковы на native и wasm.
 */
#include "bn_test.h"
#include <stdio.h>
#include <string.h>
#include "audio/bn_audio.h"
#include "core/bn_hash.h"

/* Эталоны: при намеренном изменении звука — обновить отдельным коммитом с записью в DEVLOG. */
#define BN_SOUNDBANK_FNV UINT64_C(0x42747d0674a5be64)
#define BN_MIX_FNV       UINT64_C(0x7fd56c3b019aeacb)

static bn_soundbank g_bank;
static bn_mixer g_mix;
static int16_t g_buf[2 * BN_AUDIO_RATE * 2];

static void test_bank(void)
{
    BN_CHECK(bn_soundbank_make(&g_bank) == 0);
    int silent = 0;
    for (int32_t k = 1; k < BN_SND_COUNT; ++k) {
        int32_t peak = 0;
        for (int32_t i = 0; i < g_bank.sfx[k].len; ++i) {
            const int32_t a = g_bank.sfx[k].data[i] < 0 ? -g_bank.sfx[k].data[i] : g_bank.sfx[k].data[i];
            if (a > peak) peak = a;
        }
        if (peak < 2000) { printf("sound %d is almost silent (peak %d)\n", (int)k, (int)peak); silent++; }
    }
    BN_CHECK_EQ_I64(silent, 0);
    const uint64_t h = bn_soundbank_hash(&g_bank);
    printf("soundbank: %d sounds, %d samples (%.1f s), FNV=0x%016llx\n", (int)BN_SND_COUNT, (int)g_bank.total,
           (double)g_bank.total / BN_SFX_RATE, (unsigned long long)h);
    BN_CHECK_EQ_U64(h, BN_SOUNDBANK_FNV);
}

static void test_spatial(void)
{
    bn_mixer_init(&g_mix, &g_bank);
    bn_mixer_listener(&g_mix, 0, 0, 0, 0, 0);                  /* смотрит на восток (+X) */
    const int32_t front = bn_mixer_play3d(&g_mix, BN_SND_PISTOL, 1000, 0, 0, -1, 0);
    const int32_t right = bn_mixer_play3d(&g_mix, BN_SND_PISTOL, 0, 1000, 0, -1, 0);    /* юг — справа */
    const int32_t left = bn_mixer_play3d(&g_mix, BN_SND_PISTOL, 0, -1000, 0, -1, 0);
    const int32_t back = bn_mixer_play3d(&g_mix, BN_SND_PISTOL, -1000, 0, 0, -1, 0);
    const int32_t far = bn_mixer_play3d(&g_mix, BN_SND_PISTOL, 30000, 0, 0, -1, 0);
    const int32_t wall = bn_mixer_play3d(&g_mix, BN_SND_PISTOL, 1000, 0, 0, -1, 1);
    const bn_voice *v = g_mix.v;
    printf("pan: front %d/%d right %d/%d left %d/%d back %d/%d far %d/%d occluded %d/%d lp %d\n",
           v[front].vol_l, v[front].vol_r, v[right].vol_l, v[right].vol_r, v[left].vol_l, v[left].vol_r,
           v[back].vol_l, v[back].vol_r, v[far].vol_l, v[far].vol_r, v[wall].vol_l, v[wall].vol_r, v[wall].lp_k);
    BN_CHECK_EQ_I64(v[front].vol_l, v[front].vol_r);
    BN_CHECK(v[right].vol_r > v[right].vol_l * 2);
    BN_CHECK(v[left].vol_l > v[left].vol_r * 2);
    BN_CHECK(v[back].vol_l < v[front].vol_l && v[back].vol_l == v[back].vol_r);
    BN_CHECK(v[far].vol_l == 0 && v[far].vol_r == 0);
    BN_CHECK(v[wall].vol_l < v[front].vol_l && v[wall].lp_k > 0);
    /* за спрайтом: подвинули — громкость пересчитана */
    bn_mixer_move(&g_mix, front, 8000, 0, 0, 0);
    BN_CHECK(g_mix.v[front].vol_l < v[back].vol_l);
    /* голосов не больше 32: старые вытесняются */
    for (int i = 0; i < 40; ++i) bn_mixer_play3d(&g_mix, BN_SND_SWITCH, 100, 0, 0, -1, 0);
    int active = 0;
    for (int i = 0; i < BN_AUDIO_VOICES; ++i) active += g_mix.v[i].active;
    BN_CHECK_EQ_I64(active, BN_AUDIO_VOICES);
}

static uint64_t mix_scene(int underwater, int32_t *peak)
{
    bn_mixer_init(&g_mix, &g_bank);
    bn_mixer_listener(&g_mix, 0, 0, 0, 0, underwater);
    uint64_t h = BN_HASH_INIT;
    *peak = 0;
    for (int32_t chunk = 0; chunk < 8; ++chunk) {          /* 8 × 0,25 с */
        if (chunk == 0) bn_mixer_play3d(&g_mix, BN_SND_PISTOL, 900, 300, 0, -1, 0);
        if (chunk == 1) bn_mixer_play3d(&g_mix, BN_SND_EXPLOSION, 3000, -2000, 0, -1, 1);
        if (chunk == 3) bn_mixer_play2d(&g_mix, BN_SND_PICKUP, 256);
        if (chunk == 5) bn_mixer_play3d(&g_mix, BN_SND_DOOR_MOVE, -600, 0, 0, -1, 0);
        const int32_t n = BN_AUDIO_RATE / 4;
        bn_mixer_mix(&g_mix, g_buf, n);
        for (int32_t i = 0; i < 2 * n; ++i) {
            h = bn_hash_u32(h, (uint32_t)(uint16_t)g_buf[i]);
            const int32_t a = g_buf[i] < 0 ? -g_buf[i] : g_buf[i];
            if (a > *peak) *peak = a;
        }
    }
    return h;
}

static void test_mix(void)
{
    int32_t peak = 0, peak_uw = 0;
    const uint64_t a = mix_scene(0, &peak), b = mix_scene(0, &peak), uw = mix_scene(1, &peak_uw);
    printf("mix: 2 s FNV=0x%016llx peak %d, underwater peak %d\n", (unsigned long long)a, (int)peak, (int)peak_uw);
    BN_CHECK_EQ_U64(a, b);
    BN_CHECK(uw != a);
    BN_CHECK(peak > 4000 && peak < 32767);
    BN_CHECK_EQ_U64(a, BN_MIX_FNV);
}

int main(void)
{
    BN_RUN(test_bank);
    BN_RUN(test_spatial);
    BN_RUN(test_mix);
    bn_soundbank_free(&g_bank);
    BN_TEST_MAIN_END();
}
