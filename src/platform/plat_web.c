/*
 * plat_web.c — функции, которые web-оболочка (web/shell.html) и тесты
 * (tests/web/smoke.mjs) вызывают из JS: Module._bn_debug_tps() и т. п.
 * Игровой логики в JS нет.
 */
#define _POSIX_C_SOURCE 200809L   /* setenv — отладочный разбор сверки GPU */
#include <stdlib.h>
#include <emscripten/emscripten.h>
#include <stdint.h>
#include "bn_app.h"
#include "render/sw8/sw8.h"

/* Прототипы нужны для -Wmissing-prototypes: функции экспортируются только в JS. */
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_tick(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_tps(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_fps(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_frames(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_dropped(void);
/* Время симуляции (тики с дробной частью alpha) и время часов одного и того же кадра.
 * По ним темп меряется без квантования «тики меняются только раз в кадр». */
EMSCRIPTEN_KEEPALIVE double   bn_debug_sim_ticks(void);
EMSCRIPTEN_KEEPALIVE double   bn_debug_clock_seconds(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_view(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_render_us(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_cam(int32_t i);   /* 0 — x, 1 — y, 2 — сектор */
/* Replay M4 в браузере: запустить и прочитать свёртку двумя половинами (JS без BigInt-хлопот). */
EMSCRIPTEN_KEEPALIVE void     bn_debug_replay_run(uint32_t ticks);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_replay_lo(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_replay_hi(void);
/* Приёмка M5 в браузере: бот проходит «вертикальный срез». */
EMSCRIPTEN_KEEPALIVE void     bn_debug_slice_run(uint32_t max_ticks);
EMSCRIPTEN_KEEPALIVE void     bn_debug_reload(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_slice_lo(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_slice_hi(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_slice_done(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_slice_ticks(void);
/* Приёмка M8 в браузере: экскурсия бота по карте порталов. */
EMSCRIPTEN_KEEPALIVE void     bn_debug_portals_run(uint32_t max_ticks);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_portals_lo(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_portals_hi(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_portals_done(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_portals_ticks(void);
/* M9.2: GPU «Millennium» против SW8 (PSNR): 0 — все виды не хуже порога; мин. PSNR ×100 и число видов. */
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_gpu_check(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_gpu_min_psnr(void);
EMSCRIPTEN_KEEPALIVE void     bn_debug_gpu_dump_on(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_gpu_views(void);

/* M7: редактор — состояние макроса, хэш карты, проход бота по отредактированной карте. */
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_edit_state(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_hash_lo(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_hash_hi(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_edit_bad(void);
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_refusals(void);
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_edit_walk(uint32_t max_ticks);   /* 1 — бот прошёл */
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_walk_ticks(void);

EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_tick(void)    { bn_app_stats s; bn_app_get_stats(&s); return s.tick; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_tps(void)     { bn_app_stats s; bn_app_get_stats(&s); return s.tps; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_fps(void)     { bn_app_stats s; bn_app_get_stats(&s); return s.fps; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_frames(void)  { bn_app_stats s; bn_app_get_stats(&s); return s.frames; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_dropped(void) { bn_app_stats s; bn_app_get_stats(&s); return s.dropped; }
EMSCRIPTEN_KEEPALIVE double   bn_debug_sim_ticks(void) { bn_app_stats s; bn_app_get_stats(&s); return (double)s.sim_q16 / 65536.0; }
EMSCRIPTEN_KEEPALIVE double   bn_debug_clock_seconds(void) { bn_app_stats s; bn_app_get_stats(&s); return (double)s.clock_ns / 1e9; }
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_view(void)      { bn_app_stats s; bn_app_get_stats(&s); return s.view; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_render_us(void) { bn_app_stats s; bn_app_get_stats(&s); return s.render_us; }
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_cam(int32_t i)
{
    bn_app_stats s;
    bn_app_get_stats(&s);
    return i == 0 ? s.cam_x : (i == 1 ? s.cam_y : s.cam_sector);
}

static uint64_t g_replay_fold;
EMSCRIPTEN_KEEPALIVE void     bn_debug_replay_run(uint32_t ticks) { g_replay_fold = bn_app_replay_traps(ticks); }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_replay_lo(void) { return (uint32_t)g_replay_fold; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_replay_hi(void) { return (uint32_t)(g_replay_fold >> 32); }

static uint64_t g_slice_fold;
static int32_t  g_slice_done;
static uint32_t g_slice_ticks;
EMSCRIPTEN_KEEPALIVE void     bn_debug_slice_run(uint32_t max_ticks) { g_slice_fold = bn_app_slice_walkthrough(max_ticks, &g_slice_done, &g_slice_ticks); }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_slice_lo(void) { return (uint32_t)g_slice_fold; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_slice_hi(void) { return (uint32_t)(g_slice_fold >> 32); }
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_slice_done(void) { return g_slice_done; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_slice_ticks(void) { return g_slice_ticks; }

static uint64_t g_portals_fold;
static int32_t  g_portals_done;
static uint32_t g_portals_ticks;
EMSCRIPTEN_KEEPALIVE void     bn_debug_portals_run(uint32_t max_ticks) { g_portals_fold = bn_app_portals_tour(max_ticks, &g_portals_done, &g_portals_ticks); }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_portals_lo(void) { return (uint32_t)g_portals_fold; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_portals_hi(void) { return (uint32_t)(g_portals_fold >> 32); }
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_portals_done(void) { return g_portals_done; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_portals_ticks(void) { return g_portals_ticks; }

static int32_t g_gpu_psnr, g_gpu_views;
/* В браузере сверка — в классическом кадре 640×400: в CI WebGL2 — программный SwiftShader, а он при
 * широком обзоре (кадр 16:9, ADR-0012) теряет часть треугольника пола у края кадра в одном из видов
 * (на Mesa и видеокартах — верно). Кадр 426×240 сверяет native-задание CI на Mesa (DEVLOG #020). */
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_gpu_check(void)
{
    return bn_app_gpu_check(BN_SW8_CLASSIC_W, BN_SW8_CLASSIC_H, &g_gpu_psnr, &g_gpu_views);
}
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_gpu_min_psnr(void) { return g_gpu_psnr; }
/* Разбор сверки в браузере: кадры SW8, GPU и отличий — в /gpu-dump виртуальной ФС (Module.FS.readFile) */
EMSCRIPTEN_KEEPALIVE void     bn_debug_gpu_dump_on(void) { setenv("BN_GPU_DUMP", "/gpu-dump", 1); }
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_gpu_views(void) { return g_gpu_views; }
EMSCRIPTEN_KEEPALIVE void     bn_debug_reload(void) { bn_app_reload(); }

static uint64_t g_edit_hash;
static int32_t  g_edit_bad;
static uint32_t g_edit_refusals, g_edit_walk_ticks;
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_edit_state(void) { return bn_app_edit_state(&g_edit_hash, &g_edit_bad, &g_edit_refusals); }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_hash_lo(void) { return (uint32_t)g_edit_hash; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_hash_hi(void) { return (uint32_t)(g_edit_hash >> 32); }
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_edit_bad(void) { return g_edit_bad; }
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_refusals(void) { return g_edit_refusals; }
EMSCRIPTEN_KEEPALIVE int32_t  bn_debug_edit_walk(uint32_t max_ticks)
{
    int32_t done = 0;
    bn_app_edit_walkthrough(max_ticks, &done, &g_edit_walk_ticks);
    return done;
}
EMSCRIPTEN_KEEPALIVE uint32_t bn_debug_edit_walk_ticks(void) { return g_edit_walk_ticks; }
