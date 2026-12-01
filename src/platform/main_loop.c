/*
 * main_loop.c — точка входа и цикл кадра (ADR-0003, spec v2 §3.4).
 *
 *   bn_frame(): события → шаги симуляции по фиксированному часу (60 Гц) →
 *               SW8-кадр → present (палитра в шейдере) → swap.
 * Native: цикл while. Web: emscripten_set_main_loop (requestAnimationFrame).
 *
 * Аргументы командной строки (native):
 *   --headless             без окна и GL (CI)
 *   --seconds N            выйти через N секунд
 *   --expect-tps T         при выходе проверить, что темп симуляции ровно T тиков/с
 *   --dump-frame F.ppm     записать последний SW8-кадр (палитра на CPU)
 *   --screenshot F.ppm     записать то, что реально вывел GL (проверка present)
 *   --size WxH             размер окна (по умолчанию 960x720)
 *   --no-vsync             без вертикальной синхронизации
 *   --map F                карта: BNMAP или MAP v7/v8 (Build) — только native
 *   --testmap NAME         синтетическая карта: testbed (по умолчанию) | overlap | grid[:N]
 *   --view 3d|map|card     начальный вид: 3D (по умолчанию), карта сверху, тестовый кадр M0
 *   --cam x,y,z,ang,horiz  свободная камера в этой точке (единицы мира, угол Build 0..2047)
 *   --tilt                 начать с наклоном экрана (как клавиша T)
 *   --frame WxH            размер кадра SW8 (ADR-0012): по умолчанию 426x240 (16:9), 640x400 —
 *                          классика 4:3 (у редактора по умолчанию)
 *   --record F.bndemo      записать ввод в демо (при выходе) — только native
 *   --play F.bndemo        проиграть демо (ввод из файла) — только native
 *   --mod DIR              мод (M6): DIR/mod.txt — сценарии, пакеты тайлов, карта (mods.h);
 *                          в браузере — ?mod=NAME (оболочка скачивает mods/NAME)
 *   --scripts DIR          встроенные сценарии читать из DIR (game/scripts) — для правки на лету
 *   --dev                  режим разработки: F5 — перезагрузить сценарии и тайлы, раз в секунду
 *                          проверка, что сценарии не хранят состояние (в debug-сборке — всегда)
 *   --edit                 редактор карт (M7) для загруженной карты; F9 — играть, F9 в игре — назад
 *   --new-map              начать с пустой карты (вместе с --edit)
 *   --save F.bnmap         куда редактор сохраняет (Ctrl+S); по умолчанию --map .bnmap или edited.bnmap
 *   --export F.bnmap       файл экспорта (Ctrl+E; в браузере — скачивание), по умолчанию export.bnmap
 *   --edit-macro F         проиграть журнал действий редактора (docs/editor.md)
 *   --macro-speed N        строк журнала за кадр (0 — весь журнал сразу, по умолчанию)
 *   --walkthrough          уровень проходит бот (срез; на --testmap portals — экскурсия)
 *   --takeover             вместе с --walkthrough: режим показа — бот ведёт (маршрут без выхода —
 *                          по кругу), игровая клавиша, колесо или мышь — управление игроку
 *   --renderer sw8|gpu|truecolor  3D-вид: SW8 (эталон, по умолчанию), GPU «Millennium» палитрой (M9) или
 *                          true color (M9.5: тень без ступенек, цветной свет, свечение); F4 — по кругу
 *   --gpu-scale N          true color в N раз крупнее кадра SW8 (1..6, по умолчанию 3 → 1278x720)
 *   --tc-fx СПИСОК         эффекты true color через запятую (lights, shadows, fog, bloom; по умолчанию
 *                          все, none — ни одного): сравнить облик и цену
 *   --gpu-check            сравнить GPU с SW8 на тестовых картах (PSNR) и выйти (M9; нужно окно с GL)
 * Клавиши игрока (M4): WASD — ходьба, стрелки ←/→ — поворот, мышь — обзор (клик — захват),
 * Shift — бег, пробел — прыжок, C/Ctrl — присесть, E — «использовать», J — джетпак,
 * PgUp/PgDn — наклон взгляда, Home — горизонт; N — свободная камера (там E/пробел и Q/C —
 * вверх/вниз); F2 — сканлайны, F3 — вид, T — наклон экрана, F11/Alt+Enter — полный экран,
 * Esc — отпустить мышь / выход.
 * HUD (M3): прицел и панель — через bn_sw8_rotatesprite; экраны камер наблюдения
 * (спрайты lotag 101) перерисовываются каждый кадр перед 3D-видом.
 *
 * Игрок (M4) живёт в симуляции и получает только bn_input за тик (ADR-0007). Поворот мышью
 * применяется к камере сразу, в кадре (look_ang), а в симуляцию уходит квантованным углом
 * следующего тика. Позиция камеры — из реестра интерполяции (bn_interp) между двумя тиками;
 * телепорт игрока сбрасывает интерполяцию. Свободная камера (N) — состояние приложения, не
 * симуляции.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bn_platform.h"
#include "bn_app.h"
#include "core/bn_clock.h"
#include "core/bn_fixed.h"
#include "sim/bn_sim.h"
#include "sim/bn_demo.h"
#include "sim/bn_walk.h"
#include "render/gl/bn_gpu.h"
#include <math.h>
#include "core/bn_interp.h"
#include "render/palette.h"
#include "render/present.h"
#include "render/sw8/sw8.h"
#include "render/bn_gl.h"
#include "render/sw8/sw8_map2d.h"
#include "render/sw8/sw8_render.h"
#include "render/sw8/sw8_tiles.h"
#include "render/sw8/sw8_pal.h"
#include "render/sw8/sw8_hud.h"
#include "render/sw8/sw8_vox.h"
#include "render/vis/bn_camera.h"
#include "world/bn_world.h"
#include "world/bn_geom.h"
#include "world/bn_portal.h"
#include "world/bn_map_io.h"
#include "world/bn_map_validate.h"
#include "world/bn_testmaps.h"
#include "world/bn_pics.h"
#include "game_ui.h"
#include "mods.h"
#include "sim/bn_scripts.h"
#include "edit_app.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

#define NS_PER_SEC UINT64_C(1000000000)

/* --tc-fx: эффекты true color (M9.5) */
enum { TC_FX_LIGHTS = 1, TC_FX_SHADOWS = 2, TC_FX_FOG = 4, TC_FX_BLOOM = 8, TC_FX_ALL = 15 };

typedef struct {
    int32_t     headless;
    uint32_t    seconds;        /* 0 — без ограничения */
    uint32_t    expect_tps;     /* 0 — без проверки */
    const char *dump_frame;
    const char *screenshot;
    int32_t     win_w, win_h;
    int32_t     vsync;
    const char *map_path;
    const char *testmap;
    int32_t     view;           /* VIEW_* */
    int32_t     have_cam;
    long        cam[5];         /* x, y, z, угол Build, horiz */
    int32_t     tilt;           /* --tilt: начать с наклоном экрана */
    const char *record;         /* --record */
    const char *play;           /* --play */
    int32_t     walkthrough;    /* --walkthrough: уровень проходит бот (приёмка M5, видно в окне) */
    int32_t     takeover;       /* --takeover: бот ведёт, пока игрок не нажмёт клавишу (режим показа) */
    int32_t     gpu;            /* --renderer: 0 — sw8, 1 — gpu (палитра), 2 — truecolor (M9.5); F4 — по кругу */
    int32_t     gpu_scale;      /* --gpu-scale N: true color — в N раз крупнее кадра SW8 (по умолчанию 3) */
    int32_t     tc_fx;          /* --tc-fx: биты TC_FX_* (по умолчанию все) */
    int32_t     gpu_check;      /* --gpu-check: сравнить GPU с SW8 на картах и выйти (M9) */
    const char *mod;            /* --mod DIR (M6) */
    const char *scripts;        /* --scripts DIR */
    int32_t     dev;            /* --dev: F5 и проверка сценариев */
    int32_t     edit;           /* --edit (M7) */
    int32_t     new_map;        /* --new-map */
    const char *save;           /* --save */
    const char *export_path;    /* --export */
    const char *edit_macro;     /* --edit-macro */
    int32_t     macro_speed;    /* --macro-speed */
    int32_t     frame_w, frame_h; /* --frame WxH: размер кадра SW8 (ADR-0012; по умолчанию 426×240, редактор — 640×400) */
} bn_args;

enum { VIEW_3D = 0, VIEW_MAP = 1, VIEW_CARD = 2, VIEW_COUNT = 3 };

static struct {
    bn_args       args;
    bn_clock      clock;
    bn_sim_state  sim;
    bn_input      inputs[BN_MAX_PLAYERS];
    bn_palette    pal;
    bn_frame8     frame;
    bn_present   *present;
    int32_t       running;
    int32_t       scanlines;
    int32_t       fullscreen;
    /* мир (M1); M5: map — карта как загружена, world — рабочая копия (эффекты её меняют) */
    bn_world     *map;
    bn_world     *world;
    char          map_label[40];
    int32_t       view;             /* VIEW_* (F3) */
    /* 3D (M2) */
    bn_tileset    tiles;
    bn_voxset     voxels;           /* M9.6 (ADR-0014): модели вокселей тайлов (встроенные + мода) */
    bn_paldata   *paldata;          /* базовая палитра и таблицы 3D-вида (M3) */
    int32_t       shown_pal;        /* какая палитра сейчас загружена в present: 0 — тестовая, 1 — базовая */
    bn_sw8_renderer *renderer;
    bn_camera     cam, cam_prev;    /* свободная камера: текущий и прошлый тик */
    uint32_t      keys;
    bn_sw8_stats  rstats;
    uint64_t      render_ns_win;    /* время 3D-рендера за секундное окно */
    uint32_t      render_n_win;
    uint32_t      render_us;        /* среднее время 3D-кадра за прошлую секунду, мкс */
    int32_t       tilt_on;          /* T: наклон экрана */
    /* игрок (M4) */
    int32_t       noclip;           /* 1 — свободная камера, игрок стоит */
    bn_angle      look_ang;         /* взгляд: применяется к камере сразу */
    int32_t       look_horiz;
    bn_interp     interp;
    int32_t       ip_x, ip_y, ip_z, ip_eye, ip_vdz;
    uint32_t      seen_teleports;
    bn_demo       demo;             /* запись или проигрывание */
    uint32_t      play_pos;
    uint8_t      *tilt_pixels;      /* кадр 3D-вида до поворота */
    /* M5: игровой интерфейс, звук */
    bn_ui         ui;
    uint32_t      prev_keys;
    int32_t       wheel;            /* колесо мыши: накоплено до следующего тика */
    int32_t       shown_flash;      /* в present сейчас палитра со вспышкой */
    bn_walker     walker;           /* --walkthrough */
    uint32_t      walk_done_tick;   /* M8: тик, когда кончился маршрут без выхода (0 — нет) */
    int32_t       taken;            /* --takeover: управление у игрока (бот больше не ведёт) */
    bn_gpu       *gpu;              /* M9: GPU-бэкенд (есть, если есть GL) */
    int32_t       use_gpu;          /* 3D-вид рисует GPU (F4): 0 — SW8, 1 — палитра, 2 — true color (M9.5) */
    bn_gpu_stats  gstats;
    int32_t       gpu_overlay;      /* кадр этого вывода — слой HUD поверх текстуры GPU (без чтения обратно) */
    int32_t       gpu_readback;     /* нужен 3D-кадр в памяти (--dump-frame при выходе) */
    uint32_t      taken_tick;       /* когда игрок взял управление — подсказка гаснет через 3 с */
    int32_t       laps;             /* --takeover: сколько раз бот прошёл маршрут по кругу */
    /* M6: мод и сценарии */
    bn_mod        mod;
    int32_t       have_mod;
    char          mod_map[640];
    bn_scripts   *scripts;          /* набор текущей игры (встроенный или с модом) */
    int32_t       scripts_warned;
    /* M7: редактор */
    int32_t       editing;          /* 1 — кадр редактора; 0 — игра */
    int32_t       from_editor;      /* игра запущена из редактора (F9 — назад) */
    bn_world     *edworld;          /* редактируемая карта */
    char          save_path[512];
    /* статистика */
    uint64_t      run_start_ns;     /* первый вызов часов */
    uint64_t      last_clock_ns;    /* время последнего кадра, учтённого часами */
    int64_t       last_sim_q16;     /* время симуляции на этом кадре: (tick << 16) + alpha */
    uint64_t      win_start_ns;     /* начало текущего секундного окна */
    int32_t       win_start_alpha;  /* доля тика на начале окна, Q16 */
    uint32_t      win_ticks, win_frames;
    uint32_t      tps, fps, frames;
    uint32_t      tps_min, tps_max, windows;
    int32_t       exit_code;
} g;

/* «lights,shadows,fog,bloom» → биты TC_FX_*; none — 0; −1 — ошибка */
static int32_t parse_tc_fx(const char *v)
{
    static const char *const names[4] = { "lights", "shadows", "fog", "bloom" };
    if (!strcmp(v, "none")) return 0;
    int32_t fx = 0;
    while (*v) {
        const size_t n = strcspn(v, ",");
        int k = 0;
        while (k < 4 && !(strlen(names[k]) == n && !strncmp(v, names[k], n))) ++k;
        if (k == 4) { fprintf(stderr, "[bn] --tc-fx: lights, shadows, fog, bloom or none\n"); return -1; }
        fx |= 1 << k;
        v += n;
        if (*v == ',') ++v;
    }
    return fx;
}

/* M9.6 (ADR-0014): встроенные модели вокселей + модели мода; набор — к тайлам. 0 — успех. */
static int load_voxels(void)
{
    char err[512];
    bn_voxset_free(&g.voxels);
    if (bn_voxset_make_builtin(&g.voxels)) { fprintf(stderr, "[bn] voxels: built-in models failed\n"); return -1; }
    if (g.have_mod && bn_mod_load_voxels(&g.mod, &g.voxels, &g.paldata->pal, err, sizeof err)) {
        fprintf(stderr, "[bn] mod: %s\n", err);
        return -1;
    }
    g.tiles.vox = &g.voxels;
    return 0;
}

static void apply_tc_fx(void)
{
    if (!g.gpu) return;
    bn_gpu_set_lights(g.gpu, (g.args.tc_fx & TC_FX_LIGHTS) != 0);
    bn_gpu_set_shadows(g.gpu, (g.args.tc_fx & TC_FX_SHADOWS) != 0);
    bn_gpu_set_fog(g.gpu, (g.args.tc_fx & TC_FX_FOG) != 0);
    bn_gpu_set_bloom(g.gpu, (g.args.tc_fx & TC_FX_BLOOM) != 0);
}

/* Приёмка M4 в браузере: 10 минут игры двух ботов на карте traps — та же свёртка хэшей,
 * что в tests/unit/test_replay.c (BN_REPLAY_TRAPS_FNV). */
uint64_t bn_app_replay_traps(uint32_t ticks)
{
    static bn_sim_state rs;
    bn_world *w = bn_world_create();
    if (!w || bn_testmap_build(w, BN_TESTMAP_TRAPS, 0)) { bn_world_destroy(w); return 0; }
    const uint64_t fold = bn_replay_record_bots(&rs, w, UINT64_C(0x4D34), 2, ticks, NULL, NULL, NULL, NULL);
    bn_world_destroy(w);
    return fold;
}

uint64_t bn_app_slice_walkthrough(uint32_t max_ticks, int32_t *done, uint32_t *ticks)
{
    static bn_sim_state ws;
    bn_walk_result r;
    memset(&r, 0, sizeof r);
    bn_world *m = bn_world_create();
    uint64_t fold = 0;
    if (m && bn_testmap_build(m, BN_TESTMAP_SLICE, 0) == 0) fold = bn_walkthrough_run(&ws, m, 5, max_ticks, NULL, NULL, &r);
    bn_world_destroy(m);
    *done = r.level_done && !r.dead;
    *ticks = r.ticks;
    return fold;
}

/* M9.2: GPU «Millennium» против SW8 — тестовые карты × 6 видов со старта (4 стороны, взгляд
 * вверх и вниз). PSNR — по цветам базовой палитры, плюс доля совпавших индексов; спрайты и решётки
 * — тоже (M9.3). 0 — все виды не хуже порога. */
/* Пороги сверены на Mesa llvmpipe (мин. 46 дБ, 99,7 %) и Chromium SwiftShader (мин. 37,6 дБ, 99,1 %):
 * отличия — «ничьи» на границах текселей и алиасинг вдали, разные у разных реализаций float. */
#define BN_GPU_PSNR_MIN 35.0
#define BN_GPU_SAME_MIN 98.0
/* M9.4: кадр сверки по маршруту бота — каждые 24 тика (и на каждом переходе через стену-портал); в
 * браузере — каждые 96: WebGL2 в CI — программный SwiftShader, 224 кадра там шли до минуты, а весь
 * маршрут и так проходит native-задание CI на Mesa */
#if defined(__EMSCRIPTEN__)
#define BN_GPU_TOUR_STEP 96
#else
#define BN_GPU_TOUR_STEP 24
#endif
/* Порог кадра в движении ниже: ракурсы вдоль осей карты чаще попадают на «ничью» строки потолочной
 * сетки (вся строка на шве текселя — тёмная линия сдвигается на пиксель; Chromium SwiftShader — до
 * 35,5 дБ). Ошибки видимости (чужой сектор, нет окна портала) дают 15–28 дБ — их порог ловит. */
#define BN_GPU_TOUR_PSNR_MIN 32.0

/* PSNR по цветам базовой палитры и доля совпавших индексов (%). */
static double frame_psnr(const uint8_t *pa, const uint8_t *pb, int32_t n, double *same_pct)
{
    double se = 0.0;
    int64_t same = 0;
    for (int32_t p = 0; p < n; ++p) {
        const uint8_t *ca = g.paldata->pal.rgb[pa[p]], *cb = g.paldata->pal.rgb[pb[p]];
        same += pa[p] == pb[p];
        for (int ch = 0; ch < 3; ++ch) { const double d = (double)ca[ch] - (double)cb[ch]; se += d * d; }
    }
    *same_pct = 100.0 * (double)same / (double)n;
    const double mse = se / (3.0 * n);
    return mse <= 0.0 ? 99.0 : 10.0 * log10(255.0 * 255.0 / mse);
}

/* То же для кадра true color (rgb — W·H·3): «совпал» — каждый канал не дальше 2 от цвета палитры. */
static double frame_psnr_rgb(const uint8_t *pa, const uint8_t *rgb, int32_t n, double *same_pct)
{
    double se = 0.0;
    int64_t same = 0;
    for (int32_t p = 0; p < n; ++p) {
        const uint8_t *ca = g.paldata->pal.rgb[pa[p]], *cb = rgb + 3 * (size_t)p;
        int ok = 1;
        for (int ch = 0; ch < 3; ++ch) {
            const double d = (double)ca[ch] - (double)cb[ch];
            se += d * d;
            if (d > 2.0 || d < -2.0) ok = 0;
        }
        same += ok;
    }
    *same_pct = 100.0 * (double)same / (double)n;
    const double mse = se / (3.0 * n);
    return mse <= 0.0 ? 99.0 : 10.0 * log10(255.0 * 255.0 / mse);
}

/* M9.4: сверка на ходу — бот проходит экскурсию по порталам (будка, петля, этажи, бассейн), на
 * каждом BN_GPU_TOUR_STEP-м тике и на тиках перехода через стену-портал кадр GPU сравнивается с SW8
 * (камера — глаза игрока, как в игре; своё тело невидимо). */
typedef struct {
    bn_frame8 fa, fb;
    int32_t   frames, bad, gl_fail, worst_tick, dumped;
    uint32_t  tp;                 /* счётчик переходов игрока на прошлом тике */
    double    worst, sum, same_sum;
} gpu_tour_ctx;

static void gpu_tour_check(void *ctx, const bn_sim_state *s, uint32_t tick)
{
    gpu_tour_ctx *t = (gpu_tour_ctx *)ctx;
    const bn_player *pl = &s->players[0];
    const int seam = pl->teleports != t->tp;
    t->tp = pl->teleports;
    if (!seam && tick % BN_GPU_TOUR_STEP != 0) return;
    bn_world *w = (bn_world *)s->world;
    bn_camera c;
    c.x = (bn_coord)(pl->x_q8 >> 8);
    c.y = (bn_coord)(pl->y_q8 >> 8);
    c.z = bn_player_eye_z(pl);
    c.ang = pl->ang;
    c.horiz = pl->horiz;
    int64_t ex = bn_shl64(c.x, 8), ey = bn_shl64(c.y, 8);
    int32_t ez = c.z;
    bn_xform acc;
    const int32_t hint = bn_portal_settle_z(w, pl->sector, &ex, &ey, &ez, &acc);
    if (!bn_xform_is_identity(&acc)) {
        c.x = (bn_coord)(ex >> 8);
        c.y = (bn_coord)(ey >> 8);
        c.z = ez;
        c.ang = bn_xform_angle(&acc, c.ang);
    }
    int32_t sc = bn_updatesector_z(w, c.x, c.y, c.z, hint);
    if (sc < 0) sc = bn_updatesector(w, c.x, c.y, hint);
    c.sector = sc >= 0 ? sc : hint;
    if (c.sector < 0) return;
    const int32_t body = pl->body;
    uint16_t cs = 0;
    if (body >= 0) { cs = w->sprites[body].cstat; w->sprites[body].cstat |= BN_SPR_INVISIBLE; }
    bn_sw8_render_view(g.renderer, &t->fa, w, &c, NULL, NULL);
    const int ok = bn_gpu_render_view(g.gpu, &t->fb, w, &c, NULL) == 0;
    if (body >= 0) w->sprites[body].cstat = cs;
    if (!ok) { t->gl_fail++; return; }
    double same;
    const double psnr = frame_psnr(t->fa.pixels, t->fb.pixels, t->fa.width * t->fa.height, &same);
    if (psnr < t->worst) { t->worst = psnr; t->worst_tick = (int32_t)tick; }
    /* BN_GPU_DUMP и BN_GPU_TOUR_TICK=N — кадры SW8 и GPU этого тика маршрута (PPM) */
    const char *dump = getenv("BN_GPU_DUMP"), *want = getenv("BN_GPU_TOUR_TICK");
    if (dump && *dump && want && (uint32_t)atoi(want) == tick && !t->dumped) {
        for (int kind = 0; kind < 2; ++kind) {
            char path[512];
            snprintf(path, sizeof path, "%s/tour-%u-%s.ppm", dump, tick, kind ? "gpu" : "sw8");
            FILE *fp = fopen(path, "wb");
            if (!fp) continue;
            fprintf(fp, "P6 %d %d 255\n", (int)t->fa.width, (int)t->fa.height);
            const uint8_t *px = kind ? t->fb.pixels : t->fa.pixels;
            for (int32_t p = 0; p < t->fa.width * t->fa.height; ++p) fwrite(g.paldata->pal.rgb[px[p]], 1, 3, fp);
            fclose(fp);
        }
        t->dumped = 1;
    }
    if (psnr < BN_GPU_TOUR_PSNR_MIN) {
        t->bad++;
        printf("[bn] gpu-check tour tick %u: PSNR %.1f dB, same pixels %.1f%% (camera %d,%d,%d sector %d)\n", tick, psnr, same,
               (int)c.x, (int)c.y, (int)c.z, (int)c.sector);
    }
    t->sum += psnr;
    t->same_sum += same;
    t->frames++;
}

int bn_app_gpu_check(int32_t fw, int32_t fh, int32_t *min_psnr_x100, int32_t *nviews)
{
    static const struct { const char *name; bn_testmap_id id; int32_t param; } maps[] = {
        { "testbed", BN_TESTMAP_TESTBED, 0 }, { "showcase", BN_TESTMAP_SHOWCASE, 0 }, { "traps", BN_TESTMAP_TRAPS, 0 },
        { "zoo", BN_TESTMAP_ZOO, 0 }, { "slice", BN_TESTMAP_SLICE, 0 }, { "grid:8", BN_TESTMAP_GRID, 8 },
        { "portals", BN_TESTMAP_PORTALS, 0 }, { "voxels", BN_TESTMAP_VOXELS, 0 },
    };
    /* M9.4: прицельные виды — перекрывающиеся секторы (два «этажа» с одним контуром; «спираль» —
     * коридор в той же комнате на той же высоте), зеркала (зал:
     * зеркало в зеркале), порталы M8 (будка, тамбур, петля, этажи TROR сверху и снизу, бассейн сверху
     * и из-под воды); x, y, z, угол Build, horiz */
    static const struct { const char *name; bn_testmap_id id; int32_t x, y, z, ang, horiz; } spots[] = {
        { "overlap-lo", BN_TESTMAP_OVERLAP, 512, 512, -4096, 0, 0 },
        { "overlap-hi", BN_TESTMAP_OVERLAP, 512, 512, -20000, 0, 0 },
        { "overlap-up", BN_TESTMAP_OVERLAP, 512, 512, -4096, 0, 150 },
        { "spiral-a", BN_TESTMAP_SPIRAL, 1300, 768, -10240, 1024, 0 },
        { "spiral-a2", BN_TESTMAP_SPIRAL, 1400, 1400, -10240, 1200, 0 },
        { "spiral-c5", BN_TESTMAP_SPIRAL, -256, 768, -10240, 0, 0 },
        { "spiral-c4", BN_TESTMAP_SPIRAL, -768, 2200, -10240, 1536, 0 },
        { "mirrors", BN_TESTMAP_SHOWCASE, -1280, 2800, -8192, 1536, 0 },
        { "house", BN_TESTMAP_SHOWCASE, 2048, -300, -8192, 1536, 0 },
        { "booth", BN_TESTMAP_PORTALS, -2560, 3200, -10240, 1536, 0 },
        { "hall", BN_TESTMAP_PORTALS, -14336, 800, -10240, 1536, 0 },
        { "loop-j", BN_TESTMAP_PORTALS, -1400, -256, -10240, 0, 0 },
        { "loop-c1", BN_TESTMAP_PORTALS, 1280, -2400, -10240, 512, 0 },
        { "floor3", BN_TESTMAP_PORTALS, 1600, 2560, -43008, 0, -120 },
        { "atrium", BN_TESTMAP_PORTALS, 2300, 2560, -10240, 0, 180 },
        { "pool", BN_TESTMAP_PORTALS, -2560, 5300, -9000, 512, -110 },
        { "underwater", BN_TESTMAP_PORTALS, -2560, 6000, 4000, 512, 120 },
        /* M9.6 (ADR-0014): воксели — вплотную, полупрозрачная модель и ключ, ниша (срез по потолку),
         * зеркало, сверху вниз (верхние грани и AO) */
        { "vox-close", BN_TESTMAP_VOXELS, 1700, 2900, -4000, 1350, -40 },
        { "vox-crates", BN_TESTMAP_VOXELS, 3000, 1200, -6000, 512, -30 },
        { "vox-alcove", BN_TESTMAP_VOXELS, 3800, 1500, -6000, 0, 0 },
        { "vox-mirror", BN_TESTMAP_VOXELS, 2048, 1000, -6000, 1536, 0 },
        { "vox-top", BN_TESTMAP_VOXELS, 1300, 2700, -9000, 1600, -140 },
    };
    const int32_t nmaps = (int32_t)(sizeof maps / sizeof maps[0]), nspots = (int32_t)(sizeof spots / sizeof spots[0]);
    if (min_psnr_x100) *min_psnr_x100 = 0;
    if (nviews) *nviews = 0;
    if (!g.gpu || !g.renderer) return -1;
    bn_world *w = bn_world_create();
    const int32_t W = fw > 0 ? fw : g.frame.width, H = fh > 0 ? fh : g.frame.height;
    printf("[bn] gpu-check: frame %dx%d\n", (int)W, (int)H);
    uint8_t *tc_rgb = (uint8_t *)malloc((size_t)W * (size_t)H * 3);
    double tc_worst = 99.0, tc_sum = 0.0, tc_same_sum = 0.0;
    int32_t tc_n = 0;
    uint8_t *pa = (uint8_t *)malloc((size_t)W * (size_t)H), *pb = (uint8_t *)malloc((size_t)W * (size_t)H);
    if (!w || !pa || !pb) { bn_world_destroy(w); free(pa); free(pb); return -1; }
    bn_frame8 fa = { pa, W, H, W }, fb = { pa, W, H, W };
    fb.pixels = pb;
    double worst = 1e9, sum = 0.0, same_sum = 0.0;
    int32_t n = 0, bad = 0, skipped = 0;
    for (int32_t k = 0; k < nmaps + nspots; ++k) {
        const int spot = k >= nmaps;
        const char *name = spot ? spots[k - nmaps].name : maps[k].name;
        if (bn_testmap_build(w, spot ? spots[k - nmaps].id : maps[k].id, spot ? 0 : maps[k].param)) continue;
        bn_coord cz, fz;
        const int32_t ss = w->start.sector >= 0 ? w->start.sector : bn_updatesector(w, w->start.x, w->start.y, -1);
        if (ss < 0) continue;
        bn_getzsofslope(w, ss, w->start.x, w->start.y, &cz, &fz);
        for (int v = 0; v < (spot ? 1 : 6); ++v) {
            bn_camera c;
            if (spot) {
                c.x = spots[k - nmaps].x;
                c.y = spots[k - nmaps].y;
                c.z = spots[k - nmaps].z;
                c.ang = bn_angle_from_build(spots[k - nmaps].ang);
                c.horiz = spots[k - nmaps].horiz;
                c.sector = bn_updatesector_z(w, c.x, c.y, c.z, -1);
                if (c.sector < 0) continue;
            } else {
                c.x = w->start.x;
                c.y = w->start.y;
                c.z = fz - 10240;
                if (c.z < cz + 512) c.z = cz + 512;
                c.ang = w->start.ang + (bn_angle)(v < 4 ? v : 0) * BN_ANG_90;
                c.horiz = v == 4 ? -100 : (v == 5 ? 100 : 0);
                c.sector = bn_updatesector_z(w, c.x, c.y, c.z, ss);
            }
            bn_sw8_stats sst;
            bn_sw8_render_view(g.renderer, &fa, w, &c, NULL, &sst);
            const int nested = sst.mirrors > 0;            /* вложенные виды SW8 (порталы, зеркала) — с M9.4 считаются */
            if (bn_gpu_render_view(g.gpu, &fb, w, &c, NULL)) { bad++; continue; }
            /* карта владельцев, развёрнутая GPU, — та же, что у SW8 (ADR-0011) */
            const int32_t own_bad = bn_gpu_owner_mismatch(g.gpu);
            if (own_bad != 0) {
                printf("[bn] gpu-check %s view %d: owner map differs from SW8 in %d pixels\n", name, v, (int)own_bad);
                bad++;
            }
            double same_pct;
            const double psnr = frame_psnr(pa, pb, W * H, &same_pct);
            printf("[bn] gpu-check %-10s view %d: PSNR %5.1f dB, same pixels %5.1f%%%s\n", name, v, psnr, same_pct,
                   nested ? " (portals or mirrors)" : "");
            /* M9.5: true color в точном режиме (тень Build ступенями, без тона) — цвета SW8. В браузере
             * (CI — программный SwiftShader) — первый вид карты и прицельные, все — у native */
#if defined(__EMSCRIPTEN__)
            const int tc_this = spot || v == 0;
#else
            const int tc_this = 1;
#endif
            if (tc_rgb && tc_this) {
                bn_gpu_set_truecolor(g.gpu, 1, 1);
                double tc_same = 0.0;
                if (bn_gpu_render(g.gpu, w, &c, W, H, NULL) == 0 && bn_gpu_read_rgb(g.gpu, tc_rgb) == 0) {
                    const double tp = frame_psnr_rgb(pa, tc_rgb, W * H, &tc_same);
                    const char *dump = getenv("BN_GPU_DUMP");
                    if (dump && *dump) {                       /* кадр true color рядом с кадрами SW8 и GPU */
                        char path[512];
                        snprintf(path, sizeof path, "%s/%s-%d-tc.ppm", dump, name[0] == 'g' ? "grid" : name, v);
                        FILE *fp = fopen(path, "wb");
                        if (fp) { fprintf(fp, "P6 %d %d 255\n", (int)W, (int)H); fwrite(tc_rgb, 1, (size_t)W * (size_t)H * 3, fp); fclose(fp); }
                    }
                    if (tp < tc_worst) tc_worst = tp;
                    if (tp < BN_GPU_PSNR_MIN) {
                        printf("[bn] gpu-check %s view %d: true color %.1f dB, same pixels %.1f%%\n", name, v, tp, tc_same);
                        bad++;
                    }
                    tc_sum += tp;
                    tc_same_sum += tc_same;
                    tc_n++;
                } else bad++;
                bn_gpu_set_truecolor(g.gpu, 0, 0);
            }
            if (nested) skipped++;
            /* BN_GPU_DUMP=каталог — кадры SW8, GPU и отличия (красным) в PPM для разбора */
            const char *dump = getenv("BN_GPU_DUMP");
            if (dump && *dump) {
                for (int kind = 0; kind < 3; ++kind) {
                    char path[512];
                    snprintf(path, sizeof path, "%s/%s-%d-%s.ppm", dump, name[0] == 'g' ? "grid" : name, v,
                             kind == 0 ? "sw8" : (kind == 1 ? "gpu" : "diff"));
                    FILE *fp = fopen(path, "wb");
                    if (!fp) continue;
                    fprintf(fp, "P6 %d %d 255\n", (int)W, (int)H);
                    for (int32_t p = 0; p < W * H; ++p) {
                        uint8_t rgb[3];
                        const uint8_t *src = g.paldata->pal.rgb[kind == 1 ? pb[p] : pa[p]];
                        rgb[0] = src[0]; rgb[1] = src[1]; rgb[2] = src[2];
                        if (kind == 2) {
                            const uint8_t gray = (uint8_t)((src[0] + src[1] + src[2]) / 6);
                            rgb[0] = rgb[1] = rgb[2] = gray;
                            if (pa[p] != pb[p]) { rgb[0] = 255; rgb[1] = 0; rgb[2] = 0; }
                        }
                        fwrite(rgb, 1, 3, fp);
                    }
                    fclose(fp);
                }
            }
            if (psnr < worst) worst = psnr;
            if (psnr < BN_GPU_PSNR_MIN) bad++;
            sum += psnr;
            same_sum += same_pct;
            n++;
        }
    }
    /* M9.4: на ходу — экскурсия бота по порталам */
    gpu_tour_ctx tour;
    memset(&tour, 0, sizeof tour);
    tour.fa = fa;
    tour.fb = fb;
    tour.worst = 99.0;
    {
        static bn_sim_state ws;
        bn_walk_result r;
        memset(&r, 0, sizeof r);
        int32_t nsteps = 0;
        const bn_walk_step *route = bn_walk_route_portals(&nsteps);
        if (bn_testmap_build(w, BN_TESTMAP_PORTALS, 0) == 0)
            (void)bn_walkthrough_route(&ws, w, route, nsteps, 8, 8000, NULL, NULL, &r, gpu_tour_check, &tour);
        printf("[bn] gpu-check tour (bot through the portals, %u ticks, route done %d): %d frames, PSNR min %.1f dB, "
               "mean %.1f dB, same pixels %.2f%% on average (thresholds %.0f dB, %.0f%%), below threshold %d; worst at tick %d\n",
               r.ticks, (int)r.route_done, (int)tour.frames, tour.frames ? tour.worst : 0.0,
               tour.frames ? tour.sum / tour.frames : 0.0, tour.frames ? tour.same_sum / tour.frames : 0.0,
               BN_GPU_TOUR_PSNR_MIN, BN_GPU_SAME_MIN, (int)tour.bad, (int)tour.worst_tick);
        if (!r.route_done || tour.frames == 0) bad++;
        bad += tour.bad + tour.gl_fail;
        if (tour.frames && tour.same_sum / tour.frames < BN_GPU_SAME_MIN) bad++;
    }
    if (tc_n)
        printf("[bn] gpu-check true color (exact Build shading): %d views, PSNR min %.1f dB, mean %.1f dB, same pixels %.2f%% "
               "on average\n", (int)tc_n, tc_worst, tc_sum / tc_n, tc_same_sum / tc_n);
    if (tc_n && tc_same_sum / tc_n < BN_GPU_SAME_MIN) bad++;
    /* M9.5 свет, тени, свечение и туман (ADR-0013): «витрина» со старта (фонари, навес «тревога»):
     * источники найдены, со светом кадр светлее, тени свет только отнимают (но не весь), со свечением
     * ещё светлее; туман окрашивает навес в красный */
    if (tc_rgb && bn_testmap_build(w, BN_TESTMAP_SHOWCASE, 0) == 0) {
        bn_camera c;
        c.x = 2048; c.y = 3800; c.z = -8192; c.ang = bn_angle_from_build(1536); c.horiz = 0;
        c.sector = bn_updatesector_z(w, c.x, c.y, c.z, -1);
        enum { TC_STEPS = 5 };
        static const char *const step_name[TC_STEPS] = { "flat", "lights", "shadows", "bloom", "fog" };
        double lum[TC_STEPS] = { 0.0, 0.0, 0.0, 0.0, 0.0 }, red = 0.0, green = 0.0;
        int32_t nl = 0, ns = 0, fogged = 0;
        uint8_t *prev = (uint8_t *)malloc((size_t)W * H * 3);
        const char *dump = getenv("BN_GPU_DUMP");
        bn_gpu_set_truecolor(g.gpu, 1, 0);
        for (int k = 0; k < TC_STEPS && prev; ++k) {
            bn_gpu_set_lights(g.gpu, k > 0);
            bn_gpu_set_shadows(g.gpu, k > 1);
            bn_gpu_set_bloom(g.gpu, k > 2);
            bn_gpu_set_fog(g.gpu, k > 3);
            if (bn_gpu_render(g.gpu, w, &c, W, H, NULL) || bn_gpu_read_rgb(g.gpu, tc_rgb)) { bad++; break; }
            if (k == 1) nl = bn_gpu_light_count(g.gpu);
            if (k == 2) ns = bn_gpu_shadow_count(g.gpu);
            for (int32_t p = 0; p < W * H; ++p) {
                const uint8_t *q = tc_rgb + 3 * p;
                lum[k] += 0.2126 * q[0] + 0.7152 * q[1] + 0.0722 * q[2];
                if (k == 4 && memcmp(q, prev + 3 * p, 3) != 0) {
                    fogged++;
                    red += (double)q[0] - prev[3 * p];
                    green += (double)q[1] - prev[3 * p + 1];
                }
            }
            lum[k] /= (double)(W * H);
            memcpy(prev, tc_rgb, (size_t)W * H * 3);
            if (dump && *dump) {
                char path[512];
                snprintf(path, sizeof path, "%s/tc-%d-%s.ppm", dump, k, step_name[k]);
                FILE *fp = fopen(path, "wb");
                if (fp) { fprintf(fp, "P6 %d %d 255\n", (int)W, (int)H); fwrite(tc_rgb, 1, (size_t)W * H * 3, fp); fclose(fp); }
            }
        }
        free(prev);
        bn_gpu_set_lights(g.gpu, 1);
        bn_gpu_set_shadows(g.gpu, 1);
        bn_gpu_set_bloom(g.gpu, 1);
        bn_gpu_set_fog(g.gpu, 1);
        printf("[bn] gpu-check true color light: %d light(s), %d with shadows, mean luminance %.2f -> %.2f with lights "
               "-> %.2f with shadows -> %.2f with bloom\n", (int)nl, (int)ns, lum[0], lum[1], lum[2], lum[3]);
        printf("[bn] gpu-check true color fog: %d pixel(s) changed, mean change R %+.1f G %+.1f\n", (int)fogged,
               fogged ? red / fogged : 0.0, fogged ? green / fogged : 0.0);
        if (nl <= 0 || lum[1] <= lum[0] * 1.002 || lum[3] <= lum[2]) bad++;
        if (ns != (nl < 4 ? nl : 4) || lum[2] > lum[1] || lum[2] <= lum[0]) bad++;
        if (fogged < W * H / 200 || red <= green) bad++;
    }
    /* M9.5 тени: «стенд», комната A затемнена (shade 24), фонарь в углу: колонна бросает клин тени
     * на пол и стены к противоположному углу (спрайты карты убраны) */
    if (tc_rgb && bn_testmap_build(w, BN_TESTMAP_TESTBED, 0) == 0) {
        for (int32_t i = 0; i < BN_MAXSPRITES; ++i) if (bn_sprite_is_used(w, i)) (void)bn_sprite_delete(w, i);   /* только фонарь */
        const int32_t sect = bn_updatesector(w, 450, 450, -1), j = sect >= 0 ? bn_sprite_insert(w, sect, 0) : -1;
        uint8_t *lit = (uint8_t *)malloc((size_t)W * H * 3);
        if (j >= 0 && lit) {
            bn_sprite *sp = &w->sprites[j];
            sp->x = 450; sp->y = 450; sp->z = 0;
            bn_sector *sc = &w->sectors[sect];
            sc->floor.shade = sc->ceiling.shade = 24;
            for (int32_t i = sc->wallptr; i < sc->wallptr + sc->wallnum; ++i) w->walls[i].shade = 24;
            sp->picnum = BN_PIC_LAMP;
            sp->xrepeat = sp->yrepeat = 56;
            bn_camera c;
            c.x = 1950; c.y = 150; c.z = -15000; c.ang = bn_angle_from_build(688); c.horiz = -160;
            c.sector = bn_updatesector_z(w, c.x, c.y, c.z, -1);
            int32_t darker = 0, brighter = 0, ns = 0;
            const char *dump = getenv("BN_GPU_DUMP");
            bn_gpu_set_truecolor(g.gpu, 1, 0);
            bn_gpu_set_bloom(g.gpu, 0);
            for (int k = 0; k < 2; ++k) {
                bn_gpu_set_shadows(g.gpu, k);
                if (bn_gpu_render(g.gpu, w, &c, W, H, NULL) || bn_gpu_read_rgb(g.gpu, k ? tc_rgb : lit)) { bad++; break; }
                if (k) ns = bn_gpu_shadow_count(g.gpu);
                if (dump && *dump) {
                    char path[512];
                    snprintf(path, sizeof path, "%s/tc-shadow-%d.ppm", dump, k);
                    FILE *fp = fopen(path, "wb");
                    if (fp) { fprintf(fp, "P6 %d %d 255\n", (int)W, (int)H); fwrite(k ? tc_rgb : lit, 1, (size_t)W * H * 3, fp); fclose(fp); }
                }
            }
            for (int32_t p = 0; p < W * H; ++p) {
                const int32_t d = (lit[3 * p] + lit[3 * p + 1] + lit[3 * p + 2]) - (tc_rgb[3 * p] + tc_rgb[3 * p + 1] + tc_rgb[3 * p + 2]);
                if (d >= 12) darker++;
                if (d <= -3) brighter++;
            }
            bn_gpu_set_shadows(g.gpu, 1);
            bn_gpu_set_bloom(g.gpu, 1);
            printf("[bn] gpu-check true color shadows: %d light(s) with shadows, %.2f%% pixels darker in shadow, "
                   "%d brighter\n", (int)ns, 100.0 * darker / (W * H), (int)brighter);
            if (ns < 1 || darker < W * H / 50 || brighter > W * H / 1000) bad++;
        } else bad++;
        free(lit);
    }
    if (g.gpu) bn_gpu_set_truecolor(g.gpu, g.use_gpu == 2, 0);
    apply_tc_fx();
    free(tc_rgb);
    const double same_mean = n ? same_sum / n : 0.0;
    printf("[bn] gpu-check: %d views (%d with portals or mirrors), PSNR min %.1f dB, mean %.1f dB (threshold %.0f dB), "
           "same pixels %.2f%% on average (threshold %.0f%%), below threshold %d\n", (int)n, (int)skipped, n ? worst : 0.0,
           n ? sum / n : 0.0, BN_GPU_PSNR_MIN, same_mean, BN_GPU_SAME_MIN, (int)bad);
    if (min_psnr_x100) *min_psnr_x100 = n ? (int32_t)(worst * 100.0) : 0;
    if (nviews) *nviews = n;
    bn_world_destroy(w);
    free(pa);
    free(pb);
    return bad == 0 && n > 0 && same_mean >= BN_GPU_SAME_MIN ? 0 : 1;
}

uint64_t bn_app_portals_tour(uint32_t max_ticks, int32_t *done, uint32_t *ticks)
{
    static bn_sim_state ws;
    bn_walk_result r;
    memset(&r, 0, sizeof r);
    bn_world *m = bn_world_create();
    uint64_t fold = 0;
    int32_t n = 0;
    const bn_walk_step *route = bn_walk_route_portals(&n);
    if (m && bn_testmap_build(m, BN_TESTMAP_PORTALS, 0) == 0)
        fold = bn_walkthrough_route(&ws, m, route, n, 8, max_ticks, NULL, NULL, &r, NULL, NULL);
    bn_world_destroy(m);
    *done = r.route_done && !r.failed && !r.dead;
    *ticks = r.ticks;
    return fold;
}

int32_t bn_app_edit_state(uint64_t *hash, int32_t *bad, uint32_t *refusals)
{
    if (!g.args.edit || !g.edworld) return -1;
    char msg[160];
    *hash = bn_edapp_world_hash();
    *bad = bn_edapp_macro_errors() + bn_edit_check(g.edworld, msg, sizeof msg);
    *refusals = bn_edui_refusals(bn_edapp_ui());
    return bn_edapp_macro_done();
}

uint64_t bn_app_edit_walkthrough(uint32_t max_ticks, int32_t *done, uint32_t *ticks)
{
    static bn_sim_state ws;
    bn_walk_result r;
    memset(&r, 0, sizeof r);
    *done = 0;
    *ticks = 0;
    if (!g.edworld) return 0;
    bn_world *m = bn_world_create();
    uint64_t fold = 0;
    if (m && bn_world_copy(m, g.edworld) == 0) fold = bn_walkthrough_run(&ws, m, 5, max_ticks, NULL, NULL, &r);
    bn_world_destroy(m);
    *done = r.level_done && !r.dead;
    *ticks = r.ticks;
    printf("[bn] editor walkthrough: %s in %u ticks, kills %d/%d\n", *done ? "LEVEL DONE" : "NOT DONE", r.ticks, (int)r.kills, (int)r.kills_total);
    return fold;
}

void bn_app_get_stats(bn_app_stats *out)
{
    out->tick     = g.sim.tick;
    out->tps      = g.tps;
    out->fps      = g.fps;
    out->frames   = g.frames;
    out->dropped  = g.clock.dropped;
    out->sim_hash = bn_sim_hash(&g.sim);
    out->sim_q16  = g.last_sim_q16;
    out->clock_ns = g.last_clock_ns;
    out->view     = g.view;
    out->render_us = g.render_us;
    if (g.noclip || !g.sim.world) {
        out->cam_x = g.cam.x;
        out->cam_y = g.cam.y;
        out->cam_sector = g.cam.sector;
    } else {
        out->cam_x = (int32_t)(g.sim.players[0].x_q8 >> 8);
        out->cam_y = (int32_t)(g.sim.players[0].y_q8 >> 8);
        out->cam_sector = g.sim.players[0].sector;
    }
}

static uint32_t rate_rounded(uint32_t count, uint64_t elapsed_ns)
{
    if (elapsed_ns == 0) return 0;
    return (uint32_t)(((uint64_t)count * NS_PER_SEC + elapsed_ns / 2) / elapsed_ns);
}

static int write_ppm(const char *path, const uint8_t *rgb, int32_t w, int32_t h, int32_t flip_y)
{
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "[bn] cannot write %s\n", path); return 0; }
    fprintf(f, "P6\n%d %d\n255\n", (int)w, (int)h);
    for (int32_t y = 0; y < h; ++y) {
        int32_t row = flip_y ? (h - 1 - y) : y;
        fwrite(rgb + (size_t)row * (size_t)w * 3u, 1, (size_t)w * 3u, f);
    }
    fclose(f);
    printf("[bn] wrote %s (%dx%d)\n", path, (int)w, (int)h);
    return 1;
}

static const bn_palette *view_palette(void);

static void dump_sw8_frame(const char *path)
{
    const bn_palette *pal = view_palette();
    size_t n = (size_t)g.frame.width * (size_t)g.frame.height;
    uint8_t *rgb = (uint8_t *)malloc(n * 3u);
    if (!rgb) return;
    for (int32_t y = 0; y < g.frame.height; ++y)
        for (int32_t x = 0; x < g.frame.width; ++x) {
            uint8_t idx = g.frame.pixels[y * g.frame.pitch + x];
            memcpy(rgb + ((size_t)y * (size_t)g.frame.width + (size_t)x) * 3u, pal->rgb[idx], 3);
        }
    write_ppm(path, rgb, g.frame.width, g.frame.height, 0);
    free(rgb);
}

static void screenshot_gl(const char *path)
{
    int32_t w, h;
    bn_plat_drawable_size(&w, &h);
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3u);
    if (!rgb) return;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    write_ppm(path, rgb, w, h, 1);
    free(rgb);
}

static void fmt_num(char *out, const char *label, int64_t v)
{
    /* "LABEL 123" без printf: SW8-шрифт понимает только заглавные буквы и цифры */
    char tmp[24];
    int n = 0;
    uint64_t u = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    do { tmp[n++] = (char)('0' + (int)(u % 10u)); u /= 10u; } while (u);
    if (v < 0) tmp[n++] = '-';
    size_t l = strlen(label);
    memcpy(out, label, l);
    for (int i = 0; i < n; ++i) out[l + (size_t)i] = tmp[n - 1 - i];
    out[l + (size_t)n] = 0;
}

/* Масштаб надписей: 2 у кадра от 400 строк (640×400), 1 у меньших (426×240). */
static int32_t ui_scale(void) { return g.frame.height >= 400 ? 2 : 1; }

/* Вид карты сверху: вписанная карта, зонд — свободная камера, подсвечен её сектор. */
static void render_map_view(void)
{
    const bn_world *w = g.world;
    bn_sw8_fill_rect(&g.frame, 0, 0, g.frame.width, g.frame.height, (uint8_t)(14 * 16 + 1));
    bn_map2d_view v;
    bn_map2d_fit(w, &g.frame, 14 * ui_scale(), &v);
    v.probe_x = g.cam.x;
    v.probe_y = g.cam.y;
    v.show_probe = 1;
    v.highlight_sector = g.cam.sector;
    bn_sw8_map2d(&g.frame, w, &v);

    char line[48];
    const int32_t k = ui_scale(), W = g.frame.width, H = g.frame.height;
    bn_sw8_text(&g.frame, 8, 6, k, BN_TC_WHITE, g.map_label);
    fmt_num(line, "SECTORS ", w->numsectors);
    bn_sw8_text(&g.frame, 8, H - 15 * k, k, (uint8_t)(0 * 16 + 12), line);
    fmt_num(line, "WALLS ", w->numwalls);
    bn_sw8_text(&g.frame, W * 150 / 640, H - 15 * k, k, (uint8_t)(0 * 16 + 12), line);
    fmt_num(line, "SPRITES ", w->sprites_used);
    bn_sw8_text(&g.frame, W * 270 / 640, H - 15 * k, k, (uint8_t)(0 * 16 + 12), line);
    fmt_num(line, "CAMERA SECTOR ", g.cam.sector);
    bn_sw8_text(&g.frame, 8, H - 7 * k, k, (uint8_t)(3 * 16 + 15), line);
    fmt_num(line, "TPS ", g.tps);
    bn_sw8_text(&g.frame, W * 470 / 640, H - 7 * k, k, (uint8_t)(5 * 16 + 15), line);
    fmt_num(line, "FPS ", g.fps);
    bn_sw8_text(&g.frame, W * 560 / 640, H - 7 * k, k, (uint8_t)(7 * 16 + 15), line);
}

/* ---- свободная камера ---- */

#define CAM_MARGIN_Z 256          /* камера не ближе 16 единиц к полу и потолку */

static void cam_clamp_z(bn_camera *c)
{
    bn_coord cz, fz;
    bn_getzsofslope(g.world, c->sector, c->x, c->y, &cz, &fz);
    if (fz - cz <= 2 * CAM_MARGIN_Z) { c->z = (bn_coord)(((int64_t)cz + fz) / 2); return; }
    if (c->z < cz + CAM_MARGIN_Z) c->z = cz + CAM_MARGIN_Z;
    if (c->z > fz - CAM_MARGIN_Z) c->z = fz - CAM_MARGIN_Z;
}

#define CAM_WALL_GAP 8            /* до глухой стены не ближе 8 единиц (ближняя плоскость — 0,25) */

/* Точка ближе r к отрезку стены? Без возведения больших чисел в квадрат. */
static int near_segment(int64_t px, int64_t py, const bn_wall *a, const bn_wall *b, int64_t r)
{
    int64_t ex = (int64_t)b->x - a->x, ey = (int64_t)b->y - a->y;
    int64_t qx = px - a->x, qy = py - a->y;
    int64_t len2 = ex * ex + ey * ey, dot = ex * qx + ey * qy;
    if (len2 == 0 || dot <= 0) return qx * qx + qy * qy < r * r;
    if (dot >= len2) { int64_t rx = px - b->x, ry = py - b->y; return rx * rx + ry * ry < r * r; }
    int64_t cross = ex * qy - ey * qx;
    if (cross < 0) cross = -cross;
    return cross < r * (int64_t)bn_isqrt64((uint64_t)len2);
}

/* Можно ли стоять в (x, y) сектора s: не ближе CAM_WALL_GAP к его глухим стенам. */
static int cam_spot_ok(int32_t s, int64_t x, int64_t y)
{
    const bn_sector *sec = &g.world->sectors[s];
    for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
        const bn_wall *a = &g.world->walls[i];
        if (a->nextsector >= 0) continue;
        if (near_segment(x, y, a, &g.world->walls[a->point2], CAM_WALL_GAP)) return 0;
    }
    return 1;
}

/* Сдвиг в (nx, ny), если точка внутри карты и не прижата к стене. Высота подстраивается
 * под новый сектор. 0 — сдвиг не выполнен. */
static int cam_try_move(bn_camera *c, int64_t nx, int64_t ny)
{
    if (nx < -BN_COORD_HARD_LIMIT || nx > BN_COORD_HARD_LIMIT || ny < -BN_COORD_HARD_LIMIT || ny > BN_COORD_HARD_LIMIT) return 0;
    int32_t s = bn_updatesector_z(g.world, (bn_coord)nx, (bn_coord)ny, c->z, c->sector);
    if (s < 0) s = bn_updatesector(g.world, (bn_coord)nx, (bn_coord)ny, c->sector);
    if (s < 0 || !cam_spot_ok(s, nx, ny)) return 0;
    c->x = (bn_coord)nx;
    c->y = (bn_coord)ny;
    c->sector = s;
    cam_clamp_z(c);
    return 1;
}

static void cam_tick(uint32_t keys)
{
    bn_camera *c = &g.cam;
    g.cam_prev = *c;
    if (c->sector < 0) return;
    const int32_t speed = (keys & BN_KEY_RUN) ? 40 : 16;     /* единиц за тик: 960 или 2400 в секунду */
    if (keys & BN_KEY_TURN_L) c->ang -= (bn_angle)24 << 21;
    if (keys & BN_KEY_TURN_R) c->ang += (bn_angle)24 << 21;
    int32_t fwd = !!(keys & BN_KEY_FORWARD) - !!(keys & BN_KEY_BACK);
    int32_t side = !!(keys & BN_KEY_RIGHT) - !!(keys & BN_KEY_LEFT);
    if (fwd || side) {
        int64_t cs = bn_cos_lerp(c->ang), sn = bn_sin_lerp(c->ang);
        int64_t dx = ((fwd * cs - side * sn) * speed) >> 30;
        int64_t dy = ((fwd * sn + side * cs) * speed) >> 30;
        /* упёрлись — скольжение вдоль стены по одной из осей */
        if (!cam_try_move(c, (int64_t)c->x + dx, (int64_t)c->y + dy) && !cam_try_move(c, (int64_t)c->x + dx, c->y))
            cam_try_move(c, c->x, (int64_t)c->y + dy);
    }
    int32_t up = !!(keys & BN_KEY_DOWN) - !!(keys & BN_KEY_UP);    /* Z вниз */
    if (up) { c->z += up * speed * 16; cam_clamp_z(c); }
    if (keys & BN_KEY_LOOK_UP) c->horiz += 4;
    if (keys & BN_KEY_LOOK_DOWN) c->horiz -= 4;
    if (keys & BN_KEY_CENTER) c->horiz = 0;
    c->horiz = bn_clamp32(c->horiz, -200, 200);   /* опорные пиксели (ADR-0012) */
}

/* Мышь: поворот и наклон сразу в кадре (у обеих копий, чтобы интерполяция не дёргала). */
static void cam_mouse(int32_t dx, int32_t dy)
{
    if (!dx && !dy) return;
    if (!g.noclip) {
        g.look_ang += (bn_angle)((uint32_t)dx * (2u << 21));
        g.look_horiz = bn_clamp32(g.look_horiz - dy, -200, 200);   /* опорные пиксели (кадр 640×400, ADR-0012) */
        return;
    }
    bn_angle da = (bn_angle)((uint32_t)dx * (2u << 21));          /* 2 единицы Build на отсчёт */
    g.cam.ang += da;
    g.cam_prev.ang += da;
    g.cam.horiz = bn_clamp32(g.cam.horiz - dy, -200, 200);
    g.cam_prev.horiz = g.cam.horiz;
}

/* Ведёт ли сейчас бот (--walkthrough, и при --takeover — пока игрок не взял управление). */
static int bot_driving(void)
{
    return g.args.walkthrough && !g.taken;
}

/* --takeover: игрок взял управление — дальше обычная игра с того же места. */
static void take_over(const char *why)
{
    if (!g.args.takeover || g.taken) return;
    g.taken = 1;
    g.taken_tick = g.sim.tick;
    g.look_ang = g.sim.players[0].ang;
    g.look_horiz = 0;
    printf("[bn] takeover: %s at tick %u (lap %d of the bot route)\n", why, g.sim.tick, (int)g.laps + 1);
}

/* Ввод игрока на тик из клавиш (повороты клавишами — здесь, мышь — в cam_mouse). */
static void player_input(uint32_t keys, bn_input *in)
{
    memset(in, 0, sizeof *in);
    if (keys & BN_KEY_TURN_L) g.look_ang -= (bn_angle)24 << 21;
    if (keys & BN_KEY_TURN_R) g.look_ang += (bn_angle)24 << 21;
    if (keys & BN_KEY_LOOK_UP) g.look_horiz += 4;
    if (keys & BN_KEY_LOOK_DOWN) g.look_horiz -= 4;
    if (keys & BN_KEY_CENTER) g.look_horiz = 0;
    g.look_horiz = bn_clamp32(g.look_horiz, -200, 200);
    in->fvel = (int16_t)((!!(keys & BN_KEY_FORWARD) - !!(keys & BN_KEY_BACK)) * BN_INPUT_MAX);
    in->svel = (int16_t)((!!(keys & BN_KEY_RIGHT) - !!(keys & BN_KEY_LEFT)) * BN_INPUT_MAX);
    in->ang = (uint16_t)(g.look_ang >> 16);
    in->horiz = (int16_t)g.look_horiz;
    if (keys & BN_KEY_SPACE) in->buttons |= BN_BTN_JUMP;
    if (keys & BN_KEY_C) in->buttons |= BN_BTN_CROUCH;
    if (keys & BN_KEY_RUN) in->buttons |= BN_BTN_RUN;
    if (keys & BN_KEY_E) in->buttons |= BN_BTN_USE;
    if (keys & BN_KEY_J) in->buttons |= BN_BTN_JETPACK;
    if (keys & BN_KEY_FIRE) in->buttons |= BN_BTN_FIRE;
    if (keys & BN_KEY_1) in->buttons |= BN_BTN_WEAPON1;
    if (keys & BN_KEY_2) in->buttons |= BN_BTN_WEAPON2;
    if (keys & BN_KEY_3) in->buttons |= BN_BTN_WEAPON3;
    if ((keys & BN_KEY_Q) || g.wheel != 0) in->buttons |= BN_BTN_WEAPON_NEXT;
    g.wheel = 0;
}

static void interp_register(void)
{
    bn_player *pl = &g.sim.players[0];
    bn_interp_clear(&g.interp);
    g.ip_x = bn_interp_add64(&g.interp, &pl->x_q8);
    g.ip_y = bn_interp_add64(&g.interp, &pl->y_q8);
    g.ip_z = bn_interp_add64(&g.interp, &pl->z_q8);
    g.ip_eye = bn_interp_add32(&g.interp, &pl->eye);
    g.ip_vdz = bn_interp_add32(&g.interp, &pl->view_dz);
    g.seen_teleports = pl->teleports;
}

/* M8: игрок за тик прошёл стену-портал из сектора sec0: перенести прошлые значения реестра
 * (x, y, z) в новое пространство. 1 — перенесли (переход — портал, сдвиг не больше хода). */
static int carry_through_portal(int32_t sec0)
{
    const bn_world *w = g.sim.world;
    const bn_player *pl = &g.sim.players[0];
    bn_xform t;
    if (!w || w->numportals <= 0 || sec0 < 0 || g.ip_x < 0 || g.ip_y < 0 || g.ip_z < 0) return 0;
    if (bn_portal_path(w, sec0, pl->sector, 64, &t) != 0 || bn_xform_is_identity(&t)) return 0;
    bn_interp_entry *ex = &g.interp.e[g.ip_x], *ey = &g.interp.e[g.ip_y], *ez = &g.interp.e[g.ip_z];
    int64_t px, py;
    bn_xform_q8(&t, ex->prev, ey->prev, &px, &py);
    const int64_t dx = (px - ex->cur) >> 8, dy = (py - ey->cur) >> 8;
    if (dx * dx + dy * dy > (int64_t)1024 * 1024) return 0;
    ex->prev = px;
    ey->prev = py;
    ez->prev += bn_shl64(t.dz, 8);
    return 1;
}

/* Камера из игрока: позиция между тиками (реестр), угол и наклон — сразу из look_*. */
static void player_camera(bn_camera *c)
{
    const bn_player *pl = &g.sim.players[0];
    const int32_t a = bn_clock_alpha_q16(&g.clock);
    c->x = (bn_coord)(bn_interp_value(&g.interp, g.ip_x, a) >> 8);
    c->y = (bn_coord)(bn_interp_value(&g.interp, g.ip_y, a) >> 8);
    c->z = (bn_coord)((bn_interp_value(&g.interp, g.ip_z, a) >> 8) - bn_interp_value(&g.interp, g.ip_eye, a) +
                      bn_interp_value(&g.interp, g.ip_vdz, a));
    c->ang = g.args.play ? pl->ang : g.look_ang;
    c->horiz = g.args.play ? pl->horiz : g.look_horiz;
    /* землетрясение и взрывы рядом: камера дрожит (только вид, не симуляция) */
    const int32_t q = g.sim.game.active ? g.sim.game.pl[0].quake : 0;
    if (q > 0) {
        const uint32_t t = g.sim.tick * 2654435761u;
        c->x += (bn_coord)((int32_t)((t >> 8) & 15) - 8) * q / 4;
        c->y += (bn_coord)((int32_t)((t >> 12) & 15) - 8) * q / 4;
        c->z += (bn_coord)((int32_t)((t >> 16) & 15) - 8) * q * 4;
    }
    /* M8: глаза над потолком-порталом (под полом-порталом) — камера на этаже выше (ниже) */
    int32_t hint = pl->sector;
    if (hint >= 0 && g.world->numportals > 0) {
        int64_t ex = bn_shl64(c->x, 8), ey = bn_shl64(c->y, 8);
        int32_t ez = c->z;
        bn_xform acc;
        hint = bn_portal_settle_z(g.world, hint, &ex, &ey, &ez, &acc);
        if (!bn_xform_is_identity(&acc)) {
            c->x = (bn_coord)(ex >> 8);
            c->y = (bn_coord)(ey >> 8);
            c->z = ez;
            c->ang = bn_xform_angle(&acc, c->ang);
        }
    }
    int32_t s = bn_updatesector_z(g.world, c->x, c->y, c->z, hint);
    if (s < 0) s = bn_updatesector(g.world, c->x, c->y, hint);
    c->sector = s >= 0 ? s : hint;
}

/* Текст поверх 3D: белый с тёмной тенью, чтобы читался на любой текстуре. */
static void hud_text(int32_t x, int32_t y, const char *str)
{
    const int32_t k = ui_scale();
    bn_sw8_text(&g.frame, x + 1, y + 1, k, BN_TC_BLACK, str);
    bn_sw8_text(&g.frame, x, y, k, BN_TC_WHITE, str);
}

/* Вывод кадра: обычный (SW8 и всё остальное) или слой HUD поверх текстуры GPU (M9). */
static void present_current(int32_t w, int32_t h)
{
    if (g.gpu_overlay && g.gpu && bn_gpu_color_is_rgb(g.gpu)) {
        /* M9.5: кадр true color; вспышка урона, бонуса, воды — та же, что у палитры HUD */
        const int32_t *fk = g.ui.flash_rgbk;
        const float flash[4] = { (float)fk[0] / 255.0f, (float)fk[1] / 255.0f, (float)fk[2] / 255.0f, (float)fk[3] / 256.0f };
        bn_present_frame_over_rgb(g.present, bn_gpu_color_texture(g.gpu), flash, &g.frame, w, h);
    } else if (g.gpu_overlay && g.gpu) bn_present_frame_over(g.present, bn_gpu_color_texture(g.gpu), &g.frame, w, h);
    else bn_present_frame(g.present, &g.frame, w, h);
}

/* 3D-вид в кадр: SW8 (эталон) или GPU «Millennium» (M9, F4). Сбой GPU — кадр рисует SW8. */
static void render_world(bn_frame8 *f, const bn_camera *c)
{
    /* кадр в память (наклон, --dump-frame) — только палитрой; у true color — SW8 */
    if (g.use_gpu == 1 && g.gpu && bn_gpu_render_view(g.gpu, f, g.world, c, &g.gstats) == 0) return;
    bn_sw8_render_view(g.renderer, f, g.world, c, NULL, &g.rstats);
}

static void render_3d_view(void)
{
    /* позиция интерполируется между тиками, угол и горизонт — текущие */
    bn_camera c = g.cam;
    if (!g.noclip && g.sim.world) {
        player_camera(&c);
    } else {
        int64_t a = bn_clock_alpha_q16(&g.clock);
        c.x = (bn_coord)(g.cam_prev.x + ((((int64_t)g.cam.x - g.cam_prev.x) * a) >> 16));
        c.y = (bn_coord)(g.cam_prev.y + ((((int64_t)g.cam.y - g.cam_prev.y) * a) >> 16));
        c.z = (bn_coord)(g.cam_prev.z + ((((int64_t)g.cam.z - g.cam_prev.z) * a) >> 16));
        int32_t s = bn_updatesector_z(g.world, c.x, c.y, c.z, g.cam.sector);
        if (s < 0) s = bn_updatesector(g.world, c.x, c.y, g.cam.sector);
        c.sector = s >= 0 ? s : g.cam.sector;
    }

    uint64_t t0 = bn_plat_time_ns();
    /* M5: мир между тиками (двери, лифты, враги) и своё тело не видно */
    const int32_t body = (!g.noclip && g.sim.world) ? g.sim.players[0].body : -1;
    uint16_t body_cstat = 0;
    if (body >= 0) { body_cstat = g.world->sprites[body].cstat; g.world->sprites[body].cstat |= BN_SPR_INVISIBLE; }
    bn_game_lerp_apply(&g.sim.game, g.world, bn_clock_alpha_q16(&g.clock));
    /* «камера в тайл» рисует SW8; GPU заливает обновлённые тайлы-экраны в атлас */
    if (bn_sw8_update_viewscreens(g.renderer, &g.tiles, g.world) > 0 && g.use_gpu && g.gpu)
        for (int32_t i = 0; i < BN_MAXSPRITES; ++i)
            if (bn_sprite_is_used(g.world, i) && g.world->sprites[i].lotag == BN_LOTAG_VIEWCAM)
                bn_gpu_tile_updated(g.gpu, g.world->sprites[i].hitag);
    if (g.tilt_on && g.tilt_pixels) {
        /* наклон: вид в отдельный кадр, затем поворот с запасом по масштабу (углы не видны) */
        bn_frame8 tf = { g.tilt_pixels, g.frame.width, g.frame.height, g.frame.width };
        render_world(&tf, &c);
        int64_t t_q16 = ((int64_t)g.sim.tick << 16) + bn_clock_alpha_q16(&g.clock);
        bn_angle osc = (bn_angle)(((uint64_t)t_q16 * UINT64_C(23860929)) >> 16);    /* период 3 с */
        bn_angle tilt = (bn_angle)(((int64_t)bn_sin_lerp(osc) * (int64_t)(BN_ANG_90 / 15)) >> 30);   /* ±6° */
        bn_sw8_fill_rect(&g.frame, 0, 0, g.frame.width, g.frame.height, 0);
        bn_sw8_src src = bn_sw8_src_frame(&tf);
        bn_sw8_rotatesprite(&g.frame, &src, g.paldata, g.frame.width << 15, g.frame.height << 15, 75366, tilt,
                            0, 0, BN_RS_NOSCALE | BN_RS_NOSHADE | BN_RS_NOMASK, NULL);
    } else if (g.use_gpu && g.gpu && !g.gpu_readback &&
               bn_gpu_render(g.gpu, g.world, &c, g.frame.width * (g.use_gpu == 2 ? g.args.gpu_scale : 1),
                             g.frame.height * (g.use_gpu == 2 ? g.args.gpu_scale : 1), &g.gstats) == 0) {
        /* M9: кадр остаётся в GPU; в память — только слой HUD (255 — прозрачно), present
         * накладывает его на текстуру кадра */
        memset(g.frame.pixels, 255, (size_t)g.frame.pitch * (size_t)g.frame.height);
        g.gpu_overlay = 1;
    } else {
        render_world(&g.frame, &c);
    }
    bn_game_lerp_restore(&g.sim.game, g.world);
    if (body >= 0) g.world->sprites[body].cstat = body_cstat;
    g.render_ns_win += bn_plat_time_ns() - t0;
    g.render_n_win++;

    /* HUD (M5): оружие в руках, здоровье, патроны, ключи, сообщения; в свободной камере — прицел */
    if (!g.noclip && g.sim.world) {
        const int64_t t_q16 = ((int64_t)g.sim.tick << 16) + bn_clock_alpha_q16(&g.clock);
        bn_ui_draw_hud(&g.ui, &g.frame, &g.tiles, g.paldata, &g.sim, 0, t_q16);
    } else {
        bn_sw8_src cross = bn_sw8_src_tile(&g.tiles.tiles[BN_PIC_CROSSHAIR]);
        bn_sw8_rotatesprite(&g.frame, &cross, g.paldata, 160 << 16, 100 << 16, 65536, 0, 0, 0, 0, NULL);
    }

    char line[48];
    bn_sw8_text(&g.frame, 7, 7, 1, BN_TC_BLACK, g.map_label);
    bn_sw8_text(&g.frame, 6, 6, 1, BN_TC_WHITE, g.map_label);
    const int32_t uk = ui_scale();
    if (g.noclip) hud_text(6, 22, "NOCLIP");
    else if (g.sim.world) {
        const bn_player *pl = &g.sim.players[0];
        char st[48];
        int n = 0;
        if (g.args.play) { memcpy(st + n, "DEMO ", 5); n += 5; }
        if (pl->flags & BN_PL_JETPACK) { memcpy(st + n, "JETPACK ", 8); n += 8; }
        if (pl->flags & BN_PL_IN_WATER) { memcpy(st + n, "WATER ", 6); n += 6; }
        if (pl->flags & BN_PL_CROUCH) { memcpy(st + n, "CROUCH ", 7); n += 7; }
        st[n] = 0;
        if (n) hud_text(6, 22, st);
    }
    fmt_num(line, g.use_gpu && g.gpu ? (g.use_gpu == 2 ? "TC FPS " : "GPU FPS ") : "FPS ", g.fps);
    bn_sw8_text(&g.frame, 6, 16, 1, BN_TC_WHITE, line);
    /* --takeover: подсказка, пока ведёт бот, и 3 с после того, как управление перешло игроку */
    if (g.args.takeover && g.sim.world && !g.noclip) {
        const char *tip = bot_driving() ? "BOT TOUR - PRESS ANY KEY TO PLAY"
                                        : (g.sim.tick - g.taken_tick < 180 ? "YOU HAVE CONTROL" : NULL);
        if (tip) hud_text((g.frame.width - 4 * uk * (int32_t)strlen(tip)) / 2, 20 * uk, tip);
    }
    if (g.noclip) {
        fmt_num(line, "SECTOR ", c.sector);
        hud_text(6, g.frame.height - 8 * uk, line);
        fmt_num(line, "RENDER US ", g.render_us);
        hud_text(110 * uk, g.frame.height - 8 * uk, line);
    }
}

/* 3D-вид рисуется в базовой палитре (M3), карта и тестовый кадр — в тестовой палитре M0. */
static const bn_palette *view_palette(void)
{
    if (g.editing) return bn_edapp_palette();
    return (g.view == VIEW_3D && g.renderer) ? &g.paldata->pal : &g.pal;
}

/* Камера под водой (сектор lotag 2): синяя палитра и глухой звук. M8: по сектору глаз, а не
 * тела — у поверхности воды-портала глаза могут быть уже над водой. */
static int32_t camera_underwater(void)
{
    if (g.noclip || !g.sim.world) return 0;
    bn_camera c;
    player_camera(&c);
    const int32_t s = c.sector;
    return s >= 0 && g.world->sectors[s].lotag == BN_LOTAG_WATER;
}

static void sync_palette(void)
{
    int32_t want = view_palette() == &g.pal ? 0 : 1;
    const bn_palette *p = view_palette();
    int32_t flash = 0;
    if (want == 1 && !g.noclip && g.sim.world && !g.editing) {
        p = bn_ui_palette(&g.ui, &g.sim, 0, camera_underwater(), p);
        flash = g.ui.flash_on;
    }
    if (g.present && (want != g.shown_pal || flash || g.shown_flash)) {
        bn_present_set_palette(g.present, p);
        g.shown_pal = want;
        g.shown_flash = flash;
    }
}

static void render_frame(void)
{
    g.gpu_overlay = 0;
    if (g.editing) { bn_edapp_render(); return; }
    if (g.view == VIEW_3D && g.world && g.renderer) { render_3d_view(); return; }
    if (g.view == VIEW_MAP && g.world) { render_map_view(); return; }
    bn_testcard_params tp;
    tp.tick      = g.sim.tick;
    tp.alpha_q16 = bn_clock_alpha_q16(&g.clock);
    tp.tps       = g.tps;
    tp.fps       = g.fps;
    tp.build_id  = (uint32_t)bn_plat_is_web();
    bn_sw8_testcard(&g.frame, &tp);
}

static void finish(void)
{
    /* Интервал — до последнего кадра, учтённого часами, а не до «сейчас»: иначе в замер
     * попадает работа после цикла (скриншот, запись файла), и тиков «не хватает»
     * (CI 2026-11-28: glReadPixels на llvmpipe+ASan ≈40 мс → diff=-2). */
    uint64_t elapsed = g.last_clock_ns - g.run_start_ns;
    /* Ожидаемое число шагов за прошедшее время; отклонение больше 1 — ошибка часов. */
    uint64_t expect_ticks = elapsed * BN_SIM_HZ / NS_PER_SEC;
    int64_t  diff = (int64_t)g.sim.tick - (int64_t)expect_ticks;
    uint32_t avg_tps = rate_rounded(g.sim.tick, elapsed);
    printf("[bn] done: ticks=%u elapsed_ms=%llu expected_ticks=%llu diff=%lld avg_tps=%u "
           "tps_range=[%u..%u] frames=%u dropped=%u hash=0x%016llx\n",
           g.sim.tick, (unsigned long long)(elapsed / 1000000u), (unsigned long long)expect_ticks,
           (long long)diff, avg_tps, g.tps_min, g.tps_max, g.frames, g.clock.dropped,
           (unsigned long long)bn_sim_hash(&g.sim));
    if (g.args.expect_tps) {
        int ok = avg_tps == g.args.expect_tps && diff >= -1 && diff <= 1 && g.clock.dropped == 0;
        printf("[bn] expect-tps %u: %s\n", g.args.expect_tps, ok ? "PASS" : "FAIL");
        if (!ok) g.exit_code = 1;
    }
    if (g.args.dump_frame) { g.gpu_readback = 1; render_frame(); dump_sw8_frame(g.args.dump_frame); }
    if (g.args.record) {
        bn_wbuf b;
        bn_wbuf_init(&b);
        bn_demo_write(&g.demo, &b);
        FILE *f = fopen(g.args.record, "wb");
        if (!f || b.failed || fwrite(b.data, 1, b.size, f) != b.size) { fprintf(stderr, "[bn] cannot write %s\n", g.args.record); g.exit_code = 1; }
        else printf("[bn] demo: %u ticks -> %s (%zu bytes)\n", g.demo.ticks, g.args.record, b.size);
        if (f) fclose(f);
        bn_wbuf_free(&b);
    }
    if (g.args.walkthrough && g.args.takeover) {
        printf("[bn] walkthrough: %s at tick %u, bot laps %d\n", g.taken ? "TAKEN OVER" : "BOT DRIVING", g.sim.tick, (int)g.laps);
    } else if (g.args.walkthrough) {
        const int route = bn_walker_route_done(&g.walker) && !g.walker.failed;
        const int ok = (g.sim.game.level_done || route) && !g.sim.game.pl[0].dead;
        printf("[bn] walkthrough: %s at tick %u, kills %d/%d, health %d\n",
               ok ? (g.sim.game.level_done ? "LEVEL DONE" : "ROUTE DONE") : "NOT DONE", g.sim.tick,
               (int)g.sim.game.pl[0].kills, (int)g.sim.game.kills_total, (int)g.sim.game.pl[0].health);
        if (!ok) g.exit_code = 1;
    }
    if (g.args.play) printf("[bn] demo played: %u of %u ticks, sim hash 0x%016llx\n", g.play_pos < g.demo.ticks ? g.play_pos : g.demo.ticks,
                            g.demo.ticks, (unsigned long long)bn_sim_hash(&g.sim));
    if (g.args.edit) {
        char msg[160];
        const int32_t bad = bn_edit_check(g.edworld, msg, sizeof msg);
        printf("[bn] editor: macro %s, %d sectors, %d walls, %d sprites, check %d, world hash 0x%016llx\n",
               bn_edapp_macro_done() ? "done" : "NOT DONE", (int)g.edworld->numsectors, (int)g.edworld->numwalls,
               (int)g.edworld->sprites_used, (int)bad, (unsigned long long)bn_edapp_world_hash());
        if (g.args.edit_macro && (!bn_edapp_macro_done() || bn_edapp_macro_errors() || bad)) g.exit_code = 1;
    }
}

/* Враги уровня по видам (из описаний в сценариях) — видно, что мод подключился. */
static void log_enemies(void)
{
    const bn_scripts *sc = g.sim.scripts;
    int32_t n[BN_MAX_ENEMY_DEFS];
    memset(n, 0, sizeof n);
    for (int32_t i = 0; i < g.sim.game.nactors_hi; ++i) {
        const bn_actor *a = &g.sim.game.actors[i];
        const int32_t d = bn_game_enemy_def(a);
        if (d >= 0 && d < BN_MAX_ENEMY_DEFS) n[d]++;
    }
    char line[512];
    int len = snprintf(line, sizeof line, "[bn] enemies: %d total", (int)g.sim.game.kills_total);
    for (int32_t d = 0; d < bn_scripts_enemy_count(sc) && len > 0 && (size_t)len < sizeof line; ++d)
        len += snprintf(line + len, sizeof line - (size_t)len, ", %s %d", bn_scripts_enemy(sc, d)->name, (int)n[d]);
    printf("%s\n", line);
}

/* Мод и сценарии (M6): до подключения мира — мод может задать карту. 0 — ошибка. */
static int setup_content(void)
{
    char err[512];
    if (g.args.mod) {
        if (bn_mod_open(&g.mod, g.args.mod, err, sizeof err)) { fprintf(stderr, "[bn] mod: %s\n", err); return 0; }
        g.have_mod = 1;
        if (g.mod.map[0] && !g.args.map_path && !g.args.testmap) {
            bn_mod_path(&g.mod, g.mod.map, g.mod_map, sizeof g.mod_map);
            g.args.map_path = g.mod_map;
        }
    }
    if (g.have_mod || g.args.scripts) {
        bn_scripts *sc = bn_mod_load_scripts(g.have_mod ? &g.mod : NULL, g.args.scripts, err, sizeof err);
        if (!sc) { fprintf(stderr, "[bn] scripts: %s\n", err); return 0; }
        bn_scripts_set_active(sc);
        g.scripts = sc;
    } else {
        g.scripts = bn_scripts_builtin();
    }
    return 1;
}

static int same_layout(const bn_scripts *a, const bn_scripts *b)
{
    if (bn_scripts_enemy_count(a) != bn_scripts_enemy_count(b) || bn_scripts_weapon_count(a) != bn_scripts_weapon_count(b)) return 0;
    for (int32_t i = 0; i < bn_scripts_enemy_count(a); ++i)
        if (strcmp(bn_scripts_enemy(a, i)->name, bn_scripts_enemy(b, i)->name) != 0) return 0;
    return 1;
}

static int dev_mode(void)
{
#if defined(NDEBUG)
    return g.args.dev;
#else
    return 1;
#endif
}

static void restart_level(void);

/* F5 (разработка): сценарии и тайлы мода заново с диска. Описания те же — игра идёт дальше
 * с новым «мозгом»; изменились — уровень заново. */
static void reload_content(void)
{
    if (!dev_mode()) { printf("[bn] F5: hot reload is for development (debug build or --dev)\n"); return; }
    if (g.args.record || g.args.play) { printf("[bn] F5: not while a demo is recorded or played\n"); return; }
    char err[512];
    bn_scripts *sc = bn_mod_load_scripts(g.have_mod ? &g.mod : NULL, g.args.scripts, err, sizeof err);
    if (!sc) { printf("[bn] F5: %s (old scripts stay)\n", err); return; }
    if (g.have_mod) {
        bn_tileset_free(&g.tiles);
        if (bn_tileset_make_test(&g.tiles) || bn_mod_load_tiles(&g.mod, &g.tiles, err, sizeof err))
            printf("[bn] F5: tiles: %s\n", err);
        if (load_voxels()) printf("[bn] F5: voxels failed\n");
        bn_gpu_tiles_changed(g.gpu);                 /* M9: атлас GPU — заново */
    }
    bn_scripts *old = g.scripts;
    const int same = same_layout(old, sc);
    g.scripts = sc;
    g.scripts_warned = 0;
    bn_scripts_set_active(sc);
    if (same) g.sim.scripts = sc;
    else restart_level();
    if (old != bn_scripts_builtin()) bn_scripts_free(old);
    printf("[bn] F5: scripts reloaded (%s)\n", same ? "game continues" : "definitions changed: level restarted");
}

void bn_app_reload(void) { reload_content(); }

/* Уровень заново: свежая копия карты, новая симуляция (M5). */
static void restart_level(void)
{
    bn_world_copy(g.world, g.map);
    bn_sim_init(&g.sim, UINT64_C(0xB0175EED), 1);
    bn_sim_attach_world(&g.sim, g.world, NULL);
    g.look_ang = g.sim.players[0].ang;
    g.look_horiz = 0;
    interp_register();
    bn_ui_reset(&g.ui);
    printf("[bn] level restarted\n");
    log_enemies();
}

/* M7: F9 в редакторе — играть на редактируемой карте (после проверки); F9 в игре — назад. */
static void edit_play(void)
{
    char msg[160];
    const int32_t bad = bn_edit_check(g.edworld, msg, sizeof msg);
    if (bad || g.edworld->numsectors == 0 || g.edworld->start.sector < 0) {
        char m[200];
        snprintf(m, sizeof m, "! cannot play: %s", bad ? msg : "no sectors or no player start");
        bn_edapp_message(m);
        return;
    }
    if (bn_world_copy(g.map, g.edworld)) { bn_edapp_message("! out of memory"); return; }
    restart_level();
    g.editing = 0;
    g.from_editor = 1;
    g.view = VIEW_3D;
    g.noclip = 0;
    bn_plat_set_editor(0);
    printf("[bn] editor: playing the edited map (F9 - back to the editor)\n");
}

static void edit_resume(void)
{
    g.editing = 1;
    bn_plat_set_editor(1);
    bn_edapp_message("editor (F9 - play again)");
    printf("[bn] editor: back to editing\n");
}

static void bn_frame(void)
{
    bn_plat_events ev;
    bn_plat_poll(&ev);
    if (ev.quit) g.running = 0;
    if (ev.toggle_fullscreen) { g.fullscreen = !g.fullscreen; bn_plat_set_fullscreen(g.fullscreen); }
    if (g.editing) {
        int32_t w = 0, h = 0;
        bn_plat_drawable_size(&w, &h);
        bn_edapp_events(&ev, w, h);
        const uint32_t r = bn_edapp_requests();
        if (r & BN_UI_REQ_QUIT) g.running = 0;
        if (r & BN_UI_REQ_PLAY) edit_play();
    } else if (g.from_editor) {
        for (int32_t i = 0; i < ev.nkeys; ++i)
            if (ev.keyq[i].key == BN_K_F9) { edit_resume(); break; }
    }
    if (ev.toggle_view) g.view = (g.view + 1) % VIEW_COUNT;
    /* M9: F4 — 3D-вид рисует GPU «Millennium» или SW8 (эталон) */
    if (!g.editing)
        for (int32_t i = 0; i < ev.nkeys; ++i)
            if (ev.keyq[i].key == BN_K_F4 && g.gpu) {
                g.use_gpu = (g.use_gpu + 1) % 3;                  /* SW8 → GPU (палитра) → true color → SW8 */
                bn_gpu_set_truecolor(g.gpu, g.use_gpu == 2, 0);
                printf("[bn] renderer: %s\n", g.use_gpu == 2 ? "GPU (Millennium, true color)"
                                              : (g.use_gpu ? "GPU (Millennium, palette mode)" : "SW8"));
            }
    if (ev.toggle_tilt) g.tilt_on = !g.tilt_on;
    if (ev.reload) reload_content();
    if (ev.toggle_noclip && g.sim.world) {
        g.noclip = !g.noclip;
        if (g.noclip) {                            /* свободная камера — из глаз игрока */
            player_camera(&g.cam);
            g.cam_prev = g.cam;
        }
    }
    const uint32_t pressed_keys = ev.keys & ~g.prev_keys;
    g.prev_keys = ev.keys;
    g.keys = ev.keys;
    /* --takeover: игровая клавиша, колесо или мышь (захваченная) — управление игроку */
    if (bot_driving() && g.sim.world && !g.editing) {
        if (pressed_keys) take_over("key");
        else if (ev.wheel) take_over("mouse wheel");
        else if (ev.mouse_captured && (ev.mouse_dx || ev.mouse_dy)) take_over("mouse");
    }
    g.wheel += bot_driving() ? 0 : ev.wheel;
    if (!bot_driving()) cam_mouse(ev.mouse_dx, ev.mouse_dy);
    if (ev.toggle_scanlines && g.present) {
        g.scanlines = g.scanlines ? 0 : 60;
        bn_present_set_scanlines(g.present, g.scanlines);
    }

    uint64_t now = bn_plat_time_ns();
    if (!g.clock.started) { g.run_start_ns = now; g.win_start_ns = now; g.win_start_alpha = 0; }
    int32_t due = bn_clock_steps_due(&g.clock, now);
    g.last_clock_ns = now;
    for (int32_t i = 0; i < due; ++i) {
        if (g.editing) {                       /* редактор: симуляция стоит, тик двигает камеру 3D */
            bn_edapp_tick(g.keys);
            bn_clock_consume(&g.clock);
            g.win_ticks++;
            continue;
        }
        /* --takeover (режим показа): маршрут без выхода бот проходит по кругу; уровень пройден,
         * смерть или сбой маршрута — управление игроку */
        if (g.args.takeover && bot_driving() && g.sim.world && !g.args.play) {
            if (g.sim.game.level_done || g.sim.game.pl[0].dead || g.walker.failed) take_over("bot finished");
            else if (bn_walker_route_done(&g.walker)) {
                bn_walker_init(&g.walker, g.walker.steps, g.walker.nsteps);
                g.laps++;
                printf("[bn] tour: lap %d done, the bot goes round again\n", (int)g.laps);
            }
        }
        /* Ввод тика (lockstep в будущем: bn_net_exchange → bn_sim_tick). В демо — из файла. */
        memset(g.inputs, 0, sizeof g.inputs);
        if (g.args.play) {
            if (g.play_pos < g.demo.ticks)
                memcpy(g.inputs, g.demo.inputs + (size_t)g.play_pos * g.demo.nplayers, g.demo.nplayers * sizeof(bn_input));
            else
                g.inputs[0].ang = (uint16_t)(g.sim.players[0].ang >> 16);   /* демо кончилось: стоим */
            g.play_pos++;
        } else if (bot_driving() && g.sim.world) {
            bn_walker_input(&g.walker, &g.sim, 0, &g.inputs[0]);
            g.look_ang = (bn_angle)g.inputs[0].ang << 16;
            g.look_horiz = 0;
            if (!g.args.takeover && !g.walk_done_tick && bn_walker_route_done(&g.walker)) g.walk_done_tick = g.sim.tick + 1;
        } else if (!g.noclip && g.sim.world) {
            player_input(g.keys, &g.inputs[0]);
        } else {
            g.inputs[0].ang = (uint16_t)(g.sim.players[0].ang >> 16);
            cam_tick(g.keys);
        }
        if (g.args.record) bn_demo_append(&g.demo, g.inputs);
        const int32_t sec0 = g.sim.players[0].sector;
        bn_interp_before_tick(&g.interp);
        bn_sim_tick(&g.sim, g.inputs);
        bn_interp_after_tick(&g.interp);
        if (g.sim.world && g.sim.players[0].teleports != g.seen_teleports) {
            /* M8: прошёл стену-портал — прошлое положение переносится тем же преобразованием
             * (камера между тиками едет без рывка); телепорт-эффектор — скачок */
            if (!carry_through_portal(sec0))
                for (int32_t k = 0; k < g.interp.n; ++k) bn_interp_reset(&g.interp, k);
            g.seen_teleports = g.sim.players[0].teleports;
            g.look_ang = g.sim.players[0].ang;          /* телепорт задаёт и направление взгляда */
        }
        if (g.sim.world) {
            bn_camera lc;
            player_camera(&lc);
            bn_ui_tick_events(&g.ui, &g.sim, 0, &lc);
        }
        bn_clock_consume(&g.clock);
        g.win_ticks++;
    }
    g.last_sim_q16 = ((int64_t)g.sim.tick << 16) + bn_clock_alpha_q16(&g.clock);

    /* M5: перезапуск уровня — игрок погиб и нажал E, или уровень пройден и нажата E */
    if (g.sim.world && !g.args.play && !g.editing &&
        (g.sim.game.restart || (g.sim.game.level_done && g.sim.tick > g.sim.game.level_done + 60 && (pressed_keys & BN_KEY_E))))
        restart_level();
    if (g.sim.world && !g.args.headless && !g.editing) {
        bn_camera lc;
        if (g.noclip) lc = g.cam; else player_camera(&lc);
        bn_ui_audio_frame(&g.ui, &g.sim, &lc, camera_underwater());
    }

    if (!g.args.headless && g.present) {
        int32_t w, h;
        render_frame();
        sync_palette();
        bn_plat_drawable_size(&w, &h);
        present_current(w, h);
        if (g.args.screenshot && g.args.seconds && now - g.run_start_ns >= (uint64_t)g.args.seconds * NS_PER_SEC)
            screenshot_gl(g.args.screenshot);
        bn_plat_swap();
    }
    g.frames++;
    g.win_frames++;

    /* секундное окно статистики */
    if (now - g.win_start_ns >= NS_PER_SEC) {
        uint64_t el = now - g.win_start_ns;
        /* Темп симуляции = прирост времени симуляции (целые тики + изменение доли alpha)
         * за реальное время окна. Без учёта alpha граница окна, попавшая между двумя
         * тиками, давала бы 59/61 при точных 60. */
        int32_t  alpha = bn_clock_alpha_q16(&g.clock);
        int64_t  sim_q16 = ((int64_t)g.win_ticks << 16) + alpha - g.win_start_alpha;
        g.tps = sim_q16 <= 0 ? 0 : (uint32_t)(((uint64_t)sim_q16 * NS_PER_SEC + (el << 15)) / (el << 16));
        g.win_start_alpha = alpha;
        g.fps = rate_rounded(g.win_frames, el);
        if (g.windows == 0 || g.tps < g.tps_min) g.tps_min = g.tps;
        if (g.windows == 0 || g.tps > g.tps_max) g.tps_max = g.tps;
        g.windows++;
        g.render_us = g.render_n_win ? (uint32_t)(g.render_ns_win / g.render_n_win / 1000u) : 0;
        g.render_ns_win = 0;
        g.render_n_win = 0;
        printf("[bn] t=%us tick=%u tps=%u fps=%u render_us=%u\n", g.windows, g.sim.tick, g.tps, g.fps, g.render_us);
        /* разработка: сценарии не хранят своего состояния (ADR-0008, п. 3) */
        if (dev_mode() && g.sim.scripts && !g.scripts_warned && bn_scripts_check(g.sim.scripts) != 0) {
            printf("[bn] WARNING: scripts changed their own state — replays and network games will desync (ADR-0008)\n");
            g.scripts_warned = 1;
        }
        g.win_ticks = g.win_frames = 0;
        g.win_start_ns = now;
    }

    if (g.args.seconds && now - g.run_start_ns >= (uint64_t)g.args.seconds * NS_PER_SEC)
        g.running = 0;
    /* --walkthrough: бот дошёл (или погиб, или сбился) — через 2 с выход */
    if (g.args.walkthrough && !g.args.takeover && g.sim.world &&
        ((g.sim.game.level_done && g.sim.tick > g.sim.game.level_done + 120) || g.sim.game.pl[0].dead > 120 || g.walker.failed ||
         (g.walk_done_tick && g.sim.tick > g.walk_done_tick + 120)))
        g.running = 0;

#if defined(__EMSCRIPTEN__)
    if (!g.running) {
        finish();
        emscripten_cancel_main_loop();
    }
#endif
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 1 << 16, n = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    while (buf) {
        n += fread(buf + n, 1, cap - n, f);
        if (n < cap) break;
        uint8_t *nb = (uint8_t *)realloc(buf, cap * 2);
        if (!nb) { free(buf); buf = NULL; break; }
        buf = nb;
        cap *= 2;
    }
    fclose(f);
    *size = n;
    return buf;
}

/* Загрузить карту (файл или синтетическую), проверить валидатором. */
static int load_world(void)
{
    g.map = bn_world_create();
    g.world = bn_world_create();
    if (!g.map || !g.world) { fprintf(stderr, "[bn] out of memory (world)\n"); return 0; }
    bn_world *loaded = g.world;
    const char *label;
    if (g.args.new_map) {
        label = "new";
    } else if (g.args.map_path) {
        size_t size = 0;
        uint8_t *data = read_file(g.args.map_path, &size);
        if (!data) { fprintf(stderr, "[bn] cannot read %s\n", g.args.map_path); return 0; }
        bn_mapio_info info;
        bn_mapio_status st = bn_map_read_any(g.world, data, size, &info);
        free(data);
        if (st != BN_MAPIO_OK) {
            fprintf(stderr, "[bn] %s: %s (%s)\n", g.args.map_path, bn_mapio_status_name(st), info.message);
            return 0;
        }
        label = strrchr(g.args.map_path, '/');
        label = label ? label + 1 : g.args.map_path;
    } else {
        bn_testmap_id id;
        int32_t param;
        label = g.args.testmap ? g.args.testmap : "slice";
        if (bn_testmap_parse(label, &id, &param) || bn_testmap_build(g.world, id, param)) {
            fprintf(stderr, "[bn] unknown test map: %s\n", label);
            return 0;
        }
    }
    size_t k = 0;
    for (; label[k] && k + 1 < sizeof g.map_label; ++k) {
        char c = label[k];
        g.map_label[k] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    g.map_label[k] = 0;

    if (bn_world_copy(g.map, loaded) != 0) { fprintf(stderr, "[bn] cannot copy the map\n"); return 0; }
    bn_val_report r;
    bn_map_validate(g.world, &r);
    printf("[bn] map %s: sectors=%d walls=%d sprites=%d, validate: %d error(s) %d warning(s)\n", label,
           (int)g.world->numsectors, (int)g.world->numwalls, (int)g.world->sprites_used, (int)r.errors, (int)r.warnings);
    for (int32_t i = 0; i < r.stored && i < 5; ++i)
        printf("[bn]   %s %s\n", r.issues[i].level == BN_VAL_ERROR ? "ERROR" : "warn ", r.issues[i].msg);
#if !defined(NDEBUG)
    /* debug-сборка: карта с ошибками инвариантов не загружается (HANDBOOK §6) */
    if (r.errors && !g.args.new_map) { fprintf(stderr, "[bn] map has invariant errors (debug build refuses it)\n"); return 0; }
#endif
    return 1;
}

/* M7: редактор — своя копия карты, путь сохранения, макрос. */
static int edit_setup(void)
{
    g.edworld = bn_world_create();
    if (!g.edworld || bn_world_copy(g.edworld, g.map)) { fprintf(stderr, "[bn] out of memory (editor)\n"); return 0; }
    const char *mp = g.args.map_path;
    const size_t ml = mp ? strlen(mp) : 0;
    const char *sp = g.args.save ? g.args.save : (ml > 6 && !strcmp(mp + ml - 6, ".bnmap") ? mp : "edited.bnmap");
    snprintf(g.save_path, sizeof g.save_path, "%s", sp);
    bn_edapp_cfg ec;
    ec.frame = &g.frame;
    ec.renderer = g.renderer;
    ec.paldata = g.paldata;
    ec.pal2d = &g.pal;
    ec.save_path = g.save_path;
    ec.export_name = g.args.export_path ? g.args.export_path : "export.bnmap";
    if (bn_edapp_init(&ec, g.edworld)) { fprintf(stderr, "[bn] out of memory (editor)\n"); return 0; }
    if (g.args.edit_macro) {
        size_t size = 0;
        uint8_t *data = read_file(g.args.edit_macro, &size);
        if (!data) { fprintf(stderr, "[bn] cannot read %s\n", g.args.edit_macro); return 0; }
        const int rc = bn_edapp_macro((const char *)data, size, g.args.macro_speed);
        free(data);
        if (rc) return 0;
        printf("[bn] editor macro %s: %u bytes, %d line(s) per frame\n", g.args.edit_macro, (unsigned)size, (int)g.args.macro_speed);
    }
    g.editing = 1;
    bn_plat_set_editor(1);
    printf("[bn] editor: %d sectors, save to %s (F1 - help, F9 - play)\n", (int)g.edworld->numsectors, g.save_path);
    return 1;
}

static int parse_args(int argc, char **argv, bn_args *a)
{
    memset(a, 0, sizeof *a);
    a->gpu_scale = 3;
    a->tc_fx = TC_FX_ALL;
    a->win_w = 0;                   /* 0 — по кадру: 1280×720 у широкого (ADR-0012), 960×720 у классического */
    a->win_h = 0;
    a->vsync = 1;
    for (int i = 1; i < argc; ++i) {
        const char *s = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if      (!strcmp(s, "--headless"))            a->headless = 1;
        else if (!strcmp(s, "--no-vsync"))            a->vsync = 0;
        else if (!strcmp(s, "--seconds") && v)      { a->seconds = (uint32_t)strtoul(v, NULL, 10); ++i; }
        else if (!strcmp(s, "--expect-tps") && v)   { a->expect_tps = (uint32_t)strtoul(v, NULL, 10); ++i; }
        else if (!strcmp(s, "--dump-frame") && v)   { a->dump_frame = v; ++i; }
        else if (!strcmp(s, "--screenshot") && v)   { a->screenshot = v; ++i; }
        else if (!strcmp(s, "--map") && v)          { a->map_path = v; ++i; }
        else if (!strcmp(s, "--testmap") && v)      { a->testmap = v; ++i; }
        else if (!strcmp(s, "--view") && v) {
            if (!strcmp(v, "3d")) a->view = VIEW_3D;
            else if (!strcmp(v, "map")) a->view = VIEW_MAP;
            else if (!strcmp(v, "card")) a->view = VIEW_CARD;
            else return 0;
            ++i;
        }
        else if (!strcmp(s, "--tilt"))                a->tilt = 1;
        else if (!strcmp(s, "--record") && v)       { a->record = v; ++i; }
        else if (!strcmp(s, "--play") && v)         { a->play = v; ++i; }
        else if (!strcmp(s, "--walkthrough"))         a->walkthrough = 1;
        else if (!strcmp(s, "--takeover"))            a->takeover = 1;
        else if (!strcmp(s, "--renderer") && v)     { a->gpu = !strcmp(v, "gpu") ? 1 : (!strcmp(v, "truecolor") ? 2 : 0); ++i; }
        else if (!strcmp(s, "--gpu-scale") && v)    { a->gpu_scale = atoi(v); if (a->gpu_scale < 1 || a->gpu_scale > 6) return 0; ++i; }
        else if (!strcmp(s, "--tc-fx") && v)        { if ((a->tc_fx = parse_tc_fx(v)) < 0) return 0; ++i; }
        else if (!strcmp(s, "--gpu-check"))           a->gpu_check = 1;
        else if (!strcmp(s, "--mod") && v)          { a->mod = v; ++i; }
        else if (!strcmp(s, "--scripts") && v)      { a->scripts = v; ++i; }
        else if (!strcmp(s, "--dev"))                 a->dev = 1;
        else if (!strcmp(s, "--edit"))                a->edit = 1;
        else if (!strcmp(s, "--new-map"))             a->new_map = 1;
        else if (!strcmp(s, "--save") && v)         { a->save = v; ++i; }
        else if (!strcmp(s, "--export") && v)       { a->export_path = v; ++i; }
        else if (!strcmp(s, "--edit-macro") && v)   { a->edit_macro = v; ++i; }
        else if (!strcmp(s, "--macro-speed") && v)  { a->macro_speed = (int32_t)strtol(v, NULL, 10); ++i; }
        else if (!strcmp(s, "--cam") && v) {
            if (sscanf(v, "%ld,%ld,%ld,%ld,%ld", &a->cam[0], &a->cam[1], &a->cam[2], &a->cam[3], &a->cam[4]) != 5) return 0;
            a->have_cam = 1;
            ++i;
        }
        else if (!strcmp(s, "--size") && v)         { if (sscanf(v, "%dx%d", &a->win_w, &a->win_h) != 2) return 0; ++i; }
        else if (!strcmp(s, "--frame") && v) {
            if (sscanf(v, "%dx%d", &a->frame_w, &a->frame_h) != 2 || a->frame_w < 64 || a->frame_h < 48 ||
                a->frame_w > BN_SW8_MAXW || a->frame_h > BN_SW8_MAXH) { fprintf(stderr, "[bn] --frame: WxH from 64x48 to 2048x2048\n"); return 0; }
            ++i;
        }
        else { fprintf(stderr, "[bn] unknown or incomplete argument: %s\n", s); return 0; }
    }
    if (a->screenshot && !a->seconds) { fprintf(stderr, "[bn] --screenshot requires --seconds\n"); return 0; }
    if ((a->new_map || a->edit_macro) && !a->edit) { fprintf(stderr, "[bn] --new-map and --edit-macro require --edit\n"); return 0; }
    return 1;
}

int main(int argc, char **argv)
{
    if (!parse_args(argc, argv, &g.args)) return 2;

    if (g.args.win_w <= 0 || g.args.win_h <= 0) {
        const int32_t fw = g.args.frame_w > 0 ? g.args.frame_w : (g.args.edit ? BN_SW8_CLASSIC_W : BN_SW8_DEFAULT_W);
        const int32_t fh = g.args.frame_h > 0 ? g.args.frame_h : (g.args.edit ? BN_SW8_CLASSIC_H : BN_SW8_DEFAULT_H);
        g.args.win_w = bn_frame_wide(fw, fh) ? 1280 : 960;
        g.args.win_h = 720;
    }
    bn_plat_config cfg = { "Build-Next M9", g.args.win_w, g.args.win_h, g.args.headless, g.args.vsync };
    if (!bn_plat_init(&cfg)) return 1;

    bn_clock_init(&g.clock, BN_SIM_HZ, BN_MAX_STEPS_PER_FRAME);
    bn_sim_init(&g.sim, UINT64_C(0xB0175EED), 1);
    memset(g.inputs, 0, sizeof g.inputs);

    if (!setup_content() || !load_world()) return 1;
    g.view = g.args.view;
    g.tilt_on = g.args.tilt;
    bn_palette_make_test(&g.pal);
    g.paldata = (bn_paldata *)malloc(sizeof *g.paldata);
    if (!g.paldata) return 1;
    bn_pal_make_base(g.paldata);
    if (bn_tileset_make_test(&g.tiles)) return 1;
    if (load_voxels()) return 1;
    if (g.have_mod) {
        char err[512];
        if (bn_mod_load_tiles(&g.mod, &g.tiles, err, sizeof err)) { fprintf(stderr, "[bn] mod: %s\n", err); return 1; }
        printf("[bn] mod %s: %d script(s), %d tile pack(s), tiles %d, map %s\n", g.mod.name, (int)g.mod.nscripts,
               (int)g.mod.ntiles, (int)g.tiles.count, g.mod.map[0] ? g.mod.map : "-");
    }
    g.renderer = bn_sw8_renderer_create(&g.tiles, g.paldata);
    if (!g.renderer) return 1;
    if (bn_ui_init(&g.ui, !g.args.headless)) fprintf(stderr, "[bn] sound bank failed (no sound)\n");
    memset(&g.cam, 0, sizeof g.cam);
    if (g.args.have_cam) {
        g.cam.x = (bn_coord)g.args.cam[0];
        g.cam.y = (bn_coord)g.args.cam[1];
        g.cam.z = (bn_coord)g.args.cam[2];
        g.cam.ang = bn_angle_from_build((int32_t)g.args.cam[3]);
        g.cam.horiz = (int32_t)g.args.cam[4];
        g.cam.sector = bn_updatesector_z(g.world, g.cam.x, g.cam.y, g.cam.z, -1);
        if (g.cam.sector < 0) { fprintf(stderr, "[bn] --cam is outside the map\n"); return 2; }
    } else {
        g.cam.x = g.world->start.x;
        g.cam.y = g.world->start.y;
        g.cam.z = g.world->start.z;
        g.cam.ang = g.world->start.ang;
        g.cam.sector = g.world->start.sector >= 0 ? g.world->start.sector
                                                  : bn_updatesector(g.world, g.cam.x, g.cam.y, -1);
    }
    g.cam_prev = g.cam;

    /* игрок (M4): симуляция с миром; --cam — свободная камера; --play / --record — демо */
    const uint64_t map_hash = bn_demo_map_hash(g.world);
    if (g.args.play) {
        size_t size = 0;
        uint8_t *data = read_file(g.args.play, &size);
        if (!data || bn_demo_read(&g.demo, data, size)) { fprintf(stderr, "[bn] cannot read demo %s\n", g.args.play); free(data); return 1; }
        free(data);
        if (g.demo.map_hash != map_hash) fprintf(stderr, "[bn] warning: demo was recorded on another map\n");
        bn_sim_init(&g.sim, g.demo.seed, g.demo.nplayers);
        printf("[bn] demo %s: %u ticks, %u player(s)\n", g.args.play, g.demo.ticks, g.demo.nplayers);
    } else if (g.args.record) {
        bn_demo_init(&g.demo, UINT64_C(0xB0175EED), 1, map_hash);
    }
    if (!g.args.edit) bn_sim_attach_world(&g.sim, g.world, NULL);   /* редактор: мир — по F9 */
    g.look_ang = g.sim.players[0].ang;
    g.look_horiz = 0;
    g.noclip = g.args.have_cam && !g.args.play && !g.args.walkthrough;
    if (g.args.walkthrough) {
        int32_t n = 0;
        /* M8: на карте порталов — экскурсия по ней, иначе — маршрут вертикального среза */
        const int portals = !g.args.map_path && g.args.testmap && !strcmp(g.args.testmap, "portals");
        const bn_walk_step *route = portals ? bn_walk_route_portals(&n) : bn_walk_route_slice(&n);
        bn_walker_init(&g.walker, route, n);
    }
    interp_register();
    if (!g.args.edit) log_enemies();
    /* ADR-0012: кадр игры — 426×240 (16:9), редактора — 640×400 (его вёрстка — под классический кадр) */
    g.frame.width  = g.args.frame_w > 0 ? g.args.frame_w : (g.args.edit ? BN_SW8_CLASSIC_W : BN_SW8_DEFAULT_W);
    g.frame.height = g.args.frame_h > 0 ? g.args.frame_h : (g.args.edit ? BN_SW8_CLASSIC_H : BN_SW8_DEFAULT_H);
    g.frame.pitch  = g.frame.width;
    g.frame.pixels = (uint8_t *)calloc((size_t)g.frame.pitch * (size_t)g.frame.height, 1);
    g.tilt_pixels = (uint8_t *)malloc((size_t)g.frame.pitch * (size_t)g.frame.height);
    if (!g.frame.pixels) return 1;
    if (g.args.edit && !edit_setup()) return 1;

    if (!g.args.headless) {
        const char *missing = NULL;
        if (!bn_gl_load(bn_plat_gl_getproc, &missing)) {
            fprintf(stderr, "[bn] OpenGL function not available: %s\n", missing ? missing : "?");
            return 1;
        }
        printf("[bn] GL: %s | %s\n", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER));
        g.present = bn_present_create(g.frame.width, g.frame.height);
        if (!g.present) return 1;
        g.gpu = bn_gpu_create(&g.tiles, g.paldata);
        if (!g.gpu) fprintf(stderr, "[bn] GPU renderer is not available, SW8 only\n");
        g.use_gpu = g.gpu ? g.args.gpu : 0;
        if (g.gpu) bn_gpu_set_truecolor(g.gpu, g.use_gpu == 2, 0);
        apply_tc_fx();
        if (g.args.gpu_check) {
            const int ok = g.gpu && bn_app_gpu_check(0, 0, NULL, NULL) == 0;
            bn_gpu_destroy(g.gpu);
            bn_present_destroy(g.present);
            bn_plat_shutdown();
            return ok ? 0 : 1;
        }
        g.shown_pal = -1;

        /* Прогрев: драйверы (и WebGL) компилируют шейдеры и выделяют текстуры при
         * первой отрисовке. Это может занять сотни миллисекунд, и без прогрева часы
         * засчитали бы паузу как отставание и отбросили тики. Часы стартуют после прогрева. */
        for (int i = 0; i < 2; ++i) {
            int32_t w, h;
            render_frame();
            sync_palette();
            bn_plat_drawable_size(&w, &h);
            present_current(w, h);
            bn_plat_swap();
        }
    }
    printf("[bn] Build-Next M9: sim %d Hz, clock %d Hz, SW8 %dx%d, %s\n",
           BN_SIM_HZ, BN_CLOCK_HZ, (int)g.frame.width, (int)g.frame.height,
           g.args.headless ? "headless" : (bn_plat_is_web() ? "WebGL2" : "OpenGL 3.3"));

    g.running = 1;
#if defined(__EMSCRIPTEN__)
    emscripten_set_main_loop(bn_frame, 0, 1);   /* не возвращается */
#else
    while (g.running) {
        bn_frame();
        if (g.args.headless) bn_plat_sleep_ms(1);
    }
    finish();
    bn_gpu_destroy(g.gpu);
    bn_present_destroy(g.present);
    bn_demo_free(&g.demo);
    bn_sw8_renderer_destroy(g.renderer);
    bn_tileset_free(&g.tiles);
    bn_voxset_free(&g.voxels);
    free(g.paldata);
    free(g.tilt_pixels);
    bn_edapp_shutdown();
    bn_world_destroy(g.edworld);
    bn_world_destroy(g.world);
    bn_world_destroy(g.map);
    bn_ui_shutdown(&g.ui);
    free(g.frame.pixels);
    bn_plat_shutdown();
#endif
    return g.exit_code;
}
