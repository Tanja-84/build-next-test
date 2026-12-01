/*
 * sw8_vox.c — воксельные модели (M9.6, ADR-0014): модель, набор, затенение углов, файлы KVX и
 * MagicaVoxel .vox. Форматы — по опубликованным описаниям (slab6.txt, BUILD-REFERENCE §4.7;
 * описание .vox от автора MagicaVoxel), код свой (ADR-0001).
 */
#include "sw8_vox.h"
#include "sw8_pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- модель ---- */

int bn_voxmodel_init(bn_voxmodel *m, int32_t sx, int32_t sy, int32_t sz)
{
    memset(m, 0, sizeof *m);
    if (sx < 1 || sy < 1 || sz < 1 || sx > BN_VOX_MAXDIM || sy > BN_VOX_MAXDIM || sz > BN_VOX_MAXDIM) return -1;
    const size_t n = (size_t)sx * (size_t)sy * (size_t)sz;
    m->data = (uint8_t *)malloc(n);
    if (!m->data) return -1;
    memset(m->data, BN_VOX_EMPTY, n);
    m->sx = sx; m->sy = sy; m->sz = sz;
    m->pivx_q8 = sx * 128;
    m->pivy_q8 = sy * 128;
    return 0;
}

void bn_voxmodel_free(bn_voxmodel *m)
{
    free(m->data);
    free(m->dist);
    memset(m, 0, sizeof *m);
}

/* Расстояние Чебышёва (L∞) раздельно по осям: d(p) = min по x' max(|x − x'|, min по y' max(|y − y'|,
 * min по z' |z − z'|)) по полным вокселям, с потолком BN_VOX_DISTCAP. */
int bn_voxmodel_prepare(bn_voxmodel *m)
{
    const int32_t sx = m->sx, sy = m->sy, sz = m->sz, C = BN_VOX_DISTCAP;
    const size_t n = (size_t)sx * (size_t)sy * (size_t)sz;
    free(m->dist);
    m->dist = (uint8_t *)malloc(n);
    uint8_t *tmp = (uint8_t *)malloc(n);
    if (!m->dist || !tmp) { free(m->dist); free(tmp); m->dist = NULL; return -1; }
#define IDX(x, y, z) (((size_t)(x) * (size_t)sy + (size_t)(y)) * (size_t)sz + (size_t)(z))
    for (int32_t x = 0; x < sx; ++x)                      /* по Z */
        for (int32_t y = 0; y < sy; ++y)
            for (int32_t z = 0; z < sz; ++z) {
                int32_t best = C;
                for (int32_t k = -C + 1; k < C; ++k) {
                    const int32_t a = k < 0 ? -k : k;
                    if (a < best && z + k >= 0 && z + k < sz && m->data[IDX(x, y, z + k)] != BN_VOX_EMPTY) best = a;
                }
                m->dist[IDX(x, y, z)] = (uint8_t)best;
            }
    for (int32_t x = 0; x < sx; ++x)                      /* по Y */
        for (int32_t y = 0; y < sy; ++y)
            for (int32_t z = 0; z < sz; ++z) {
                int32_t best = C;
                for (int32_t k = -C + 1; k < C; ++k) {
                    const int32_t a = k < 0 ? -k : k;
                    if (y + k < 0 || y + k >= sy) continue;
                    const int32_t v = m->dist[IDX(x, y + k, z)], d = v > a ? v : a;
                    if (d < best) best = d;
                }
                tmp[IDX(x, y, z)] = (uint8_t)best;
            }
    for (int32_t x = 0; x < sx; ++x)                      /* по X */
        for (int32_t y = 0; y < sy; ++y)
            for (int32_t z = 0; z < sz; ++z) {
                int32_t best = C;
                for (int32_t k = -C + 1; k < C; ++k) {
                    const int32_t a = k < 0 ? -k : k;
                    if (x + k < 0 || x + k >= sx) continue;
                    const int32_t v = tmp[IDX(x + k, y, z)], d = v > a ? v : a;
                    if (d < best) best = d;
                }
                m->dist[IDX(x, y, z)] = (uint8_t)best;
            }
#undef IDX
    free(tmp);
    return 0;
}

/* шаг по оси a со знаком s */
static void axis_step(int32_t a, int32_t s, int32_t d[3])
{
    d[0] = d[1] = d[2] = 0;
    d[a] = s;
}

int bn_vox_face_open(const bn_voxmodel *m, int32_t x, int32_t y, int32_t z, int32_t face)
{
    int32_t a, s, u, v, n[3];
    bn_vox_face_axes(face, &a, &s, &u, &v);
    axis_step(a, s, n);
    return bn_vox_filled(m, x, y, z) && !bn_vox_filled(m, x + n[0], y + n[1], z + n[2]);
}

void bn_vox_face_ao(const bn_voxmodel *m, int32_t x, int32_t y, int32_t z, int32_t face, uint8_t ao[4])
{
    int32_t a, s, u, v, n[3];
    bn_vox_face_axes(face, &a, &s, &u, &v);
    axis_step(a, s, n);
    const int32_t qx = x + n[0], qy = y + n[1], qz = z + n[2];     /* слой за гранью */
    const int32_t q[3] = { qx, qy, qz }, dim[3] = { m->sx, m->sy, m->sz };
    if (q[a] >= 0 && q[a] < dim[a] && q[u] >= 1 && q[u] < dim[u] - 1 && q[v] >= 1 && q[v] < dim[v] - 1) {
        /* все 8 соседей в модели — прямая адресация (быстрый путь SW8; итог тот же) */
        const ptrdiff_t st[3] = { (ptrdiff_t)m->sy * m->sz, m->sz, 1 };
        const uint8_t *c = m->data + (size_t)((ptrdiff_t)qx * st[0] + (ptrdiff_t)qy * st[1] + qz);
        const ptrdiff_t su = st[u], sv = st[v];
        const int um = c[-su] != BN_VOX_EMPTY, up = c[su] != BN_VOX_EMPTY;
        const int vm = c[-sv] != BN_VOX_EMPTY, vp = c[sv] != BN_VOX_EMPTY;
        const int k0 = c[-su - sv] != BN_VOX_EMPTY, k1 = c[su - sv] != BN_VOX_EMPTY;
        const int k2 = c[-su + sv] != BN_VOX_EMPTY, k3 = c[su + sv] != BN_VOX_EMPTY;
        ao[0] = (uint8_t)((um && vm) ? 0 : 3 - (um + vm + k0));
        ao[1] = (uint8_t)((up && vm) ? 0 : 3 - (up + vm + k1));
        ao[2] = (uint8_t)((um && vp) ? 0 : 3 - (um + vp + k2));
        ao[3] = (uint8_t)((up && vp) ? 0 : 3 - (up + vp + k3));
        return;
    }
    for (int32_t k = 0; k < 4; ++k) {
        int32_t du[3], dv[3];
        axis_step(u, (k & 1) ? 1 : -1, du);
        axis_step(v, (k & 2) ? 1 : -1, dv);
        const int s1 = bn_vox_filled(m, qx + du[0], qy + du[1], qz + du[2]);
        const int s2 = bn_vox_filled(m, qx + dv[0], qy + dv[1], qz + dv[2]);
        const int c = bn_vox_filled(m, qx + du[0] + dv[0], qy + du[1] + dv[1], qz + du[2] + dv[2]);
        ao[k] = (uint8_t)((s1 && s2) ? 0 : 3 - (s1 + s2 + c));
    }
}

int32_t bn_vox_ao_shade(const uint8_t ao[4], int32_t u_q16, int32_t v_q16)
{
    if (u_q16 < 0) u_q16 = 0;
    if (u_q16 > 65536) u_q16 = 65536;
    if (v_q16 < 0) v_q16 = 0;
    if (v_q16 > 65536) v_q16 = 65536;
    const int64_t u = u_q16, v = v_q16, iu = 65536 - u, iv = 65536 - v;
    const int64_t sum = (int64_t)ao[0] * iu * iv + (int64_t)ao[1] * u * iv + (int64_t)ao[2] * iu * v + (int64_t)ao[3] * u * v;
    const int64_t occl = ((int64_t)3 << 32) - sum;                  /* Q32 */
    return (int32_t)((occl * BN_VOX_AO_SHADE + ((int64_t)1 << 31)) >> 32);
}

/* ---- набор ---- */

void bn_voxset_init(bn_voxset *vs)
{
    memset(vs, 0, sizeof *vs);
    for (int32_t i = 0; i < BN_VOX_TILES; ++i) vs->of_tile[i] = -1;
}

void bn_voxset_free(bn_voxset *vs)
{
    for (int32_t i = 0; i < vs->count; ++i) bn_voxmodel_free(&vs->models[i]);
    bn_voxset_init(vs);
}

int32_t bn_voxset_add(bn_voxset *vs, bn_voxmodel *m)
{
    if (vs->count >= BN_VOX_MAXMODELS || !m->data) return -1;
    if (!m->dist && bn_voxmodel_prepare(m)) return -1;
    vs->models[vs->count] = *m;
    memset(m, 0, sizeof *m);
    vs->gen++;
    return vs->count++;
}

int bn_voxset_bind(bn_voxset *vs, int32_t tile, int32_t model)
{
    if (tile < 0 || tile >= BN_VOX_TILES || model < -1 || model >= vs->count) return -1;
    vs->of_tile[tile] = (int16_t)model;
    vs->gen++;
    return 0;
}

/* ---- палитра файла → наша ---- */

/* Цвет файла (8 бит на канал): точное совпадение с нашим цветом (любым, кроме прозрачного) —
 * он; иначе ближайший не-fullbright (модель из чужой палитры не светится). */
static uint8_t map_color(const bn_palette *pal, int32_t r, int32_t g, int32_t b)
{
    for (int32_t i = 0; i < BN_PAL_TRANSPARENT; ++i)
        if (pal->rgb[i][0] == r && pal->rgb[i][1] == g && pal->rgb[i][2] == b) return (uint8_t)i;
    return bn_pal_nearest(pal, r, g, b, BN_PAL_FULLBRIGHT);
}

/* То же для 6-битной палитры KVX: совпадение — по старшим 6 битам наших цветов. */
static uint8_t map_color6(const bn_palette *pal, int32_t r6, int32_t g6, int32_t b6)
{
    for (int32_t i = 0; i < BN_PAL_TRANSPARENT; ++i)
        if ((pal->rgb[i][0] >> 2) == r6 && (pal->rgb[i][1] >> 2) == g6 && (pal->rgb[i][2] >> 2) == b6) return (uint8_t)i;
    return bn_pal_nearest(pal, (r6 << 2) | (r6 >> 4), (g6 << 2) | (g6 >> 4), (b6 << 2) | (b6 >> 4), BN_PAL_FULLBRIGHT);
}

static int fail(char *err, size_t errlen, const char *what)
{
    if (err && errlen) snprintf(err, errlen, "%s", what);
    return -1;
}

/* ---- KVX ---- */

int bn_vox_read_kvx(const void *data, size_t size, const bn_palette *pal, bn_voxmodel *out, char *err, size_t errlen)
{
    const uint8_t *p = (const uint8_t *)data;
    memset(out, 0, sizeof *out);
    if (size < 28 + 768) return fail(err, errlen, "KVX: файл слишком мал");
    bn_rbuf b;
    bn_rbuf_init(&b, data, size);
    const uint32_t numbytes = bn_rbuf_u32(&b);
    const int32_t xs = bn_rbuf_i32(&b), ys = bn_rbuf_i32(&b), zs = bn_rbuf_i32(&b);
    const int32_t xp = bn_rbuf_i32(&b), yp = bn_rbuf_i32(&b);
    (void)bn_rbuf_i32(&b);                                             /* zpivot — не используется */
    if (xs < 1 || ys < 1 || zs < 1 || xs > BN_VOX_MAXDIM || ys > BN_VOX_MAXDIM || zs > BN_VOX_MAXDIM)
        return fail(err, errlen, "KVX: размеры вне 1..128");
    const size_t base = 28;                                            /* начало таблицы xoffset */
    const size_t tables = (size_t)(xs + 1) * 4 + (size_t)xs * (size_t)(ys + 1) * 2;
    if ((size_t)numbytes < 24 + tables || 4 + (size_t)numbytes > size - 768)
        return fail(err, errlen, "KVX: неверная длина уровня");
    const size_t end = 4 + (size_t)numbytes;
    int32_t *xoff = (int32_t *)malloc((size_t)(xs + 1) * sizeof(int32_t));
    uint16_t *xyoff = (uint16_t *)malloc((size_t)xs * (size_t)(ys + 1) * sizeof(uint16_t));
    uint8_t remap[256];
    const uint8_t *fp = p + size - 768;
    for (int32_t i = 0; i < 256; ++i) {
        remap[i] = map_color6(pal, fp[3 * i] & 63, fp[3 * i + 1] & 63, fp[3 * i + 2] & 63);
    }
    int rc = -1;
    if (!xoff || !xyoff || bn_voxmodel_init(out, xs, ys, zs)) { fail(err, errlen, "KVX: нет памяти"); goto done; }
    for (int32_t x = 0; x <= xs; ++x) xoff[x] = bn_rbuf_i32(&b);
    for (int32_t i = 0; i < xs * (ys + 1); ++i) xyoff[i] = bn_rbuf_u16(&b);
    if (b.failed) { fail(err, errlen, "KVX: обрыв таблиц"); goto done; }
    for (int32_t x = 0; x < xs; ++x)
        for (int32_t y = 0; y < ys; ++y) {
            const int64_t c0 = (int64_t)base + xoff[x] + xyoff[x * (ys + 1) + y];
            const int64_t c1 = (int64_t)base + xoff[x] + xyoff[x * (ys + 1) + y + 1];
            if (c0 < (int64_t)(base + tables) || c1 < c0 || c1 > (int64_t)end) { fail(err, errlen, "KVX: столбец вне данных"); goto done; }
            size_t at = (size_t)c0;
            while (at < (size_t)c1) {
                if (at + 3 > (size_t)c1) { fail(err, errlen, "KVX: обрыв слэба"); goto done; }
                const int32_t ztop = p[at], zlen = p[at + 1];
                at += 3;
                if (ztop + zlen > zs || at + (size_t)zlen > (size_t)c1) { fail(err, errlen, "KVX: слэб вне модели"); goto done; }
                for (int32_t k = 0; k < zlen; ++k) {
                    uint8_t c = remap[p[at + (size_t)k]];
                    if (c == BN_VOX_EMPTY) c = 0;
                    bn_vox_set(out, x, y, zs - 1 - (ztop + k), c);
                }
                at += (size_t)zlen;
            }
        }
    out->pivx_q8 = xp;
    out->pivy_q8 = yp;
    rc = 0;
done:
    free(xoff);
    free(xyoff);
    if (rc) bn_voxmodel_free(out);
    return rc;
}

int bn_vox_write_kvx(const bn_voxmodel *m, const bn_palette *pal, bn_wbuf *out)
{
    const int32_t xs = m->sx, ys = m->sy, zs = m->sz;
    bn_wbuf slabs;
    bn_wbuf_init(&slabs);
    uint32_t *xoff = (uint32_t *)malloc((size_t)(xs + 1) * sizeof(uint32_t));
    uint16_t *xyoff = (uint16_t *)malloc((size_t)xs * (size_t)(ys + 1) * sizeof(uint16_t));
    if (!xoff || !xyoff) { free(xoff); free(xyoff); return -1; }
    const uint32_t tables = (uint32_t)((xs + 1) * 4 + xs * (ys + 1) * 2);
    int rc = 0;
    for (int32_t x = 0; x < xs; ++x) {
        const size_t col0 = slabs.size;
        xoff[x] = tables + (uint32_t)col0;
        for (int32_t y = 0; y < ys; ++y) {
            const size_t rel = slabs.size - col0;
            if (rel > 0xffff) rc = -1;
            xyoff[x * (ys + 1) + y] = (uint16_t)rel;
            int32_t zf = 0;                                            /* z файла: 0 — верх */
            while (zf < zs) {
                if (!bn_vox_filled(m, x, y, zs - 1 - zf)) { ++zf; continue; }
                int32_t len = 0;
                while (zf + len < zs && len < 255 && bn_vox_filled(m, x, y, zs - 1 - (zf + len))) ++len;
                bn_wbuf_u8(&slabs, (uint8_t)zf);
                bn_wbuf_u8(&slabs, (uint8_t)len);
                bn_wbuf_u8(&slabs, 0x3f);
                for (int32_t k = 0; k < len; ++k) bn_wbuf_u8(&slabs, bn_vox_get(m, x, y, zs - 1 - (zf + k)));
                zf += len;
            }
        }
        const size_t rel = slabs.size - col0;
        if (rel > 0xffff) rc = -1;
        xyoff[x * (ys + 1) + ys] = (uint16_t)rel;
    }
    xoff[xs] = tables + (uint32_t)slabs.size;
    bn_wbuf_u32(out, 24 + tables + (uint32_t)slabs.size);
    bn_wbuf_i32(out, xs); bn_wbuf_i32(out, ys); bn_wbuf_i32(out, zs);
    bn_wbuf_i32(out, m->pivx_q8); bn_wbuf_i32(out, m->pivy_q8); bn_wbuf_i32(out, zs * 256);
    for (int32_t x = 0; x <= xs; ++x) bn_wbuf_u32(out, xoff[x]);
    for (int32_t i = 0; i < xs * (ys + 1); ++i) bn_wbuf_u16(out, xyoff[i]);
    bn_wbuf_bytes(out, slabs.data, slabs.size);
    for (int32_t i = 0; i < 256; ++i)
        for (int32_t c = 0; c < 3; ++c) bn_wbuf_u8(out, (uint8_t)(pal->rgb[i][c] >> 2));
    bn_wbuf_free(&slabs);
    free(xoff);
    free(xyoff);
    return rc;
}

/* ---- MagicaVoxel .vox ---- */

static uint32_t rd_u32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

int bn_vox_read_magica(const void *data, size_t size, const bn_palette *pal, bn_voxmodel *out, char *err, size_t errlen)
{
    const uint8_t *p = (const uint8_t *)data;
    memset(out, 0, sizeof *out);
    if (size < 8 || memcmp(p, "VOX ", 4) != 0) return fail(err, errlen, ".vox: нет сигнатуры VOX");
    int32_t sx = 0, sy = 0, sz = 0;
    const uint8_t *xyzi = NULL, *rgba = NULL;
    uint32_t nvox = 0;
    /* обход чанков подряд: MAIN — без содержимого, его дети идут следом */
    size_t at = 8;
    while (at + 12 <= size) {
        const uint8_t *id = p + at;
        const uint32_t n = rd_u32(p + at + 4), kids = rd_u32(p + at + 8);
        const size_t body = at + 12;
        if (n > size - body) return fail(err, errlen, ".vox: обрыв чанка");
        if (!memcmp(id, "SIZE", 4) && !sx) {
            if (n < 12) return fail(err, errlen, ".vox: короткий SIZE");
            sx = (int32_t)rd_u32(p + body); sy = (int32_t)rd_u32(p + body + 4); sz = (int32_t)rd_u32(p + body + 8);
        } else if (!memcmp(id, "XYZI", 4) && !xyzi) {
            if (n < 4) return fail(err, errlen, ".vox: короткий XYZI");
            nvox = rd_u32(p + body);
            if ((uint64_t)nvox * 4 > n - 4) return fail(err, errlen, ".vox: обрыв XYZI");
            xyzi = p + body + 4;
        } else if (!memcmp(id, "RGBA", 4) && !rgba) {
            if (n < 1024) return fail(err, errlen, ".vox: короткий RGBA");
            rgba = p + body;
        }
        at = !memcmp(id, "MAIN", 4) ? body + n : body + n + kids;
    }
    if (!sx || !xyzi) return fail(err, errlen, ".vox: нет модели (SIZE, XYZI)");
    if (!rgba) return fail(err, errlen, ".vox: нет палитры RGBA (палитра по умолчанию не поддерживается)");
    if (sx < 1 || sy < 1 || sz < 1 || sx > BN_VOX_MAXDIM || sy > BN_VOX_MAXDIM || sz > BN_VOX_MAXDIM)
        return fail(err, errlen, ".vox: размеры вне 1..128");
    uint8_t remap[256];
    remap[0] = 0;
    for (int32_t c = 1; c < 256; ++c)
        remap[c] = map_color(pal, rgba[4 * (c - 1)], rgba[4 * (c - 1) + 1], rgba[4 * (c - 1) + 2]);
    if (bn_voxmodel_init(out, sx, sy, sz)) return fail(err, errlen, ".vox: нет памяти");
    for (uint32_t i = 0; i < nvox; ++i) {
        const uint8_t *v = xyzi + 4 * (size_t)i;
        if (v[3] == 0) continue;
        uint8_t c = remap[v[3]];
        if (c == BN_VOX_EMPTY) c = 0;
        bn_vox_set(out, v[0], v[1], v[2], c);
    }
    return 0;
}

int bn_vox_write_magica(const bn_voxmodel *m, const bn_palette *pal, bn_wbuf *out)
{
    uint32_t nvox = 0;
    for (int32_t x = 0; x < m->sx; ++x)
        for (int32_t y = 0; y < m->sy; ++y)
            for (int32_t z = 0; z < m->sz; ++z) nvox += bn_vox_filled(m, x, y, z) ? 1u : 0u;
    const uint32_t size_chunk = 12 + 12, xyzi_chunk = 12 + 4 + 4 * nvox, rgba_chunk = 12 + 1024;
    bn_wbuf_bytes(out, "VOX ", 4);
    bn_wbuf_u32(out, 150);
    bn_wbuf_bytes(out, "MAIN", 4);
    bn_wbuf_u32(out, 0);
    bn_wbuf_u32(out, size_chunk + xyzi_chunk + rgba_chunk);
    bn_wbuf_bytes(out, "SIZE", 4);
    bn_wbuf_u32(out, 12); bn_wbuf_u32(out, 0);
    bn_wbuf_i32(out, m->sx); bn_wbuf_i32(out, m->sy); bn_wbuf_i32(out, m->sz);
    bn_wbuf_bytes(out, "XYZI", 4);
    bn_wbuf_u32(out, 4 + 4 * nvox); bn_wbuf_u32(out, 0);
    bn_wbuf_u32(out, nvox);
    for (int32_t x = 0; x < m->sx; ++x)
        for (int32_t y = 0; y < m->sy; ++y)
            for (int32_t z = 0; z < m->sz; ++z) {
                const uint8_t c = bn_vox_get(m, x, y, z);
                if (c == BN_VOX_EMPTY) continue;
                bn_wbuf_u8(out, (uint8_t)x); bn_wbuf_u8(out, (uint8_t)y); bn_wbuf_u8(out, (uint8_t)z);
                bn_wbuf_u8(out, (uint8_t)(c + 1));                       /* индекс .vox = наш + 1 */
            }
    bn_wbuf_bytes(out, "RGBA", 4);
    bn_wbuf_u32(out, 1024); bn_wbuf_u32(out, 0);
    for (int32_t j = 0; j < 256; ++j) {                                /* запись j — индекс .vox j + 1 */
        const int ok = j < BN_VOX_EMPTY;
        bn_wbuf_u8(out, ok ? pal->rgb[j][0] : 0); bn_wbuf_u8(out, ok ? pal->rgb[j][1] : 0);
        bn_wbuf_u8(out, ok ? pal->rgb[j][2] : 0); bn_wbuf_u8(out, 255);
    }
    return 0;
}

int bn_vox_read(const void *data, size_t size, const bn_palette *pal, bn_voxmodel *out, char *err, size_t errlen)
{
    if (size >= 4 && !memcmp(data, "VOX ", 4)) return bn_vox_read_magica(data, size, pal, out, err, errlen);
    return bn_vox_read_kvx(data, size, pal, out, err, errlen);
}
