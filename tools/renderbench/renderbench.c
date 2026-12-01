/*
 * renderbench — замер 3D-рендера SW8 и выгрузка кадров (M2, spec v2 §7).
 *
 *   renderbench [--testmap NAME | --map FILE] [--size WxH] [--cam x,y,z,ang,horiz]
 *               [--frames N] [--turn K] [--out F.ppm] [--tilesheet F.ppm]
 *
 * Камера: x, y, z — единицы мира (z ×16, ось вниз), ang — угол Build 0..2047, horiz —
 * сдвиг горизонта в пикселях. Без --cam — точка старта карты.
 * --turn K: K направлений по кругу из той же точки (кадр для --out — первое направление).
 * --tilesheet: все тайлы набора на одном листе (прозрачное — шахматкой) и выход.
 * Печатает среднее и лучшее время кадра в мс и статистику фронтенда.
 * Время: clock_gettime(CLOCK_MONOTONIC) (в wasm — performance.now(), доли мс), на MSVC —
 * timespec_get. Инструмент не входит в детерминированный код.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 199309L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/bn_angle.h"
#include "render/palette.h"
#include "render/sw8/sw8.h"
#include "render/sw8/sw8_render.h"
#include "render/sw8/sw8_tiles.h"
#include "render/sw8/sw8_pal.h"
#include "world/bn_geom.h"
#include "world/bn_map_io.h"
#include "world/bn_testmaps.h"
#include "render/sw8/sw8_vox.h"
#include "world/bn_world.h"

static uint64_t now_ns(void)
{
    struct timespec ts;
#if defined(_WIN32)
    timespec_get(&ts, TIME_UTC);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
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

static int write_ppm(const char *path, const bn_frame8 *fr, const bn_palette *pal)
{
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%d %d\n255\n", (int)fr->width, (int)fr->height);
    for (int32_t y = 0; y < fr->height; ++y)
        for (int32_t x = 0; x < fr->width; ++x) fwrite(pal->rgb[fr->pixels[y * fr->pitch + x]], 1, 3, f);
    fclose(f);
    return 1;
}

int main(int argc, char **argv)
{
    const char *testmap = "testbed", *map_path = NULL, *out = NULL, *sheet = NULL;
    int32_t W = BN_SW8_DEFAULT_W, H = BN_SW8_DEFAULT_H, frames = 100, turn = 1;
    int have_cam = 0;
    long cx = 0, cy = 0, cz = 0, cang = 0, chz = 0;
    for (int i = 1; i < argc; ++i) {
        const char *s = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(s, "--testmap") && v)      { testmap = v; ++i; }
        else if (!strcmp(s, "--map") && v)    { map_path = v; ++i; }
        else if (!strcmp(s, "--out") && v)    { out = v; ++i; }
        else if (!strcmp(s, "--tilesheet") && v) { sheet = v; ++i; }
        else if (!strcmp(s, "--frames") && v) { frames = atoi(v); ++i; }
        else if (!strcmp(s, "--turn") && v)   { turn = atoi(v); ++i; }
        else if (!strcmp(s, "--size") && v)   { if (sscanf(v, "%dx%d", &W, &H) != 2) return 2; ++i; }
        else if (!strcmp(s, "--cam") && v)    {
            if (sscanf(v, "%ld,%ld,%ld,%ld,%ld", &cx, &cy, &cz, &cang, &chz) != 5) return 2;
            have_cam = 1; ++i;
        } else { fprintf(stderr, "usage: see tools/renderbench/renderbench.c\n"); return 2; }
    }
    if (W < 16 || H < 16 || W > BN_SW8_MAXW || H > BN_SW8_MAXH || frames < 1 || turn < 1) return 2;

    bn_world *w = bn_world_create();
    if (!w) return 1;
    if (map_path) {
        size_t size = 0;
        uint8_t *data = read_file(map_path, &size);
        bn_mapio_info info;
        if (!data || bn_map_read_any(w, data, size, &info) != BN_MAPIO_OK) {
            fprintf(stderr, "cannot load %s\n", map_path);
            return 1;
        }
        free(data);
    } else {
        bn_testmap_id id;
        int32_t param;
        if (bn_testmap_parse(testmap, &id, &param) || bn_testmap_build(w, id, param)) {
            fprintf(stderr, "unknown test map %s\n", testmap);
            return 1;
        }
    }

    static bn_paldata pd;
    bn_pal_make_base(&pd);
    bn_tileset ts;
    if (bn_tileset_make_test(&ts)) return 1;
    static bn_voxset vox;                       /* M9.6: встроенные модели вокселей (спрайты типа 3) */
    bn_voxset_init(&vox);
    if (bn_voxset_make_builtin(&vox)) return 1;
    ts.vox = &vox;
    if (sheet) {
        /* лист 8 × N ячеек 136×136, тайл в масштабе 1:1 */
        const int32_t cols = 8, cell = 136, rows = (ts.count + cols - 1) / cols;
        bn_frame8 sh = { (uint8_t *)malloc((size_t)cols * cell * (size_t)rows * cell), cols * cell, rows * cell, cols * cell };
        if (!sh.pixels) return 1;
        memset(sh.pixels, bn_pal_index(BN_RAMP_EARTH, 2), (size_t)sh.pitch * (size_t)sh.height);
        for (int32_t i = 0; i < ts.count; ++i) {
            const bn_tile *t = &ts.tiles[i];
            const int32_t ox = (i % cols) * cell + 4, oy = (i / cols) * cell + 4;
            for (int32_t u = 0; u < (1 << t->wlog) && u < cell - 8; ++u)
                for (int32_t v = 0; v < (1 << t->hlog) && v < cell - 8; ++v) {
                    uint8_t c = t->data[(u << t->hlog) | v];
                    if (c == BN_PAL_TRANSPARENT) c = (((u >> 2) + (v >> 2)) & 1) ? bn_pal_index(BN_RAMP_GRAY, 5) : bn_pal_index(BN_RAMP_GRAY, 7);
                    sh.pixels[(oy + v) * sh.pitch + ox + u] = c;
                }
        }
        int ok = write_ppm(sheet, &sh, &pd.pal);
        free(sh.pixels);
        printf("%s %s (%d tiles)\n", ok ? "wrote" : "cannot write", sheet, (int)ts.count);
        return ok ? 0 : 1;
    }
    bn_sw8_renderer *r = bn_sw8_renderer_create(&ts, &pd);
    uint8_t *pix = (uint8_t *)malloc((size_t)W * (size_t)H);
    if (!r || !pix) return 1;
    bn_frame8 fr = { pix, W, H, W };

    bn_camera cam;
    memset(&cam, 0, sizeof cam);
    if (have_cam) {
        cam.x = (bn_coord)cx; cam.y = (bn_coord)cy; cam.z = (bn_coord)cz;
        cam.ang = bn_angle_from_build((int32_t)cang);
        cam.horiz = (int32_t)chz;
        cam.sector = bn_updatesector_z(w, cam.x, cam.y, cam.z, -1);
    } else {
        cam.x = w->start.x; cam.y = w->start.y; cam.z = w->start.z;
        cam.ang = w->start.ang; cam.sector = w->start.sector;
    }
    printf("camera %d,%d,%d ang=%u sector=%d size %dx%d\n", (int)cam.x, (int)cam.y, (int)cam.z,
           (unsigned)(cam.ang >> 21), (int)cam.sector, (int)W, (int)H);

    int32_t ncams = bn_sw8_update_viewscreens(r, &ts, w);
    if (ncams) printf("viewscreens: %d camera(s) rendered into tiles\n", (int)ncams);
    uint64_t total = 0, best_sum = 0;
    bn_sw8_stats sts;
    memset(&sts, 0, sizeof sts);
    for (int32_t k = 0; k < turn; ++k) {
        bn_camera c = cam;
        c.ang = cam.ang + (bn_angle)((uint64_t)k * 0x100000000ull / (uint64_t)turn);
        uint64_t best = UINT64_MAX;
        for (int32_t i = 0; i < frames; ++i) {
            uint64_t t0 = now_ns();
            bn_sw8_render_view(r, &fr, w, &c, NULL, &sts);
            uint64_t dt = now_ns() - t0;
            total += dt;
            if (dt < best) best = dt;
        }
        best_sum += best;
        if (k == 0 && out) {
            if (!write_ppm(out, &fr, &pd.pal)) { fprintf(stderr, "cannot write %s\n", out); return 1; }
            printf("wrote %s\n", out);
        }
        if (turn > 1)
            printf("  dir %2d: best %.3f ms  sectors=%d bunches=%d walls=%d cols=%d spans=%d open=%d\n", (int)k,
                   (double)best / 1e6, (int)sts.sectors, (int)sts.bunches, (int)sts.walls, (int)sts.wall_columns,
                   (int)sts.spans, (int)sts.open_columns);
    }
    printf("frame: avg %.3f ms, best %.3f ms (%d dir x %d frames)\n",
           (double)total / 1e6 / (double)(frames * turn), (double)best_sum / 1e6 / (double)turn, (int)turn, (int)frames);
    printf("stats: sectors=%d bunches=%d walls=%d wall_columns=%d spans=%d sprites=%d masks=%d mirrors=%d depth=%d open=%d overflow=%d\n",
           (int)sts.sectors, (int)sts.bunches, (int)sts.walls, (int)sts.wall_columns, (int)sts.spans,
           (int)sts.sprites, (int)sts.masks, (int)sts.mirrors, (int)sts.mirror_depth, (int)sts.open_columns, (int)sts.overflow);
    /* M9.4 (ADR-0011): тот же обход в режиме «только видимость» — оракул GPU-бэкенда */
    {
        static bn_sw8_visibility vis;
        uint64_t vtotal = 0, vbest_sum = 0;
        for (int32_t k = 0; k < turn; ++k) {
            bn_camera c = cam;
            c.ang = cam.ang + (bn_angle)((uint64_t)k * 0x100000000ull / (uint64_t)turn);
            uint64_t best = UINT64_MAX;
            for (int32_t i = 0; i < frames; ++i) {
                uint64_t t0 = now_ns();
                bn_sw8_render_visibility(r, &vis, NULL, W, H, w, &c, NULL);
                uint64_t dt = now_ns() - t0;
                vtotal += dt;
                if (dt < best) best = dt;
            }
            vbest_sum += best;
        }
        printf("visibility only (GPU oracle): avg %.3f ms, best %.3f ms, views %d, owner runs %d\n",
               (double)vtotal / 1e6 / (double)(frames * turn), (double)vbest_sum / 1e6 / (double)turn, (int)vis.nviews,
               (int)vis.nruns);
        bn_sw8_visibility_free(&vis);
    }
    bn_sw8_renderer_destroy(r);
    bn_tileset_free(&ts);
    bn_voxset_free(&vox);
    free(pix);
    bn_world_destroy(w);
    return 0;
}
