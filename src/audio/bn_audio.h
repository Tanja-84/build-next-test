/*
 * bn_audio.h — звук M5 (spec v2 §3.5 и §7 M5): свой целочисленный микшер, синтезированные
 * звуки и музыка. Устройство вывода — SDL3 (platform/plat_sdl.c), и в native, и в браузере
 * (Web Audio через SDL3); этот модуль только считает отсчёты, поэтому его выход одинаков на
 * native и wasm и проверяется эталонным хэшем (tests/unit/test_audio.c).
 *
 * Звуки — собственные ассеты (ADR-0001): синтезируются кодом при старте (bn_soundbank_make),
 * номера — sim/bn_sounds.h. Музыка — маленький трекер: 4 канала (бас, мелодия, арпеджио,
 * ударные), петля из 8 тактов, своя мелодия.
 *
 * 3D (как xyzsound в Duke3D, BUILD-REFERENCE §7.8, но своё): громкость падает с расстоянием
 * (Z делится на 16), панорама — по углу к источнику относительно взгляда, за спиной чуть
 * тише. Нет прямой видимости (cansee считает приложение) — тише и глуше (фильтр низких
 * частот, «мягче», чем в оригинале). Под водой — общий фильтр и тон ниже.
 *
 * Всё целочисленно: синус — таблица ядра, шум — свой LCG. Модуль проверяется sim_purity.
 */
#ifndef BN_AUDIO_H
#define BN_AUDIO_H

#include <stdint.h>
#include "core/bn_angle.h"
#include "sim/bn_sounds.h"

#define BN_AUDIO_RATE     44100     /* выход: стерео int16 */
#define BN_SFX_RATE       22050     /* звуки в банке: моно int16 */
#define BN_AUDIO_VOICES   32

typedef struct {
    const int16_t *data;
    int32_t        len;              /* отсчётов */
    int32_t        volume;           /* 0..256: собственная громкость звука */
} bn_sample;

typedef struct {
    bn_sample sfx[BN_SND_COUNT];
    int16_t  *storage;
    int32_t   total;                 /* отсчётов во всём банке */
} bn_soundbank;

/* Синтезировать все звуки. 0 — успех. */
int      bn_soundbank_make(bn_soundbank *b);
void     bn_soundbank_free(bn_soundbank *b);
uint64_t bn_soundbank_hash(const bn_soundbank *b);

/* ---- музыка ---- */
typedef struct {
    uint32_t pos;                    /* отсчёт внутри шага */
    int32_t  step;                   /* шаг 0..127 (16-е ноты, 8 тактов) */
    uint32_t phase[4];               /* фазы каналов */
    int32_t  env[4];                 /* огибающие, Q15 */
    int32_t  note[4];                /* текущие ноты (MIDI), −1 */
    uint32_t noise;
    int32_t  drum;                   /* 0 — нет, 1 бочка, 2 малый, 3 хэт */
    int32_t  lp;                     /* фильтр баса */
    uint32_t inc[128];               /* шаг фазы ноты (MIDI) при BN_AUDIO_RATE */
} bn_music;

/* ---- микшер ---- */
typedef struct {
    int32_t  active;
    int32_t  snd;
    uint32_t pos_q16, step_q16;
    int32_t  vol_l, vol_r;           /* 0..256 */
    int32_t  lp, lp_k;               /* фильтр низких частот (k Q15, 0 — выкл.) */
    int32_t  x, y, z;
    int32_t  sprite;                 /* за кем «следует» (обновляет приложение), −1 */
    int32_t  positional;
    int32_t  occluded;
    uint32_t age;
} bn_voice;

typedef struct {
    bn_voice            v[BN_AUDIO_VOICES];
    const bn_soundbank *bank;
    int32_t             lx, ly, lz;   /* слушатель */
    bn_angle            lang;
    int32_t             underwater;
    int32_t             sfx_vol, music_vol, master_vol;   /* 0..256 */
    int32_t             music_on;
    bn_music            music;
    int32_t             uw_l, uw_r;   /* общий фильтр под водой */
    uint32_t            rng, clock;
} bn_mixer;

void    bn_mixer_init(bn_mixer *m, const bn_soundbank *bank);
void    bn_mixer_listener(bn_mixer *m, int32_t x, int32_t y, int32_t z, bn_angle ang, int32_t underwater);
/* Звук в точке мира (sprite ≥ 0 — следовать за спрайтом). Возвращает номер голоса или −1. */
int32_t bn_mixer_play3d(bn_mixer *m, int32_t snd, int32_t x, int32_t y, int32_t z, int32_t sprite, int32_t occluded);
/* Звук «в голове» (интерфейс, свои шаги). */
int32_t bn_mixer_play2d(bn_mixer *m, int32_t snd, int32_t volume);
/* Сдвинуть источник (за спрайтом) и пересчитать громкость и панораму. */
void    bn_mixer_move(bn_mixer *m, int32_t voice, int32_t x, int32_t y, int32_t z, int32_t occluded);
void    bn_mixer_stop_all(bn_mixer *m);
/* Смешать frames кадров стерео (int16, чередование L, R). */
void    bn_mixer_mix(bn_mixer *m, int16_t *out, int32_t frames);

#endif /* BN_AUDIO_H */
