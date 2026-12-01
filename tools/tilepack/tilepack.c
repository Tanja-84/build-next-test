/*
 * tilepack — пакеты тайлов BNTILES из картинок TGA (M6, docs/formats/BNTILES.md).
 *
 *   tilepack build <out.bntiles> <manifest.tiles>   собрать пакет по манифесту
 *   tilepack list <pack.bntiles>                    что внутри
 *   tilepack unpack <pack.bntiles> <dir>            тайлы → TGA в палитре + манифест (для доводки)
 *   tilepack quantize <in.tga> <out.tga> [fullbright]   картинку → в палитру Build-Next
 *
 * Манифест — текст, строка на тайл (пути — от каталога манифеста, # — комментарий):
 *   <номер> <файл.tga> [sprite] [rot5|rot8] [mirror] [fullbright] [xoff=N] [yoff=N]
 *     sprite     — дополнить прозрачным до степени двойки (низ и середина на месте);
 *                  без него стороны текстуры обязаны быть степенями двойки
 *     rot5/rot8  — тайл и следующие 4/7 — кадры «8 направлений»
 *     fullbright — разрешить светящиеся цвета 240..254 при переводе в палитру
 * Картинки с палитрой Build-Next (как пишет unpack и spritebake) берутся как есть,
 * остальные переводятся в палитру (ближайший цвет; альфа < 128 и пурпур — прозрачный).
 */
#include "../content/bn_content.h"
#include "render/sw8/sw8_pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bn_paldata *g_pd;

static int usage(void)
{
    fprintf(stderr,
            "usage:\n"
            "  tilepack build <out.bntiles> <manifest.tiles>\n"
            "  tilepack list <pack.bntiles>\n"
            "  tilepack unpack <pack.bntiles> <existing-dir>\n"
            "  tilepack quantize <in.tga> <out.tga> [fullbright]\n");
    return 2;
}

static int load_tga(const char *path, bn_image *img)
{
    size_t size = 0;
    uint8_t *d = bn_file_read(path, &size);
    if (!d) { fprintf(stderr, "%s: cannot read\n", path); return -1; }
    char err[256];
    const int rc = bn_tga_read(img, d, size, err, sizeof err);
    free(d);
    if (rc) fprintf(stderr, "%s: %s\n", path, err);
    return rc;
}

static int write_buf(const char *path, const bn_wbuf *b)
{
    if (b->failed || bn_file_write(path, b->data, b->size) != 0) { fprintf(stderr, "%s: cannot write\n", path); return -1; }
    return 0;
}

static int cmd_build(const char *out, const char *manifest)
{
    size_t size = 0;
    char *text = (char *)bn_file_read(manifest, &size);
    if (!text) { fprintf(stderr, "%s: cannot read\n", manifest); return 1; }
    char dir[512];
    bn_path_dir(manifest, dir, sizeof dir);
    static bn_tile tiles[BN_TILES_MAX];
    int32_t lo = BN_TILES_MAX, hi = -1, ntiles = 0, line = 0, rc = 0;
    for (char *p = text; *p && !rc;) {
        char *e = strchr(p, '\n');
        if (e) *e = '\0';
        ++line;
        char *hash = strchr(p, '#');
        if (hash) *hash = '\0';
        char *tok[16];
        int32_t nt = 0;
        for (char *t = strtok(p, " \t\r"); t && nt < 16; t = strtok(NULL, " \t\r")) tok[nt++] = t;
        p = e ? e + 1 : p + strlen(p);
        if (nt == 0) continue;
        if (nt < 2) { fprintf(stderr, "%s:%d: expected '<number> <file.tga> [flags]'\n", manifest, (int)line); rc = 1; break; }
        char *endp;
        const long pic = strtol(tok[0], &endp, 10);
        if (*endp || pic < 0 || pic >= BN_TILES_MAX) { fprintf(stderr, "%s:%d: bad tile number '%s'\n", manifest, (int)line, tok[0]); rc = 1; break; }
        if (tiles[pic].data) { fprintf(stderr, "%s:%d: tile %ld is listed twice\n", manifest, (int)line, pic); rc = 1; break; }
        int sprite = 0, limit = BN_PAL_FULLBRIGHT;
        uint16_t flags = 0;
        long xoff = 0, yoff = 0;
        for (int32_t k = 2; k < nt && !rc; ++k) {
            if (strcmp(tok[k], "sprite") == 0) sprite = 1;
            else if (strcmp(tok[k], "rot5") == 0) flags |= BN_TILE_ROT5;
            else if (strcmp(tok[k], "rot8") == 0) flags |= BN_TILE_ROT8;
            else if (strcmp(tok[k], "mirror") == 0) flags |= BN_TILE_MIRROR;
            else if (strcmp(tok[k], "fullbright") == 0) limit = BN_PAL_TRANSPARENT;
            else if (strncmp(tok[k], "xoff=", 5) == 0) xoff = strtol(tok[k] + 5, NULL, 10);
            else if (strncmp(tok[k], "yoff=", 5) == 0) yoff = strtol(tok[k] + 5, NULL, 10);
            else { fprintf(stderr, "%s:%d: unknown flag '%s'\n", manifest, (int)line, tok[k]); rc = 1; }
        }
        if (rc) break;
        if (xoff < -128 || xoff > 127 || yoff < -128 || yoff > 127) { fprintf(stderr, "%s:%d: offsets are -128..127\n", manifest, (int)line); rc = 1; break; }
        char path[1024];
        snprintf(path, sizeof path, "%s%s", dir, tok[1]);
        bn_image img;
        if (load_tga(path, &img) != 0) { rc = 1; break; }
        uint8_t *idx = (uint8_t *)malloc((size_t)img.w * (size_t)img.h);
        char err[256];
        if (!idx) { bn_image_free(&img); rc = 1; break; }
        bn_image_to_indices(&img, &g_pd->pal, limit, idx);
        if (bn_tile_from_indices(&tiles[pic], idx, img.w, img.h, sprite, err, sizeof err) != 0) {
            fprintf(stderr, "%s:%d: %s: %s\n", manifest, (int)line, tok[1], err);
            rc = 1;
        }
        free(idx);
        bn_image_free(&img);
        if (rc) break;
        tiles[pic].flags |= flags;
        tiles[pic].xoff = (int8_t)xoff;
        tiles[pic].yoff = (int8_t)yoff;
        if (pic < lo) lo = (int32_t)pic;
        if (pic > hi) hi = (int32_t)pic;
        ++ntiles;
    }
    free(text);
    if (!rc && ntiles == 0) { fprintf(stderr, "%s: no tiles\n", manifest); rc = 1; }
    if (!rc) {
        bn_wbuf b;
        bn_wbuf_init(&b);
        if (bn_tilepack_write(&tiles[lo], lo, hi - lo + 1, &b) != 0) { fprintf(stderr, "cannot encode the pack\n"); rc = 1; }
        /* проверка: пакет читается движком (кадры поворота на месте и т. п.) */
        static bn_tileset check;
        char err[256];
        if (!rc && bn_tileset_load_pack(&check, b.data, b.size, err, sizeof err) != 0) { fprintf(stderr, "pack check: %s\n", err); rc = 1; }
        if (!rc && write_buf(out, &b) != 0) rc = 1;
        if (!rc) printf("%s: %d tiles, numbers %d..%d, %u bytes\n", out, (int)ntiles, (int)lo, (int)hi, (unsigned)b.size);
        bn_tileset_free(&check);
        bn_wbuf_free(&b);
    }
    for (int32_t i = 0; i < BN_TILES_MAX; ++i) free(tiles[i].data);
    return rc;
}

/* Загрузить пакет в пустой набор; first и count — из заголовка. */
static int load_pack(const char *path, bn_tileset *ts, int32_t *first, int32_t *count)
{
    size_t size = 0;
    uint8_t *d = bn_file_read(path, &size);
    if (!d) { fprintf(stderr, "%s: cannot read\n", path); return -1; }
    char err[256];
    memset(ts, 0, sizeof *ts);
    int rc = bn_tileset_load_pack(ts, d, size, err, sizeof err);
    if (rc) fprintf(stderr, "%s: %s\n", path, err);
    else {
        *first = (int32_t)(d[12] | d[13] << 8 | d[14] << 16 | (uint32_t)d[15] << 24);
        *count = (int32_t)(d[16] | d[17] << 8 | d[18] << 16 | (uint32_t)d[19] << 24);
    }
    free(d);
    return rc;
}

static void flag_names(uint16_t f, char *out, size_t cap)
{
    snprintf(out, cap, "%s%s%s%s", f & BN_TILE_ROT5 ? " rot5" : "", f & BN_TILE_ROT8 ? " rot8" : "",
             f & BN_TILE_MIRROR ? " mirror" : "", f & BN_TILE_MASKED ? " masked" : "");
}

static int cmd_list(const char *path)
{
    static bn_tileset ts;
    int32_t first, count;
    if (load_pack(path, &ts, &first, &count) != 0) return 1;
    printf("%s: tiles %d..%d\n", path, (int)first, (int)(first + count - 1));
    for (int32_t i = first; i < first + count; ++i) {
        const bn_tile *t = &ts.tiles[i];
        if (!t->data) continue;
        char fl[64];
        flag_names(t->flags, fl, sizeof fl);
        printf("  %4d  %4dx%-4d xoff %d yoff %d%s\n", (int)i, 1 << t->wlog, 1 << t->hlog, t->xoff, t->yoff, fl);
    }
    bn_tileset_free(&ts);
    return 0;
}

static int cmd_unpack(const char *path, const char *dir)
{
    static bn_tileset ts;
    int32_t first, count;
    if (load_pack(path, &ts, &first, &count) != 0) return 1;
    bn_wbuf man;
    bn_wbuf_init(&man);
    bn_wbuf_str(&man, "# tilepack unpack — tile file [flags]\n");
    int rc = 0;
    for (int32_t i = first; i < first + count && !rc; ++i) {
        const bn_tile *t = &ts.tiles[i];
        if (!t->data) continue;
        const int32_t w = 1 << t->wlog, h = 1 << t->hlog;
        uint8_t *idx = (uint8_t *)malloc((size_t)w * (size_t)h);
        if (!idx) { rc = 1; break; }
        bn_tile_to_indices(t, idx);
        bn_wbuf b;
        bn_wbuf_init(&b);
        bn_tga_write_indexed(&b, idx, w, h, &g_pd->pal);
        char name[64], file[1024], line[256], fl[64];
        snprintf(name, sizeof name, "tile%04d.tga", (int)i);
        snprintf(file, sizeof file, "%s/%s", dir, name);
        if (write_buf(file, &b) != 0) rc = 1;
        bn_wbuf_free(&b);
        free(idx);
        flag_names((uint16_t)(t->flags & ~BN_TILE_MASKED), fl, sizeof fl);
        snprintf(line, sizeof line, "%d %s%s xoff=%d yoff=%d\n", (int)i, name, fl, t->xoff, t->yoff);
        bn_wbuf_str(&man, line);
    }
    char file[1024];
    snprintf(file, sizeof file, "%s/manifest.tiles", dir);
    if (!rc && write_buf(file, &man) != 0) rc = 1;
    if (!rc) printf("%s: unpacked into %s (manifest.tiles)\n", path, dir);
    bn_wbuf_free(&man);
    bn_tileset_free(&ts);
    return rc;
}

static int cmd_quantize(const char *in, const char *out, int fullbright)
{
    bn_image img;
    if (load_tga(in, &img) != 0) return 1;
    uint8_t *idx = (uint8_t *)malloc((size_t)img.w * (size_t)img.h);
    int rc = !idx;
    if (idx) {
        bn_image_to_indices(&img, &g_pd->pal, fullbright ? BN_PAL_TRANSPARENT : BN_PAL_FULLBRIGHT, idx);
        bn_wbuf b;
        bn_wbuf_init(&b);
        bn_tga_write_indexed(&b, idx, img.w, img.h, &g_pd->pal);
        rc = write_buf(out, &b) != 0;
        bn_wbuf_free(&b);
    }
    free(idx);
    bn_image_free(&img);
    return rc;
}

int main(int argc, char **argv)
{
    if (argc < 3) return usage();
    g_pd = (bn_paldata *)malloc(sizeof *g_pd);
    if (!g_pd) return 1;
    bn_pal_make_base(g_pd);
    int rc;
    if (strcmp(argv[1], "build") == 0 && argc == 4) rc = cmd_build(argv[2], argv[3]);
    else if (strcmp(argv[1], "list") == 0 && argc == 3) rc = cmd_list(argv[2]);
    else if (strcmp(argv[1], "unpack") == 0 && argc == 4) rc = cmd_unpack(argv[2], argv[3]);
    else if (strcmp(argv[1], "quantize") == 0 && (argc == 4 || argc == 5)) rc = cmd_quantize(argv[2], argv[3], argc == 5 && strcmp(argv[4], "fullbright") == 0);
    else rc = usage();
    free(g_pd);
    return rc;
}
