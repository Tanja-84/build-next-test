/*
 * spritebake — спрайт из своей low-poly модели (M6, spec v2 «Спрайты из 3D»): OBJ + MTL →
 * кадры «8 направлений» в палитре Build-Next → пакет BNTILES и/или картинки TGA для ручной
 * доводки (потом — tilepack build).
 *
 *   spritebake <model.obj> [параметры]
 *     --object NAME[:VIEWS]  поза — объект или группа OBJ (можно несколько; по порядку тайлов);
 *                            VIEWS — 1, 5 (ROT5) или 8 (ROT8), по умолчанию --views
 *     --views N              кадров на позу по умолчанию (5)
 *     --size N               высота кадра в пикселях, степень двойки (64)
 *     --scale X              единиц модели на пиксель (по умолчанию — общий для всех поз)
 *     --front -z|+z|+x|-x    куда смотрит модель (−z — как экспорт OBJ из Blender)
 *     --ambient N            рассеянный свет 0..256 (96)
 *     --no-outline           без тёмной обводки силуэта
 *     --mtl FILE             материалы (по умолчанию — mtllib из OBJ)
 *     --pic N                номер первого тайла (200)
 *     --pack FILE.bntiles    записать пакет
 *     --tga DIR              записать кадры DIR/NAME_<номер>.tga и манифест DIR/NAME.tiles
 *     --name NAME            имя для файлов TGA (по умолчанию — имя модели)
 *
 * Модель: Y — вверх, начало координат — на полу под моделью. Позы с общим масштабом
 * совпадают по размеру — их можно чередовать в анимации (шаг A/B, выстрел, боль, гибель).
 */
#include "../content/bn_content.h"
#include "render/sw8/sw8_pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_POSES 32

typedef struct { const char *object; int32_t views; bn_model model; } pose;

static int usage(void)
{
    fprintf(stderr, "usage: spritebake <model.obj> [--object NAME[:VIEWS]]... [--views N] [--size N] [--scale X]\n"
                    "       [--front -z|+z|+x|-x] [--ambient N] [--no-outline] [--mtl FILE] [--pic N]\n"
                    "       [--pack FILE.bntiles] [--tga DIR] [--name NAME]\n");
    return 2;
}

static int parse_int(const char *s, long lo, long hi, long *out)
{
    char *e;
    const long v = strtol(s, &e, 10);
    if (*e || v < lo || v > hi) return -1;
    *out = v;
    return 0;
}

/* Имя файла без каталога и расширения. */
static void base_name(const char *path, char *out, size_t cap)
{
    const char *s = strrchr(path, '/'), *b = strrchr(path, '\\');
    if (b && (!s || b > s)) s = b;
    snprintf(out, cap, "%s", s ? s + 1 : path);
    char *dot = strrchr(out, '.');
    if (dot) *dot = '\0';
}

/* mtllib из текста OBJ (первое упоминание). */
static int find_mtllib(const char *obj, char *out, size_t cap)
{
    for (const char *p = obj; p && *p;) {
        while (*p == ' ' || *p == '\t') ++p;
        if (strncmp(p, "mtllib", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
            p += 7;
            while (*p == ' ' || *p == '\t') ++p;
            size_t n = 0;
            while (p[n] && p[n] != '\n' && p[n] != '\r' && n + 1 < cap) { out[n] = p[n]; ++n; }
            while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t')) --n;
            out[n] = '\0';
            return n > 0;
        }
        p = strchr(p, '\n');
        if (p) ++p;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    const char *obj_path = argv[1], *mtl_path = NULL, *pack_path = NULL, *tga_dir = NULL, *name = NULL;
    bn_bake_opts opt;
    bn_bake_defaults(&opt);
    long first = 200;
    int64_t scale = 0;
    static pose poses[MAX_POSES];
    int32_t nposes = 0;
    for (int i = 2; i < argc; ++i) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        long n = 0;
        if (strcmp(a, "--no-outline") == 0) { opt.outline = 0; continue; }
        if (!v) return usage();
        ++i;
        if (strcmp(a, "--object") == 0) {
            if (nposes >= MAX_POSES) { fprintf(stderr, "too many poses (max %d)\n", MAX_POSES); return 2; }
            static char names[MAX_POSES][128];
            snprintf(names[nposes], sizeof names[nposes], "%s", v);
            char *colon = strrchr(names[nposes], ':');
            poses[nposes].views = 0;
            if (colon) {
                *colon = '\0';
                if (parse_int(colon + 1, 1, 8, &n) || (n != 1 && n != 5 && n != 8)) { fprintf(stderr, "%s: views must be 1, 5 or 8\n", v); return 2; }
                poses[nposes].views = (int32_t)n;
            }
            poses[nposes].object = names[nposes];
            ++nposes;
        } else if (strcmp(a, "--views") == 0) {
            if (parse_int(v, 1, 8, &n) || (n != 1 && n != 5 && n != 8)) { fprintf(stderr, "--views must be 1, 5 or 8\n"); return 2; }
            opt.views = (int32_t)n;
        } else if (strcmp(a, "--size") == 0) {
            if (parse_int(v, 8, 1024, &n) || (n & (n - 1))) { fprintf(stderr, "--size must be a power of two 8..1024\n"); return 2; }
            opt.size = (int32_t)n;
        } else if (strcmp(a, "--scale") == 0) {
            const char *e = v;
            if (bn_parse_q16(v, &e, &scale) != 0 || *e || scale <= 0) { fprintf(stderr, "bad --scale\n"); return 2; }
        } else if (strcmp(a, "--front") == 0) {
            static const char *const k_front[4] = { "-z", "+z", "+x", "-x" };
            opt.front = -1;
            for (int32_t k = 0; k < 4; ++k) if (strcmp(v, k_front[k]) == 0) opt.front = k;
            if (opt.front < 0) { fprintf(stderr, "--front: -z, +z, +x or -x\n"); return 2; }
        } else if (strcmp(a, "--ambient") == 0) {
            if (parse_int(v, 0, 256, &n)) { fprintf(stderr, "--ambient: 0..256\n"); return 2; }
            opt.ambient = (int32_t)n;
        } else if (strcmp(a, "--mtl") == 0) mtl_path = v;
        else if (strcmp(a, "--pic") == 0) {
            if (parse_int(v, 0, BN_TILES_MAX - 1, &first)) { fprintf(stderr, "--pic: 0..%d\n", BN_TILES_MAX - 1); return 2; }
        } else if (strcmp(a, "--pack") == 0) pack_path = v;
        else if (strcmp(a, "--tga") == 0) tga_dir = v;
        else if (strcmp(a, "--name") == 0) name = v;
        else return usage();
    }
    if (!pack_path && !tga_dir) { fprintf(stderr, "nothing to write: give --pack and/or --tga\n"); return 2; }
    if (nposes == 0) { poses[0].object = NULL; poses[0].views = 0; nposes = 1; }

    size_t osize = 0, msize = 0;
    char *obj = (char *)bn_file_read(obj_path, &osize);
    if (!obj) { fprintf(stderr, "%s: cannot read\n", obj_path); return 1; }
    char dir[512], mtl_buf[1024], lib[512];
    bn_path_dir(obj_path, dir, sizeof dir);
    if (!mtl_path && find_mtllib(obj, lib, sizeof lib)) { snprintf(mtl_buf, sizeof mtl_buf, "%s%s", dir, lib); mtl_path = mtl_buf; }
    char *mtl = mtl_path ? (char *)bn_file_read(mtl_path, &msize) : NULL;
    if (mtl_path && !mtl) { fprintf(stderr, "%s: cannot read\n", mtl_path); free(obj); return 1; }

    char err[384];
    int rc = 0;
    const bn_model *models[MAX_POSES];
    for (int32_t p = 0; p < nposes && !rc; ++p) {
        bn_model_init(&poses[p].model);
        if (bn_obj_parse(&poses[p].model, obj, osize, poses[p].object, err, sizeof err) != 0 ||
            (mtl && bn_mtl_parse(&poses[p].model, mtl, msize, err, sizeof err) != 0)) {
            fprintf(stderr, "%s%s%s: %s\n", obj_path, poses[p].object ? " object " : "", poses[p].object ? poses[p].object : "", err);
            rc = 1;
        }
        models[p] = &poses[p].model;
    }
    free(obj);
    free(mtl);
    if (rc) { for (int32_t p = 0; p < nposes; ++p) bn_model_free(&poses[p].model); return rc; }
    opt.scale_q16 = scale > 0 ? scale : bn_bake_auto_scale(models, nposes, opt.size);

    bn_paldata *pd = (bn_paldata *)malloc(sizeof *pd);
    static bn_tile tiles[BN_TILES_MAX];
    if (!pd) return 1;
    bn_pal_make_base(pd);
    char nm[128];
    if (name) snprintf(nm, sizeof nm, "%s", name);
    else base_name(obj_path, nm, sizeof nm);
    int32_t at = (int32_t)first;
    for (int32_t p = 0; p < nposes && !rc; ++p) {
        bn_bake_opts o = opt;
        if (poses[p].views) o.views = poses[p].views;
        if (at + o.views > BN_TILES_MAX) { fprintf(stderr, "tile numbers run past %d\n", BN_TILES_MAX - 1); rc = 1; break; }
        if (bn_bake(&poses[p].model, &o, &pd->pal, &tiles[at], err, sizeof err) != 0) {
            fprintf(stderr, "%s: %s\n", poses[p].object ? poses[p].object : obj_path, err);
            rc = 1;
            break;
        }
        printf("%-12s tiles %d..%d  %dx%d  %s\n", poses[p].object ? poses[p].object : nm, (int)at, (int)(at + o.views - 1),
               1 << tiles[at].wlog, 1 << tiles[at].hlog, o.views == 5 ? "ROT5" : o.views == 8 ? "ROT8" : "one view");
        at += o.views;
    }
    const int32_t count = at - (int32_t)first;
    if (!rc) {
        const int64_t s100 = (opt.scale_q16 * 100 + 32768) >> 16;
        printf("scale %lld.%02lld model units per pixel (pass --scale to bake more poses at the same size)\n",
               (long long)(s100 / 100), (long long)(s100 % 100));
    }
    if (!rc && pack_path) {
        bn_wbuf b;
        bn_wbuf_init(&b);
        if (bn_tilepack_write(&tiles[first], (int32_t)first, count, &b) != 0 || b.failed ||
            bn_file_write(pack_path, b.data, b.size) != 0) { fprintf(stderr, "%s: cannot write\n", pack_path); rc = 1; }
        else printf("%s: %d tiles, %u bytes\n", pack_path, (int)count, (unsigned)b.size);
        bn_wbuf_free(&b);
    }
    if (!rc && tga_dir) {
        bn_wbuf man;
        bn_wbuf_init(&man);
        bn_wbuf_str(&man, "# spritebake: tile file [flags] — after manual touch-up: tilepack build out.bntiles this.tiles\n");
        for (int32_t i = (int32_t)first; i < at && !rc; ++i) {
            const bn_tile *t = &tiles[i];
            const int32_t w = 1 << t->wlog, h = 1 << t->hlog;
            uint8_t *idx = (uint8_t *)malloc((size_t)w * (size_t)h);
            if (!idx) { rc = 1; break; }
            bn_tile_to_indices(t, idx);
            bn_wbuf b;
            bn_wbuf_init(&b);
            bn_tga_write_indexed(&b, idx, w, h, &pd->pal);
            char file[1024], line[256];
            snprintf(file, sizeof file, "%s/%s_%04d.tga", tga_dir, nm, (int)i);
            if (b.failed || bn_file_write(file, b.data, b.size) != 0) { fprintf(stderr, "%s: cannot write\n", file); rc = 1; }
            bn_wbuf_free(&b);
            free(idx);
            snprintf(line, sizeof line, "%d %s_%04d.tga%s\n", (int)i, nm, (int)i,
                     (t->flags & BN_TILE_ROT5) ? " rot5" : (t->flags & BN_TILE_ROT8) ? " rot8" : "");
            bn_wbuf_str(&man, line);
        }
        char file[1024];
        snprintf(file, sizeof file, "%s/%s.tiles", tga_dir, nm);
        if (!rc && (man.failed || bn_file_write(file, man.data, man.size) != 0)) { fprintf(stderr, "%s: cannot write\n", file); rc = 1; }
        else if (!rc) printf("%s: manifest for tilepack\n", file);
        bn_wbuf_free(&man);
    }
    for (int32_t i = 0; i < BN_TILES_MAX; ++i) free(tiles[i].data);
    for (int32_t p = 0; p < nposes; ++p) bn_model_free(&poses[p].model);
    free(pd);
    return rc;
}
