/*
 * mixer.c — микшер и музыка (см. bn_audio.h). Целочисленно, детерминированно.
 */
#include "bn_audio.h"
#include "core/bn_fixed.h"
#include <string.h>

#define MIN_DIST  512                /* ближе — полная громкость */
#define MAX_DIST  20000              /* дальше — тишина */

/* ---- музыка: трекер на 4 канала, 8 тактов по 16 шагов, 125 ударов в минуту ---- */

#define STEP_SAMPLES (BN_AUDIO_RATE * 60 / 125 / 4)
#define R (-1)

/* Мелодия (MIDI), своя: ля минор, A–F–C–G по два такта. */
static const int8_t k_lead[128] = {
    69,R,R,72,R,R,74,R, 76,R,R,74,72,R,69,R,   67,R,R,69,R,R,R,R, R,R,72,R,74,R,R,R,
    72,R,R,69,R,R,65,R, 69,R,R,72,R,74,72,R,   69,R,R,R,R,R,R,R, 67,R,69,R,72,R,R,R,
    76,R,R,74,R,R,72,R, 74,R,R,76,R,79,R,R,    76,R,R,R,74,R,72,R, R,R,74,R,76,R,R,R,
    74,R,R,71,R,R,67,R, 71,R,R,74,R,79,R,77,   76,R,R,74,R,R,71,R, 74,R,R,R,72,R,71,R,
};
static const int8_t k_root[8] = { 45, 45, 41, 41, 48, 48, 43, 43 };          /* A A F F C C G G */
static const int8_t k_chord[8][3] = { {57,60,64},{57,60,64},{53,57,60},{53,57,60},{60,64,67},{60,64,67},{55,59,62},{55,59,62} };

/* Шаг фазы ноты при BN_AUDIO_RATE: 440 Гц · 2^((n−69)/12), считается целочисленно. */
static uint32_t note_inc(int32_t n)
{
    uint64_t inc = (uint64_t)440 * 4294967296u / BN_AUDIO_RATE;   /* A4 */
    if (n >= 69) for (int32_t i = 69; i < n; ++i) inc = inc * 1059463u / 1000000u;
    else for (int32_t i = n; i < 69; ++i) inc = inc * 1000000u / 1059463u;
    return (uint32_t)inc;
}

static void music_step(bn_music *mu)
{
    const int32_t bar = mu->step / 16, st = mu->step % 16;
    /* бас: восьмые, корень и квинта */
    mu->note[0] = (st % 2 == 0) ? k_root[bar] + ((st % 8 == 6) ? 7 : 0) : mu->note[0];
    if (st % 2 == 0) mu->env[0] = 32767;
    /* мелодия */
    if (k_lead[mu->step] >= 0) { mu->note[1] = k_lead[mu->step]; mu->env[1] = 32767; }
    /* арпеджио: тона аккорда шестнадцатыми */
    mu->note[2] = k_chord[bar][st % 3] + 12 * ((st / 3) % 2);
    mu->env[2] = 20000;
    /* ударные: бочка 1 и 3, малый 2 и 4, хэт каждую восьмую */
    mu->drum = (st == 0 || st == 8 || st == 10) ? 1 : (st == 4 || st == 12) ? 2 : (st % 2 == 0) ? 3 : 0;
    if (mu->drum) { mu->env[3] = 32767; mu->phase[3] = 0; }
}

static int32_t music_sample(bn_music *mu)
{
    if (mu->pos == 0) music_step(mu);
    int32_t out = 0;
    /* бас: треугольник с фильтром */
    if (mu->note[0] >= 0) {
        mu->phase[0] += mu->inc[mu->note[0] & 127];
        const int32_t x = (int32_t)(mu->phase[0] >> 16);
        const int32_t t = x < 32768 ? x * 2 - 32768 : 98303 - x * 2;
        mu->lp += (t - mu->lp) / 4;
        out += (int32_t)((int64_t)mu->lp * mu->env[0] >> 16);
        mu->env[0] -= mu->env[0] >> 13;
    }
    /* мелодия: квадрат 25 % */
    if (mu->note[1] >= 0) {
        mu->phase[1] += mu->inc[mu->note[1] & 127];
        const int32_t s = mu->phase[1] < 0x40000000u ? 9000 : -3000;
        out += (int32_t)((int64_t)s * mu->env[1] >> 15);
        mu->env[1] -= mu->env[1] >> 12;
    }
    /* арпеджио: тихий квадрат */
    {
        mu->phase[2] += mu->inc[mu->note[2] & 127];
        const int32_t s = mu->phase[2] < 0x80000000u ? 2600 : -2600;
        out += (int32_t)((int64_t)s * mu->env[2] >> 15);
        mu->env[2] -= mu->env[2] >> 10;
    }
    /* ударные */
    if (mu->drum && mu->env[3] > 16) {
        mu->noise = mu->noise * 1664525u + 1013904223u;
        const int32_t nz = (int32_t)(mu->noise >> 16) - 32768;
        int32_t s;
        if (mu->drum == 1) {                                   /* бочка: синус с падающей частотой */
            mu->phase[3] += (uint32_t)(((uint64_t)(40 + (mu->env[3] >> 8)) * 4294967296u) / BN_AUDIO_RATE);
            s = (bn_sin(mu->phase[3]) >> 16) * 2;
            mu->env[3] -= mu->env[3] >> 10;
        } else if (mu->drum == 2) {
            s = nz / 3;
            mu->env[3] -= mu->env[3] >> 10;
        } else {
            s = nz / 8;
            mu->env[3] -= mu->env[3] >> 8;
        }
        out += (int32_t)((int64_t)s * mu->env[3] >> 15);
    }
    if (++mu->pos >= STEP_SAMPLES) { mu->pos = 0; mu->step = (mu->step + 1) & 127; }
    return out;
}

/* ---- микшер ---- */

void bn_mixer_init(bn_mixer *m, const bn_soundbank *bank)
{
    memset(m, 0, sizeof *m);
    m->bank = bank;
    m->sfx_vol = 160;
    m->music_vol = 90;
    m->master_vol = 256;
    m->music_on = 1;
    m->rng = 0xA5D10u;
    for (int32_t i = 0; i < 4; ++i) m->music.note[i] = -1;
    for (int32_t n = 0; n < 128; ++n) m->music.inc[n] = note_inc(n);
    m->music.note[2] = 57;
    m->music.noise = 77;
}

void bn_mixer_listener(bn_mixer *m, int32_t x, int32_t y, int32_t z, bn_angle ang, int32_t underwater)
{
    m->lx = x; m->ly = y; m->lz = z;
    m->lang = ang;
    m->underwater = underwater;
}

/* Громкость и панорама голоса по положению. */
static void spatialize(bn_mixer *m, bn_voice *v)
{
    const int32_t base = m->bank->sfx[v->snd].volume;
    if (!v->positional) { v->vol_l = v->vol_r = base; v->lp_k = 0; return; }
    const int64_t dx = (int64_t)v->x - m->lx, dy = (int64_t)v->y - m->ly, dz = ((int64_t)v->z - m->lz) / 16;
    int64_t d = (int64_t)bn_isqrt64((uint64_t)(dx * dx + dy * dy + dz * dz));
    if (v->occluded) d += MAX_DIST / 8;
    int64_t g;                                                /* 0..256, по квадрату расстояния — мягче вдали */
    if (d <= MIN_DIST) g = 256;
    else if (d >= MAX_DIST) g = 0;
    else { const int64_t x = (int64_t)(MAX_DIST - d) * 256 / (MAX_DIST - MIN_DIST); g = x * x / 256; }
    int32_t pl = 256, pr = 256;
    if (dx || dy) {
        const bn_angle rel = bn_atan2(dy, dx) - m->lang;
        const int32_t sn = bn_sin_lerp(rel) >> 22, cs = bn_cos_lerp(rel) >> 22;   /* ±256 */
        if (sn > 0) pl -= sn * 160 / 256; else pr += sn * 160 / 256;              /* справа (+) — тише слева */
        if (cs < 0) { pl += cs / 5; pr += cs / 5; }                               /* за спиной — тише */
    }
    v->vol_l = (int32_t)(g * pl / 256 * base / 256);
    v->vol_r = (int32_t)(g * pr / 256 * base / 256);
    v->lp_k = v->occluded ? 7000 : 0;
}

static int32_t alloc_voice(bn_mixer *m)
{
    int32_t best = -1;
    uint32_t oldest = 0;
    for (int32_t i = 0; i < BN_AUDIO_VOICES; ++i) {
        if (!m->v[i].active) return i;
        const uint32_t age = m->clock - m->v[i].age;
        if (best < 0 || age > oldest) { best = i; oldest = age; }
    }
    return best;
}

static int32_t start_voice(bn_mixer *m, int32_t snd, int32_t positional, int32_t x, int32_t y, int32_t z, int32_t sprite, int32_t occluded)
{
    if (!m->bank || snd <= 0 || snd >= BN_SND_COUNT || !m->bank->sfx[snd].len) return -1;
    const int32_t i = alloc_voice(m);
    bn_voice *v = &m->v[i];
    memset(v, 0, sizeof *v);
    v->active = 1;
    v->snd = snd;
    v->positional = positional;
    v->x = x; v->y = y; v->z = z;
    v->sprite = sprite;
    v->occluded = occluded;
    v->age = m->clock;
    /* тон: случайный разброс ±4 %, под водой ниже */
    m->rng = m->rng * 1103515245u + 12345u;
    int64_t pitch = 65536 + (int32_t)((m->rng >> 16) % 5243) - 2621;
    if (m->underwater) pitch = pitch * 3 / 4;
    v->step_q16 = (uint32_t)((int64_t)BN_SFX_RATE * pitch / BN_AUDIO_RATE);
    spatialize(m, v);
    return i;
}

int32_t bn_mixer_play3d(bn_mixer *m, int32_t snd, int32_t x, int32_t y, int32_t z, int32_t sprite, int32_t occluded)
{
    return start_voice(m, snd, 1, x, y, z, sprite, occluded);
}

int32_t bn_mixer_play2d(bn_mixer *m, int32_t snd, int32_t volume)
{
    const int32_t i = start_voice(m, snd, 0, 0, 0, 0, -1, 0);
    if (i >= 0) { m->v[i].vol_l = m->v[i].vol_l * volume / 256; m->v[i].vol_r = m->v[i].vol_r * volume / 256; }
    return i;
}

void bn_mixer_move(bn_mixer *m, int32_t voice, int32_t x, int32_t y, int32_t z, int32_t occluded)
{
    if (voice < 0 || voice >= BN_AUDIO_VOICES || !m->v[voice].active) return;
    bn_voice *v = &m->v[voice];
    v->x = x; v->y = y; v->z = z;
    v->occluded = occluded;
    spatialize(m, v);
}

void bn_mixer_stop_all(bn_mixer *m)
{
    for (int32_t i = 0; i < BN_AUDIO_VOICES; ++i) m->v[i].active = 0;
}

/* Мягкий ограничитель: выше 24000 — сжатие 1:4, затем жёсткий предел int16. */
static int32_t soft_limit(int32_t x)
{
    if (x > 24000) x = 24000 + (x - 24000) / 4;
    else if (x < -24000) x = -24000 + (x + 24000) / 4;
    return x > 32767 ? 32767 : (x < -32768 ? -32768 : x);
}

void bn_mixer_mix(bn_mixer *m, int16_t *out, int32_t frames)
{
    for (int32_t i = 0; i < BN_AUDIO_VOICES; ++i) if (m->v[i].active && m->v[i].positional) spatialize(m, &m->v[i]);
    for (int32_t f = 0; f < frames; ++f) {
        int32_t l = 0, r = 0;
        for (int32_t i = 0; i < BN_AUDIO_VOICES; ++i) {
            bn_voice *v = &m->v[i];
            if (!v->active) continue;
            const bn_sample *smp = &m->bank->sfx[v->snd];
            const uint32_t idx = v->pos_q16 >> 16;
            if ((int32_t)idx + 1 >= smp->len) { v->active = 0; continue; }
            const int32_t a = smp->data[idx], b = smp->data[idx + 1];
            int32_t s = a + (int32_t)(((int64_t)(b - a) * (int32_t)(v->pos_q16 & 0xFFFFu)) >> 16);
            if (v->lp_k) { v->lp += (int32_t)(((int64_t)(s - v->lp) * v->lp_k) >> 15); s = v->lp; }
            l += s * v->vol_l;
            r += s * v->vol_r;
            v->pos_q16 += v->step_q16;
        }
        l = (int32_t)((int64_t)(l >> 8) * m->sfx_vol >> 8);
        r = (int32_t)((int64_t)(r >> 8) * m->sfx_vol >> 8);
        if (m->music_on) {
            const int32_t mu = (int32_t)((int64_t)music_sample(&m->music) * m->music_vol >> 8);
            l += mu;
            r += mu;
        }
        if (m->underwater) {
            m->uw_l += (l - m->uw_l) / 6;
            m->uw_r += (r - m->uw_r) / 6;
            l = m->uw_l;
            r = m->uw_r;
        }
        l = soft_limit((int32_t)((int64_t)l * m->master_vol >> 8));
        r = soft_limit((int32_t)((int64_t)r * m->master_vol >> 8));
        out[2 * f] = (int16_t)l;
        out[2 * f + 1] = (int16_t)r;
    }
    m->clock += (uint32_t)frames;
}
