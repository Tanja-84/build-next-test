/*
 * bn_platform.h — граница между движком и ОС или браузером.
 * Реализация: plat_sdl.c (SDL3, native и web). Код за этой границей не знает про SDL.
 */
#ifndef BN_PLATFORM_H
#define BN_PLATFORM_H

#include <stdint.h>
#include "core/bn_keys.h"

typedef struct {
    const char *title;
    int32_t     width, height;   /* размер окна в логических пикселях */
    int32_t     headless;        /* без окна и GL: только часы (тесты, CI) */
    int32_t     vsync;
} bn_plat_config;

/* Удерживаемые клавиши (bn_plat_events.keys). Раскладка — в plat_sdl.c. */
enum {
    BN_KEY_FORWARD   = 1u << 0,   /* W, ↑ */
    BN_KEY_BACK      = 1u << 1,   /* S, ↓ */
    BN_KEY_LEFT      = 1u << 2,   /* A — шаг влево */
    BN_KEY_RIGHT     = 1u << 3,   /* D — шаг вправо */
    BN_KEY_UP        = 1u << 4,   /* E, пробел — вверх */
    BN_KEY_DOWN      = 1u << 5,   /* Q, C — вниз */
    BN_KEY_TURN_L    = 1u << 6,   /* ← */
    BN_KEY_TURN_R    = 1u << 7,   /* → */
    BN_KEY_LOOK_UP   = 1u << 8,   /* PgUp */
    BN_KEY_LOOK_DOWN = 1u << 9,   /* PgDn */
    BN_KEY_RUN       = 1u << 10,  /* Shift */
    BN_KEY_CENTER    = 1u << 11,  /* Home — горизонт по центру */
    /* сырые клавиши для режима игрока (M4): смысл задаёт приложение */
    BN_KEY_SPACE     = 1u << 12,
    BN_KEY_E         = 1u << 13,
    BN_KEY_Q         = 1u << 14,
    BN_KEY_C         = 1u << 15,  /* C */
    BN_KEY_J         = 1u << 16,
    /* M5: бой */
    BN_KEY_FIRE      = 1u << 17,  /* Ctrl, F, левая кнопка мыши (когда мышь захвачена) */
    BN_KEY_1         = 1u << 18,
    BN_KEY_2         = 1u << 19,
    BN_KEY_3         = 1u << 20
};

#define BN_PLAT_MAX_KEYQ 32
#define BN_PLAT_MAX_BTNQ 16

typedef struct {
    int32_t  quit;
    int32_t  toggle_fullscreen;
    int32_t  toggle_scanlines;
    int32_t  toggle_view;       /* F3: 3D → карта → тестовый кадр */
    int32_t  toggle_tilt;       /* T: наклон экрана (демонстрация rotatesprite) */
    int32_t  toggle_noclip;     /* N: игрок ↔ свободная камера */
    int32_t  reload;            /* F5: перезагрузить сценарии и тайлы (разработка, M6) */
    uint32_t keys;              /* BN_KEY_*: что удерживается сейчас */
    int32_t  mouse_dx, mouse_dy;/* движение мыши за кадр, только когда указатель захвачен */
    int32_t  mouse_captured;    /* native: клик в окне, Esc — отпустить; web: pointer lock */
    int32_t  wheel;             /* прокрутка колеса за кадр (вверх > 0) */
    /* M7, редактор: нажатия клавиш за кадр (с автоповтором для стрелок и т. п.), указатель
     * и кнопки мыши в пикселях drawable (как bn_plat_drawable_size), движение мыши при
     * зажатой правой кнопке (обзор в 3D). Очередь заполняется всегда; смысл — у приложения. */
    int32_t  nkeys;
    struct { int32_t key; uint32_t mods; } keyq[BN_PLAT_MAX_KEYQ];    /* key — BN_K_*, mods — BN_KM_* */
    int32_t  ptr_x, ptr_y;      /* последнее положение указателя (−1 — вне окна) */
    int32_t  nbuttons;
    struct { int32_t button, down, x, y; } btnq[BN_PLAT_MAX_BTNQ];   /* button: 1 — левая, 2 — правая */
    int32_t  rdrag_dx, rdrag_dy;
} bn_plat_events;

int      bn_plat_init(const bn_plat_config *cfg);
void     bn_plat_shutdown(void);
uint64_t bn_plat_time_ns(void);           /* монотонные часы */
void     bn_plat_sleep_ms(uint32_t ms);
void     bn_plat_poll(bn_plat_events *ev);
void     bn_plat_drawable_size(int32_t *w, int32_t *h);
void     bn_plat_swap(void);
void     bn_plat_set_fullscreen(int32_t on);
void    *bn_plat_gl_getproc(const char *name);
int32_t  bn_plat_is_web(void);
/* M7: режим редактора — клик не захватывает мышь, Esc и клавиши-переключатели игры (T, N, F2,
 * F3, F5) не обрабатываются платформой, а приходят только в keyq. */
void     bn_plat_set_editor(int32_t on);

/* Звук (M5): стерео int16 с частотой rate. Микшер свой (src/audio), платформа только выводит.
 * В браузере звук начнётся после первого действия пользователя (политика автозапуска). */
int      bn_plat_audio_open(int32_t rate);        /* 1 — открыт */
void     bn_plat_audio_close(void);
int32_t  bn_plat_audio_queued(void);              /* кадров в очереди устройства */
void     bn_plat_audio_put(const int16_t *frames, int32_t n);

#endif /* BN_PLATFORM_H */
