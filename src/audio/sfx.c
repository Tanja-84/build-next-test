/*
 * sfx.c — синтез звуков (собственные ассеты, ADR-0001): каждый звук — до 4 слоёв
 * (синус, квадрат, пила, шум с фильтром), с переходом частоты и огибающей. Целочисленно.
 */
#include "bn_audio.h"
#include "core/bn_hash.h"
#include <stdlib.h>
#include <string.h>

enum { W_SINE, W_SQUARE, W_SAW, W_NOISE, W_TRI };
enum { E_LIN, E_EXP, E_HOLD };

typedef struct {
    uint8_t wave, env;
    int16_t start, att, dur;        /* мс */
    int32_t f0, f1;                 /* Гц */
    int32_t amp;                    /* 0..32767 */
    int32_t lp;                     /* фильтр (k Q15, 0 — нет) */
    int32_t vib;                    /* вибрато, Гц */
} layer;

typedef struct { int16_t len_ms, volume; layer l[4]; } sfx_def;

#define L(w, e, st, at, du, f0, f1, amp, lp, vib) { (uint8_t)(w), (uint8_t)(e), st, at, du, f0, f1, amp, lp, vib }
#define NONE { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }

static const sfx_def k_sfx[BN_SND_COUNT] = {
    [BN_SND_NONE]         = { 10, 0, { NONE, NONE, NONE, NONE } },
    [BN_SND_PISTOL]       = { 220, 230, { L(W_NOISE, E_EXP, 0, 1, 180, 0, 0, 30000, 14000, 0), L(W_SINE, E_EXP, 0, 2, 140, 180, 60, 26000, 0, 0), NONE, NONE } },
    [BN_SND_LAUNCHER]     = { 500, 230, { L(W_NOISE, E_LIN, 0, 30, 450, 0, 0, 22000, 5000, 0), L(W_SAW, E_EXP, 0, 5, 300, 120, 60, 16000, 0, 0), L(W_SINE, E_LIN, 0, 10, 400, 300, 900, 9000, 0, 0), NONE } },
    [BN_SND_THROW]        = { 180, 170, { L(W_NOISE, E_LIN, 0, 40, 160, 0, 0, 16000, 9000, 0), NONE, NONE, NONE } },
    [BN_SND_EXPLOSION]    = { 1100, 256, { L(W_NOISE, E_EXP, 0, 4, 1050, 0, 0, 32000, 4500, 0), L(W_SINE, E_EXP, 0, 4, 700, 70, 30, 30000, 0, 0), L(W_NOISE, E_EXP, 0, 1, 200, 0, 0, 20000, 20000, 0), NONE } },
    [BN_SND_RICOCHET]     = { 260, 140, { L(W_SINE, E_EXP, 0, 1, 250, 2600, 1100, 14000, 0, 60), L(W_NOISE, E_EXP, 0, 1, 60, 0, 0, 12000, 18000, 0), NONE, NONE } },
    [BN_SND_BOUNCE]       = { 90, 150, { L(W_SINE, E_EXP, 0, 1, 80, 340, 180, 26000, 0, 0), L(W_NOISE, E_EXP, 0, 1, 30, 0, 0, 10000, 9000, 0), NONE, NONE } },
    [BN_SND_DOOR_MOVE]    = { 700, 170, { L(W_SQUARE, E_HOLD, 0, 60, 680, 70, 78, 9000, 0, 2), L(W_NOISE, E_HOLD, 0, 60, 680, 0, 0, 9000, 2500, 0), NONE, NONE } },
    [BN_SND_DOOR_STOP]    = { 300, 200, { L(W_SINE, E_EXP, 0, 1, 280, 190, 120, 26000, 0, 0), L(W_NOISE, E_EXP, 0, 1, 120, 0, 0, 16000, 6000, 0), NONE, NONE } },
    [BN_SND_LIFT_MOVE]    = { 900, 170, { L(W_SQUARE, E_HOLD, 0, 100, 880, 90, 100, 8000, 0, 3), L(W_SINE, E_HOLD, 0, 100, 880, 180, 200, 8000, 0, 0), NONE, NONE } },
    [BN_SND_SWITCH]       = { 80, 200, { L(W_SQUARE, E_EXP, 0, 1, 25, 1200, 1200, 14000, 0, 0), L(W_SQUARE, E_EXP, 40, 1, 25, 900, 900, 12000, 0, 0), NONE, NONE } },
    [BN_SND_LOCKED]       = { 300, 200, { L(W_SQUARE, E_HOLD, 0, 5, 280, 110, 105, 12000, 0, 0), NONE, NONE, NONE } },
    [BN_SND_PICKUP]       = { 200, 200, { L(W_SQUARE, E_EXP, 0, 1, 60, 880, 880, 10000, 0, 0), L(W_SQUARE, E_EXP, 60, 1, 60, 1108, 1108, 10000, 0, 0), L(W_SQUARE, E_EXP, 120, 1, 70, 1318, 1318, 10000, 0, 0), NONE } },
    [BN_SND_PICKUP_WEAPON]= { 400, 220, { L(W_SAW, E_EXP, 0, 2, 380, 220, 220, 9000, 0, 0), L(W_SAW, E_EXP, 0, 2, 380, 330, 330, 8000, 0, 0), L(W_NOISE, E_EXP, 0, 1, 80, 0, 0, 12000, 9000, 0), NONE } },
    [BN_SND_PICKUP_KEY]   = { 450, 220, { L(W_SINE, E_EXP, 0, 1, 120, 1318, 1318, 14000, 0, 0), L(W_SINE, E_EXP, 100, 1, 120, 1568, 1568, 14000, 0, 0), L(W_SINE, E_EXP, 200, 1, 120, 1976, 1976, 14000, 0, 0), L(W_SINE, E_EXP, 300, 1, 140, 2637, 2637, 12000, 0, 0) } },
    [BN_SND_PLAYER_PAIN]  = { 280, 220, { L(W_SAW, E_EXP, 0, 10, 260, 170, 110, 16000, 0, 8), L(W_NOISE, E_EXP, 0, 5, 150, 0, 0, 8000, 4000, 0), NONE, NONE } },
    [BN_SND_PLAYER_DIE]   = { 900, 240, { L(W_SAW, E_LIN, 0, 20, 880, 190, 60, 18000, 0, 10), L(W_NOISE, E_EXP, 0, 10, 500, 0, 0, 9000, 3000, 0), NONE, NONE } },
    [BN_SND_SPLASH]       = { 550, 200, { L(W_NOISE, E_EXP, 0, 8, 530, 0, 0, 26000, 7000, 0), L(W_SINE, E_EXP, 0, 4, 200, 400, 150, 9000, 0, 0), NONE, NONE } },
    [BN_SND_TELEPORT]     = { 700, 210, { L(W_SINE, E_LIN, 0, 30, 650, 300, 1500, 14000, 0, 40), L(W_SQUARE, E_LIN, 0, 30, 650, 150, 750, 6000, 0, 20), NONE, NONE } },
    [BN_SND_SECRET]       = { 750, 220, { L(W_TRI, E_EXP, 0, 2, 200, 523, 523, 16000, 0, 0), L(W_TRI, E_EXP, 150, 2, 200, 659, 659, 16000, 0, 0), L(W_TRI, E_EXP, 300, 2, 200, 784, 784, 16000, 0, 0), L(W_TRI, E_EXP, 450, 2, 280, 1046, 1046, 16000, 0, 0) } },
    [BN_SND_LEVEL_DONE]   = { 1300, 230, { L(W_SQUARE, E_HOLD, 0, 5, 250, 392, 392, 10000, 0, 0), L(W_SQUARE, E_HOLD, 260, 5, 250, 523, 523, 10000, 0, 0), L(W_SQUARE, E_HOLD, 520, 5, 700, 659, 659, 10000, 0, 6), L(W_TRI, E_HOLD, 520, 5, 700, 330, 330, 12000, 0, 0) } },
    [BN_SND_TROOPER_ALERT]= { 350, 220, { L(W_SAW, E_HOLD, 0, 10, 140, 260, 300, 14000, 0, 5), L(W_SAW, E_EXP, 160, 10, 170, 300, 210, 14000, 0, 5), L(W_NOISE, E_EXP, 0, 5, 300, 0, 0, 5000, 3000, 0), NONE } },
    [BN_SND_TROOPER_PAIN] = { 220, 220, { L(W_SAW, E_EXP, 0, 5, 200, 230, 150, 15000, 0, 9), NONE, NONE, NONE } },
    [BN_SND_TROOPER_DIE]  = { 700, 230, { L(W_SAW, E_LIN, 0, 10, 680, 240, 70, 16000, 0, 12), L(W_NOISE, E_EXP, 0, 5, 300, 0, 0, 7000, 3500, 0), NONE, NONE } },
    [BN_SND_TROOPER_SHOT] = { 240, 210, { L(W_NOISE, E_EXP, 0, 1, 200, 0, 0, 28000, 9000, 0), L(W_SINE, E_EXP, 0, 2, 150, 140, 50, 24000, 0, 0), NONE, NONE } },
    [BN_SND_DRONE_ALERT]  = { 320, 200, { L(W_SQUARE, E_HOLD, 0, 2, 100, 1400, 1400, 9000, 0, 0), L(W_SQUARE, E_HOLD, 150, 2, 150, 1050, 1050, 9000, 0, 0), NONE, NONE } },
    [BN_SND_DRONE_DIE]    = { 800, 230, { L(W_NOISE, E_EXP, 0, 2, 780, 0, 0, 22000, 9000, 0), L(W_SQUARE, E_LIN, 0, 2, 500, 900, 80, 9000, 0, 30), NONE, NONE } },
    [BN_SND_DRONE_SHOT]   = { 280, 200, { L(W_SINE, E_EXP, 0, 1, 260, 1800, 400, 20000, 0, 0), L(W_SQUARE, E_EXP, 0, 1, 120, 900, 200, 6000, 0, 0), NONE, NONE } },
    [BN_SND_PLASMA_HIT]   = { 240, 190, { L(W_NOISE, E_EXP, 0, 1, 220, 0, 0, 18000, 16000, 0), L(W_SINE, E_EXP, 0, 1, 120, 600, 1200, 8000, 0, 0), NONE, NONE } },
    [BN_SND_GLASS]        = { 450, 200, { L(W_NOISE, E_EXP, 0, 1, 250, 0, 0, 22000, 26000, 0), L(W_SINE, E_EXP, 40, 1, 200, 3200, 3000, 9000, 0, 0), L(W_SINE, E_EXP, 120, 1, 250, 4100, 3900, 8000, 0, 0), NONE } },
    [BN_SND_QUAKE]        = { 1600, 240, { L(W_NOISE, E_HOLD, 0, 200, 1580, 0, 0, 26000, 1200, 0), L(W_SINE, E_HOLD, 0, 200, 1580, 45, 35, 20000, 0, 4), NONE, NONE } },
    [BN_SND_DEMOLISH]     = { 1500, 256, { L(W_NOISE, E_EXP, 0, 4, 1450, 0, 0, 32000, 3500, 0), L(W_SINE, E_EXP, 0, 4, 1000, 60, 25, 30000, 0, 0), L(W_NOISE, E_EXP, 300, 50, 900, 0, 0, 12000, 12000, 0), NONE } },
    [BN_SND_TRAIN]        = { 800, 200, { L(W_SQUARE, E_HOLD, 0, 20, 760, 233, 233, 9000, 0, 2), L(W_SQUARE, E_HOLD, 0, 20, 760, 294, 294, 9000, 0, 2), NONE, NONE } },
    [BN_SND_EMPTY]        = { 50, 160, { L(W_SQUARE, E_EXP, 0, 1, 30, 2000, 2000, 10000, 0, 0), NONE, NONE, NONE } },
    [BN_SND_STARTER]      = { 90, 190, { L(W_NOISE, E_EXP, 0, 1, 18, 0, 0, 26000, 28000, 0), L(W_SQUARE, E_EXP, 0, 1, 12, 2400, 1800, 9000, 0, 0), L(W_NOISE, E_EXP, 38, 1, 16, 0, 0, 17000, 22000, 0), NONE } },
    [BN_SND_TUBE_ON]      = { 320, 170, { L(W_SQUARE, E_EXP, 0, 1, 280, 100, 100, 9000, 0, 0), L(W_SINE, E_EXP, 0, 1, 200, 2300, 1900, 7000, 0, 0), L(W_NOISE, E_EXP, 0, 1, 70, 0, 0, 12000, 20000, 0), NONE } },
    [BN_SND_HUM]          = { 1600, 160, { L(W_SINE, E_HOLD, 0, 400, 1580, 60, 60, 16000, 0, 1), L(W_SINE, E_HOLD, 0, 400, 1580, 120, 121, 9000, 0, 0), L(W_NOISE, E_HOLD, 0, 400, 1580, 0, 0, 4000, 900, 0), NONE } },
};

static int32_t tri(uint32_t ph)
{
    const int32_t x = (int32_t)(ph >> 16);                 /* 0..65535 */
    return x < 32768 ? (x * 2 - 32768) : (98303 - x * 2);
}

static void render_layer(const layer *l, int16_t *buf, int32_t n, int32_t *acc, uint32_t *noise)
{
    if (l->amp == 0 || l->dur <= 0) return;
    const int32_t s0 = l->start * BN_SFX_RATE / 1000, sn = l->dur * BN_SFX_RATE / 1000, sa = l->att * BN_SFX_RATE / 1000 + 1;
    uint32_t ph = 0;
    int32_t lp = 0;
    (void)buf;
    for (int32_t i = 0; i < sn && s0 + i < n; ++i) {
        /* частота: линейно f0 → f1, вибрато 6 Гц */
        int64_t f = l->f0 + (int64_t)(l->f1 - l->f0) * i / sn;
        if (l->vib) f += (int64_t)l->vib * bn_sin((bn_angle)((uint64_t)i * 6 * 4294967296u / BN_SFX_RATE)) / (1 << 30);
        ph += (uint32_t)((uint64_t)(f < 1 ? 1 : f) * 4294967296u / BN_SFX_RATE);
        int32_t s;
        switch (l->wave) {
        case W_SINE:   s = bn_sin(ph) >> 15; break;
        case W_SQUARE: s = (ph < 0x80000000u) ? 24000 : -24000; break;
        case W_SAW:    s = (int32_t)(ph >> 16) - 32768; break;
        case W_TRI:    s = tri(ph); break;
        default:
            *noise = *noise * 1664525u + 1013904223u;
            s = (int32_t)(*noise >> 16) - 32768;
            break;
        }
        if (l->lp) { lp += (int32_t)(((int64_t)(s - lp) * l->lp) >> 15); s = lp; }
        /* огибающая, Q15 */
        int32_t e;
        if (i < sa) e = (int32_t)((int64_t)i * 32767 / sa);
        else {
            const int32_t rest = sn - sa, k = i - sa;           /* 0..rest */
            const int32_t x = rest > 0 ? (int32_t)((int64_t)(rest - k) * 32767 / rest) : 0;   /* 1 → 0 */
            if (l->env == E_EXP) e = (int32_t)((int64_t)x * x >> 15);
            else if (l->env == E_HOLD) e = k < rest * 4 / 5 ? 32767 : (int32_t)((int64_t)(rest - k) * 32767 / (rest / 5 + 1));
            else e = x;
        }
        acc[s0 + i] += (int32_t)(((int64_t)s * e >> 15) * l->amp >> 15);
    }
}

int bn_soundbank_make(bn_soundbank *b)
{
    memset(b, 0, sizeof *b);
    int32_t total = 0;
    for (int32_t k = 0; k < BN_SND_COUNT; ++k) total += k_sfx[k].len_ms * BN_SFX_RATE / 1000 + 1;
    b->storage = (int16_t *)calloc((size_t)total, sizeof(int16_t));
    int32_t *acc = (int32_t *)malloc(sizeof(int32_t) * (size_t)(2 * BN_SFX_RATE));
    if (!b->storage || !acc) { free(acc); bn_soundbank_free(b); return -1; }
    int32_t at = 0;
    uint32_t noise = 0x5eed1234u;
    for (int32_t k = 0; k < BN_SND_COUNT; ++k) {
        const sfx_def *d = &k_sfx[k];
        int32_t n = d->len_ms * BN_SFX_RATE / 1000 + 1;
        if (n > 2 * BN_SFX_RATE) n = 2 * BN_SFX_RATE;
        memset(acc, 0, sizeof(int32_t) * (size_t)n);
        for (int32_t li = 0; li < 4; ++li) render_layer(&d->l[li], NULL, n, acc, &noise);
        int16_t *out = b->storage + at;
        for (int32_t i = 0; i < n; ++i) out[i] = (int16_t)(acc[i] > 32767 ? 32767 : (acc[i] < -32768 ? -32768 : acc[i]));
        b->sfx[k].data = out;
        b->sfx[k].len = n;
        b->sfx[k].volume = d->volume;
        at += n;
    }
    b->total = at;
    free(acc);
    return 0;
}

void bn_soundbank_free(bn_soundbank *b)
{
    free(b->storage);
    memset(b, 0, sizeof *b);
}

uint64_t bn_soundbank_hash(const bn_soundbank *b)
{
    uint64_t h = BN_HASH_INIT;
    for (int32_t k = 0; k < BN_SND_COUNT; ++k) {
        h = bn_hash_u32(h, (uint32_t)b->sfx[k].len);
        for (int32_t i = 0; i < b->sfx[k].len; ++i) h = bn_hash_u32(h, (uint32_t)(uint16_t)b->sfx[k].data[i]);
    }
    return h;
}
