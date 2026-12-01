/*
 * test_content.c — конвейер контента M6: пакеты тайлов BNTILES (запись, загрузка поверх
 * набора, ошибки «всё или ничего»), кадры ROT8, картинки TGA и перевод в палитру, числа
 * OBJ/MTL без float, запекание модели в кадры спрайта. Эталон BN_BAKE_FNV одинаков на
 * native и wasm — запечённые спрайты не зависят от платформы.
 */
#include "bn_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bn_content.h"
#include "core/bn_hash.h"
#include "render/sw8/sw8_pal.h"
#include "render/sw8/sw8_tiles.h"

/* Эталон: меняется только намеренно (запись в DEVLOG). */
#define BN_BAKE_FNV UINT64_C(0x7b2724a2fe56c5b8)

static bn_paldata *g_pd;
static bn_tileset g_ts;

/* ---- пакеты ---- */

static uint8_t g_pix[16][512];

static void make_tiles(bn_tile *t, int32_t n, int32_t wlog, int32_t hlog, uint32_t seed)
{
    for (int32_t i = 0; i < n; ++i) {
        memset(&t[i], 0, sizeof t[i]);
        t[i].wlog = (uint8_t)wlog;
        t[i].hlog = (uint8_t)hlog;
        t[i].data = g_pix[i];
        for (int32_t k = 0; k < (1 << (wlog + hlog)); ++k) g_pix[i][k] = (uint8_t)((k * 7 + i * 13 + seed) % 251);
    }
}

static int load(const bn_wbuf *b, char *err)
{
    return bn_tileset_load_pack(&g_ts, b->data, b->size, err, 256);
}

static void test_pack(void)
{
    char err[256] = "";
    BN_CHECK(bn_tileset_make_test(&g_ts) == 0);
    const int32_t base = g_ts.count;
    BN_CHECK_EQ_I64(base, BN_PIC_COUNT);

    /* 200..207 — блок ROT8, 208 — нет в пакете, 209 — маленький тайл */
    bn_tile t[10];
    make_tiles(t, 10, 3, 5, 1);
    t[0].flags = BN_TILE_ROT8 | BN_TILE_MASKED;
    t[0].xoff = -3;
    t[0].yoff = 5;
    t[8].data = NULL;
    t[9].wlog = 2; t[9].hlog = 2;
    bn_wbuf b;
    bn_wbuf_init(&b);
    BN_CHECK(bn_tilepack_write(t, 200, 10, &b) == 0);
    BN_CHECK(load(&b, err) == 0);
    if (err[0]) printf("  %s\n", err);
    BN_CHECK_EQ_I64(g_ts.count, 210);
    BN_CHECK(memcmp(g_ts.tiles[203].data, g_pix[3], 256) == 0);
    BN_CHECK_EQ_I64(g_ts.tiles[200].flags, BN_TILE_ROT8 | BN_TILE_MASKED);
    BN_CHECK_EQ_I64(g_ts.tiles[200].xoff, -3);
    BN_CHECK_EQ_I64(g_ts.tiles[200].yoff, 5);
    BN_CHECK_EQ_I64(g_ts.tiles[209].wlog, 2);
    /* пропуски — «нет арта» (буква F) */
    BN_CHECK(g_ts.tiles[150].data == g_ts.tiles[BN_PIC_TEST_F].data);
    BN_CHECK(g_ts.tiles[208].data == g_ts.tiles[BN_PIC_TEST_F].data);
    BN_CHECK(g_ts.tiles[BN_PIC_COUNT].data == g_ts.tiles[BN_PIC_TEST_F].data);

    /* замена своего тайла: коврик */
    bn_wbuf_free(&b);
    bn_wbuf_init(&b);
    make_tiles(t, 1, 4, 4, 9);
    BN_CHECK(bn_tilepack_write(t, BN_PIC_RUG, 1, &b) == 0);
    BN_CHECK(load(&b, err) == 0);
    BN_CHECK(g_ts.tiles[BN_PIC_RUG].data[17] == g_pix[0][17] && g_ts.tiles[BN_PIC_RUG].wlog == 4);
    BN_CHECK_EQ_I64(g_ts.count, 210);

    /* ошибки: набор не меняется */
    const bn_tile keep = g_ts.tiles[BN_PIC_RUG];
    uint8_t *bad = (uint8_t *)malloc(b.size);
    memcpy(bad, b.data, b.size);
    bad[3] = 'X';
    BN_CHECK(bn_tileset_load_pack(&g_ts, bad, b.size, err, sizeof err) != 0 && strstr(err, "not a BNTILES"));
    memcpy(bad, b.data, b.size);
    bad[40] ^= 1;
    BN_CHECK(bn_tileset_load_pack(&g_ts, bad, b.size, err, sizeof err) != 0 && strstr(err, "checksum"));
    BN_CHECK(bn_tileset_load_pack(&g_ts, b.data, b.size - 3, err, sizeof err) != 0);
    free(bad);
    bn_wbuf_free(&b);
    bn_wbuf_init(&b);
    make_tiles(t, 3, 2, 2, 4);
    t[1].flags = BN_TILE_ROT5;                                 /* кадры поворота за концом набора */
    BN_CHECK(bn_tilepack_write(t, 4093, 3, &b) == 0);
    BN_CHECK(load(&b, err) != 0 && strstr(err, "rotation frames"));
    bn_wbuf_free(&b);
    bn_wbuf_init(&b);
    BN_CHECK(bn_tilepack_write(t, 4094, 3, &b) != 0);          /* за BN_TILES_MAX — не пишется */
    BN_CHECK(g_ts.tiles[BN_PIC_RUG].data == keep.data);
    BN_CHECK_EQ_I64(g_ts.count, 210);
    BN_CHECK_EQ_I64(g_ts.npacks, 2);
    bn_wbuf_free(&b);
    bn_tileset_free(&g_ts);
}

static void test_rot8(void)
{
    for (uint32_t k = 0; k < 8; ++k) {
        const bn_angle ang = 0x12345678u, view = ang + (k << 29) + 0x0F000000u;   /* почти середина сектора */
        BN_CHECK_EQ_I64(bn_tile_rot_frame8(view, ang), k);
        int fl;
        const int32_t k5 = bn_tile_rot_frame(view, ang, &fl);
        BN_CHECK_EQ_I64(k5, k > 4 ? 8 - k : k);                /* ROT5 — отражение тех же ракурсов */
    }
}

/* ---- TGA ---- */

static void test_tga(void)
{
    char err[256] = "";
    const bn_palette *pal = &g_pd->pal;
    /* с палитрой Build-Next: туда и обратно как есть */
    uint8_t idx[6 * 4], back[6 * 4];
    for (int32_t i = 0; i < 24; ++i) idx[i] = (uint8_t)(i * 11 % 256);
    idx[5] = BN_PAL_TRANSPARENT;
    bn_wbuf b;
    bn_wbuf_init(&b);
    bn_tga_write_indexed(&b, idx, 6, 4, pal);
    bn_image img;
    BN_CHECK(bn_tga_read(&img, b.data, b.size, err, sizeof err) == 0);
    BN_CHECK(img.w == 6 && img.h == 4 && img.index != NULL);
    bn_image_to_indices(&img, pal, BN_PAL_FULLBRIGHT, back);
    BN_CHECK(memcmp(idx, back, sizeof idx) == 0);
    BN_CHECK(img.rgba[5 * 4] == 255 && img.rgba[5 * 4 + 1] == 0);   /* прозрачный — пурпур */
    bn_image_free(&img);
    bn_wbuf_free(&b);

    /* полноцветная 32 бита, снизу вверх, RLE (тип 10): альфа и пурпур — прозрачные */
    static const uint8_t hdr[18] = { 0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 2, 0, 32, 8 };
    bn_wbuf_init(&b);
    bn_wbuf_bytes(&b, hdr, 18);
    const uint8_t *c1 = pal->rgb[bn_pal_index(BN_RAMP_GOLD, 9)];
    const uint8_t px_rle[5] = { 0x82, c1[2], c1[1], c1[0], 255 };            /* нижняя строка: 3 × золото */
    bn_wbuf_bytes(&b, px_rle, 5);
    const uint8_t px_raw[13] = { 0x02, 255, 0, 255, 255, 10, 20, 30, 0, 0, 0, 200, 255 };   /* пурпур, альфа 0, красный */
    bn_wbuf_bytes(&b, px_raw, 13);
    BN_CHECK(bn_tga_read(&img, b.data, b.size, err, sizeof err) == 0);
    if (err[0]) printf("  %s\n", err);
    uint8_t q[6];
    bn_image_to_indices(&img, pal, BN_PAL_FULLBRIGHT, q);
    BN_CHECK(q[0] == BN_PAL_TRANSPARENT && q[1] == BN_PAL_TRANSPARENT);   /* верхняя строка */
    BN_CHECK(q[2] < BN_PAL_FULLBRIGHT && pal->rgb[q[2]][0] > pal->rgb[q[2]][2]);  /* красноватый */
    for (int32_t i = 3; i < 6; ++i) BN_CHECK(memcmp(pal->rgb[q[i]], c1, 3) == 0);   /* точный цвет палитры */
    bn_image_free(&img);
    BN_CHECK(bn_tga_read(&img, b.data, b.size - 2, err, sizeof err) != 0 && strstr(err, "truncated"));
    bn_wbuf_free(&b);

    /* в тайл: текстура — только степени двойки, спрайт — дополняется (низ и середина) */
    bn_tile t;
    uint8_t five[5 * 3];
    memset(five, 7, sizeof five);
    BN_CHECK(bn_tile_from_indices(&t, five, 5, 3, 0, err, sizeof err) != 0 && strstr(err, "powers of two"));
    BN_CHECK(bn_tile_from_indices(&t, five, 5, 3, 1, err, sizeof err) == 0);
    BN_CHECK(t.wlog == 3 && t.hlog == 2 && (t.flags & BN_TILE_MASKED));
    BN_CHECK(t.data[(0 << 2) | 3] == BN_PAL_TRANSPARENT && t.data[(1 << 2) | 3] == 7 && t.data[(5 << 2) | 1] == 7);
    BN_CHECK(t.data[(1 << 2) | 0] == BN_PAL_TRANSPARENT && t.data[(6 << 2) | 3] == BN_PAL_TRANSPARENT);
    free(t.data);
}

/* ---- числа, OBJ, MTL ---- */

static int64_t q16(const char *s)
{
    int64_t v = -999;
    const char *e = s;
    return bn_parse_q16(s, &e, &v) == 0 && *e == '\0' ? v : -999;
}

static void test_numbers(void)
{
    BN_CHECK_EQ_I64(q16("1"), 65536);
    BN_CHECK_EQ_I64(q16("-0.5"), -32768);
    BN_CHECK_EQ_I64(q16(".25"), 16384);
    BN_CHECK_EQ_I64(q16("2.5E2"), 250 * 65536);
    BN_CHECK_EQ_I64(q16("1e-3"), 66);                    /* 65,536 → 66 */
    BN_CHECK_EQ_I64(q16("0.000015"), 1);                 /* 0,98 → 1 */
    BN_CHECK_EQ_I64(q16("+3.14159265358979323846264"), 205887);
    BN_CHECK_EQ_I64(q16("0.0000000000000000000000001"), 0);
    BN_CHECK_EQ_I64(q16("-0"), 0);
    BN_CHECK_EQ_I64(q16("abc"), -999);
    BN_CHECK_EQ_I64(q16("123456789012345678901"), -999);   /* больше 2^40 единиц */
    BN_CHECK_EQ_I64(bn_ramp_by_name("gold"), BN_RAMP_GOLD);
    BN_CHECK_EQ_I64(bn_ramp_by_name("Steel"), BN_RAMP_STEEL);
    BN_CHECK_EQ_I64(bn_ramp_by_name("chrome"), -1);
}

/* Коробка [x0,x1]×[y0,y1]×[z0,z1] в OBJ (8 вершин, 6 граней-четырёхугольников). */
static void box(char *out, size_t cap, int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1)
{
    size_t n = strlen(out);
    n += (size_t)snprintf(out + n, cap - n, "v %d %d %d\nv %d %d %d\nv %d %d %d\nv %d %d %d\n", x0, y0, z0, x1, y0, z0, x1, y1, z0, x0, y1, z0);
    n += (size_t)snprintf(out + n, cap - n, "v %d %d %d\nv %d %d %d\nv %d %d %d\nv %d %d %d\n", x0, y0, z1, x1, y0, z1, x1, y1, z1, x0, y1, z1);
    snprintf(out + n, cap - n, "f -8 -7 -6 -5\nf -4 -3 -2 -1\nf -8 -7 -3 -4\nf -6 -5 -1 -2\nf -8 -5 -1 -4\nf -7 -6 -2 -3\n");
}

static char g_obj[8192];
static const char k_mtl[] =
    "# материалы робота\n"
    "newmtl hull\nKd 0.45 0.47 0.52\n"
    "newmtl gun\nKd 0.95 0.75 0.15\nbn_ramp GOLD\n"
    "newmtl eye\nKd 1 0.2 0.1\nKe 1 0 0\n";

/* Несимметричный робот: корпус, голова, глаз спереди (−Z), пушка на правом боку (+X). */
static void make_robot(void)
{
    g_obj[0] = '\0';
    strcat(g_obj, "mtllib robot.mtl\no stand\nusemtl hull\n");
    box(g_obj, sizeof g_obj, -6, 0, -4, 6, 20, 4);
    box(g_obj, sizeof g_obj, -4, 20, -3, 4, 28, 3);
    strcat(g_obj, "usemtl eye\n");
    box(g_obj, sizeof g_obj, -2, 23, -4, 2, 26, -3);
    strcat(g_obj, "usemtl gun\n");
    box(g_obj, sizeof g_obj, 6, 10, -3, 10, 14, 3);    /* в глубину не шире корпуса: слева не видна */
    strcat(g_obj, "o crouch\nusemtl hull\n");
    box(g_obj, sizeof g_obj, -6, 0, -4, 6, 12, 4);
}

static void test_obj(void)
{
    char err[256] = "";
    make_robot();
    bn_model m;
    bn_model_init(&m);
    BN_CHECK(bn_obj_parse(&m, g_obj, strlen(g_obj), "stand", err, sizeof err) == 0);
    if (err[0]) printf("  %s\n", err);
    BN_CHECK_EQ_I64(m.nverts, 40);                       /* вершины — все, грани — только позы */
    BN_CHECK_EQ_I64(m.ntris, 4 * 6 * 2);
    BN_CHECK_EQ_I64(m.nmats, 3);
    BN_CHECK(bn_mtl_parse(&m, k_mtl, sizeof k_mtl - 1, err, sizeof err) == 0);
    BN_CHECK(m.mats[0].r == 115 && m.mats[0].g == 120 && m.mats[0].b == 133);
    BN_CHECK(m.mats[2].ramp == BN_RAMP_GOLD && m.mats[1].fullbright && !m.mats[0].fullbright);   /* порядок usemtl */
    BN_CHECK_EQ_I64(m.verts[1].x, 6 * 65536);
    bn_model_free(&m);
    bn_model_init(&m);
    BN_CHECK(bn_obj_parse(&m, g_obj, strlen(g_obj), "jump", err, sizeof err) != 0 && strstr(err, "not found"));
    bn_model_free(&m);
    bn_model_init(&m);
    static const char k_bad_face[] = "v 0 0 0\nv 1 0 0\nf 1 2 3\n";
    BN_CHECK(bn_obj_parse(&m, k_bad_face, strlen(k_bad_face), NULL, err, sizeof err) != 0 && strstr(err, "line 3: face refers"));
    bn_model_free(&m);
    bn_model_init(&m);
    BN_CHECK(bn_obj_parse(&m, "v 0 0 x\n", 8, NULL, err, sizeof err) != 0 && strstr(err, "bad vertex"));
    bn_model_free(&m);
    bn_model_init(&m);
    static const char k_bad_mtl[] = "newmtl a\nbn_ramp CHROME\n";
    BN_CHECK(bn_mtl_parse(&m, k_bad_mtl, strlen(k_bad_mtl), err, sizeof err) != 0 && strstr(err, "unknown palette ramp"));
    bn_model_free(&m);
}

/* ---- запекание ---- */

static int32_t count_color(const bn_tile *t, int32_t ramp, int32_t x0, int32_t x1)
{
    int32_t n = 0;
    for (int32_t u = x0; u < x1; ++u)
        for (int32_t v = 0; v < (1 << t->hlog); ++v) {
            const uint8_t c = t->data[(u << t->hlog) | v];
            n += c != BN_PAL_TRANSPARENT && c < BN_PAL_FULLBRIGHT && c / BN_PAL_RAMP_LEN == ramp && c % BN_PAL_RAMP_LEN > 0;
        }
    return n;
}

static uint64_t hash_tiles(uint64_t h, const bn_tile *t, int32_t n)
{
    for (int32_t i = 0; i < n; ++i) {
        h = bn_hash_u32(h, (uint32_t)t[i].wlog | (uint32_t)t[i].hlog << 8 | (uint32_t)t[i].flags << 16);
        h = bn_hash_bytes(h, t[i].data, (size_t)1 << (t[i].wlog + t[i].hlog));
    }
    return h;
}

static void test_bake(void)
{
    char err[256] = "";
    make_robot();
    bn_model stand, crouch;
    bn_model_init(&stand);
    bn_model_init(&crouch);
    BN_CHECK(bn_obj_parse(&stand, g_obj, strlen(g_obj), "stand", err, sizeof err) == 0);
    BN_CHECK(bn_mtl_parse(&stand, k_mtl, sizeof k_mtl - 1, err, sizeof err) == 0);
    BN_CHECK(bn_obj_parse(&crouch, g_obj, strlen(g_obj), "crouch", err, sizeof err) == 0);
    BN_CHECK(bn_mtl_parse(&crouch, k_mtl, sizeof k_mtl - 1, err, sizeof err) == 0);
    const bn_model *both[2] = { &stand, &crouch };
    bn_bake_opts o;
    bn_bake_defaults(&o);
    o.size = 32;
    o.scale_q16 = bn_bake_auto_scale(both, 2, o.size);
    BN_CHECK_EQ_I64(o.scale_q16, (28 * 65536 + 29) / 30);     /* выше всех — стоящая поза, 28 единиц */

    bn_tile r5[5], r8[8], one[1];
    BN_CHECK(bn_bake(&stand, &o, &g_pd->pal, r5, err, sizeof err) == 0);
    if (err[0]) printf("  %s\n", err);
    o.views = 8;
    BN_CHECK(bn_bake(&stand, &o, &g_pd->pal, r8, err, sizeof err) == 0);
    o.views = 1;
    BN_CHECK(bn_bake(&crouch, &o, &g_pd->pal, one, err, sizeof err) == 0);
    BN_CHECK(r5[0].flags == (BN_TILE_ROT5 | BN_TILE_MASKED) && r8[0].flags == (BN_TILE_ROT8 | BN_TILE_MASKED));
    BN_CHECK(r5[1].flags == BN_TILE_MASKED && one[0].flags == BN_TILE_MASKED);
    BN_CHECK_EQ_I64(r5[0].hlog, 5);
    const int32_t w = 1 << r5[0].wlog, h = 1 << r5[0].hlog;
    printf("bake: frames %dx%d, scale %lld/65536\n", (int)w, (int)h, (long long)o.scale_q16);
    BN_CHECK(memcmp(r5[0].data, r8[0].data, (size_t)w * (size_t)h) == 0);   /* те же ракурсы */
    BN_CHECK(memcmp(r5[3].data, r8[3].data, (size_t)w * (size_t)h) == 0);

    /* ноги на полу: нижняя строка непрозрачна в середине; голова ниже верхнего края */
    BN_CHECK(r5[0].data[((w / 2) << r5[0].hlog) | (h - 1)] != BN_PAL_TRANSPARENT);
    BN_CHECK(r5[0].data[((w / 2) << r5[0].hlog) | 0] == BN_PAL_TRANSPARENT);
    /* приседание — того же масштаба: вдвое ниже */
    int32_t top_one = h;
    for (int32_t v = 0; v < h; ++v) if (one[0].data[((w / 2) << one[0].hlog) | v] != BN_PAL_TRANSPARENT) { top_one = v; break; }
    BN_CHECK(top_one >= 17 && top_one <= 19);                 /* 12 единиц ≈ 13 пикселей + обводка */

    /* ориентация: пушка на правом боку модели. Анфас — у зрителя слева; кадр 2 (камера справа,
     * как выбирает движок при угле +90° от взгляда спрайта) — пушка видна целиком; кадр 6
     * (слева) — пушки почти нет. Глаз (fullbright) виден только спереди. */
    const int32_t gl = count_color(&r8[0], BN_RAMP_GOLD, 0, w / 2), gr = count_color(&r8[0], BN_RAMP_GOLD, w / 2, w);
    const int32_t g2 = count_color(&r8[2], BN_RAMP_GOLD, 0, w), g6 = count_color(&r8[6], BN_RAMP_GOLD, 0, w);
    int32_t eye0 = 0, eye4 = 0;
    for (int32_t k = 0; k < w * h; ++k) { eye0 += r8[0].data[k] >= BN_PAL_FULLBRIGHT && r8[0].data[k] < 255; eye4 += r8[4].data[k] >= BN_PAL_FULLBRIGHT && r8[4].data[k] < 255; }
    printf("bake: gun front L/R %d/%d, right side %d, left side %d; eye front %d, back %d\n", (int)gl, (int)gr, (int)g2, (int)g6, (int)eye0, (int)eye4);
    BN_CHECK(gl > 0 && gr == 0);
    BN_CHECK(g2 > gl && g6 == 0);
    BN_CHECK(eye0 > 0 && eye4 == 0);

    uint64_t hsh = hash_tiles(BN_HASH_INIT, r5, 5);
    hsh = hash_tiles(hsh, r8, 8);
    hsh = hash_tiles(hsh, one, 1);
    printf("bake FNV=0x%016llx\n", (unsigned long long)hsh);
    BN_CHECK_EQ_U64(hsh, BN_BAKE_FNV);

    /* запечённые кадры — пакет, который движок загружает */
    bn_tile all[14];
    memcpy(all, r5, sizeof r5);
    memcpy(all + 5, r8, sizeof r8);
    all[13] = one[0];
    bn_wbuf b;
    bn_wbuf_init(&b);
    BN_CHECK(bn_tilepack_write(all, 300, 14, &b) == 0);
    BN_CHECK(bn_tileset_make_test(&g_ts) == 0);
    BN_CHECK(bn_tileset_load_pack(&g_ts, b.data, b.size, err, sizeof err) == 0);
    BN_CHECK(g_ts.count == 314 && (g_ts.tiles[305].flags & BN_TILE_ROT8));
    bn_tileset_free(&g_ts);
    bn_wbuf_free(&b);
    for (int32_t i = 0; i < 14; ++i) free(all[i].data);
    o.views = 3;
    BN_CHECK(bn_bake(&stand, &o, &g_pd->pal, r5, err, sizeof err) != 0);
    bn_model_free(&stand);
    bn_model_free(&crouch);
}

int main(void)
{
    g_pd = (bn_paldata *)malloc(sizeof *g_pd);
    BN_CHECK(g_pd != NULL);
    if (!g_pd) BN_TEST_MAIN_END();
    bn_pal_make_base(g_pd);
    BN_RUN(test_pack);
    BN_RUN(test_rot8);
    BN_RUN(test_tga);
    BN_RUN(test_numbers);
    BN_RUN(test_obj);
    BN_RUN(test_bake);
    free(g_pd);
    BN_TEST_MAIN_END();
}
