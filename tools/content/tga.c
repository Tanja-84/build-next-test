/*
 * tga.c — картинки TGA и перевод картинок в тайлы (bn_content.h).
 *
 * TGA (Truevision, открытое описание формата): заголовок 18 байт, затем id, палитра и
 * пиксели; типы 1/9 (с палитрой), 2/10 (полноцветные), 3/11 (серые), 9–11 — со сжатием RLE.
 * Бит 5 описателя — строки сверху вниз (иначе снизу вверх), бит 4 — справа налево.
 */
#include "bn_content.h"
#include "render/sw8/sw8_pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIDE 4096
#define FAIL(...) do { if (err && errlen) snprintf(err, errlen, __VA_ARGS__); return -1; } while (0)

void bn_image_free(bn_image *img)
{
    free(img->rgba);
    free(img->index);
    memset(img, 0, sizeof *img);
}

/* Цвет из записи палитры или пикселя (BGR[A], 24/32 бита, или серый 8 бит). */
static void get_color(const uint8_t *p, int32_t bytes, uint8_t out[4])
{
    if (bytes == 1) { out[0] = out[1] = out[2] = p[0]; out[3] = 255; return; }
    out[0] = p[2];
    out[1] = p[1];
    out[2] = p[0];
    out[3] = bytes == 4 ? p[3] : 255;
}

int bn_tga_read(bn_image *img, const void *data, size_t size, char *err, size_t errlen)
{
    const uint8_t *d = (const uint8_t *)data;
    memset(img, 0, sizeof *img);
    if (err && errlen) err[0] = '\0';
    if (size < 18) FAIL("not a TGA file (too short)");
    const int32_t idlen = d[0], cmtype = d[1], type = d[2];
    const int32_t cmfirst = d[3] | d[4] << 8, cmlen = d[5] | d[6] << 8, cmbits = d[7];
    const int32_t w = d[12] | d[13] << 8, h = d[14] | d[15] << 8, bpp = d[16], desc = d[17];
    const int rle = type >= 9;
    const int32_t base = rle ? type - 8 : type;
    if (base < 1 || base > 3 || type == 8 || type > 11) FAIL("unsupported TGA type %d", (int)type);
    if (w <= 0 || h <= 0 || w > MAX_SIDE || h > MAX_SIDE) FAIL("bad TGA size %dx%d", (int)w, (int)h);
    int32_t pbytes;
    if (base == 1) {
        if (cmtype != 1 || bpp != 8 || (cmbits != 24 && cmbits != 32) || cmfirst + cmlen > 256 || cmlen <= 0)
            FAIL("palette TGA must be 8-bit with a 24/32-bit palette of up to 256 colors");
        pbytes = 1;
    } else if (base == 2) {
        if (bpp != 24 && bpp != 32) FAIL("true-color TGA must be 24 or 32 bits (got %d)", (int)bpp);
        pbytes = bpp / 8;
    } else {
        if (bpp != 8) FAIL("grayscale TGA must be 8 bits");
        pbytes = 1;
    }
    size_t pos = 18 + (size_t)idlen;
    const int32_t cmbytes = cmtype == 1 ? (cmbits + 7) / 8 : 0;
    const size_t cmsize = cmtype == 1 ? (size_t)cmlen * (size_t)cmbytes : 0;
    if (pos + cmsize > size) FAIL("truncated TGA palette");
    if (base == 1) {
        img->ncmap = cmfirst + cmlen;
        for (int32_t i = 0; i < cmlen; ++i) {
            uint8_t c[4];
            get_color(d + pos + (size_t)i * (size_t)cmbytes, cmbytes, c);
            memcpy(img->cmap[cmfirst + i], c, 3);
        }
    }
    pos += cmsize;
    const size_t n = (size_t)w * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(n * (size_t)pbytes);
    if (!raw) FAIL("out of memory");
    if (!rle) {
        if (pos + n * (size_t)pbytes > size) { free(raw); FAIL("truncated TGA pixels"); }
        memcpy(raw, d + pos, n * (size_t)pbytes);
    } else {
        size_t got = 0;
        while (got < n) {
            if (pos >= size) { free(raw); FAIL("truncated TGA RLE data"); }
            const uint8_t hdr = d[pos++];
            const size_t cnt = (size_t)(hdr & 0x7F) + 1;
            if (got + cnt > n) { free(raw); FAIL("TGA RLE packet runs past the image"); }
            if (hdr & 0x80) {
                if (pos + (size_t)pbytes > size) { free(raw); FAIL("truncated TGA RLE data"); }
                for (size_t k = 0; k < cnt; ++k) memcpy(raw + (got + k) * (size_t)pbytes, d + pos, (size_t)pbytes);
                pos += (size_t)pbytes;
            } else {
                if (pos + cnt * (size_t)pbytes > size) { free(raw); FAIL("truncated TGA RLE data"); }
                memcpy(raw + got * (size_t)pbytes, d + pos, cnt * (size_t)pbytes);
                pos += cnt * (size_t)pbytes;
            }
            got += cnt;
        }
    }
    img->w = w;
    img->h = h;
    img->rgba = (uint8_t *)malloc(n * 4);
    if (base == 1) img->index = (uint8_t *)malloc(n);
    if (!img->rgba || (base == 1 && !img->index)) { free(raw); bn_image_free(img); FAIL("out of memory"); }
    const int top_down = (desc & 0x20) != 0, right_left = (desc & 0x10) != 0;
    for (int32_t y = 0; y < h; ++y)
        for (int32_t x = 0; x < w; ++x) {
            const int32_t sy = top_down ? y : h - 1 - y, sx = right_left ? w - 1 - x : x;
            const uint8_t *p = raw + ((size_t)sy * (size_t)w + (size_t)sx) * (size_t)pbytes;
            uint8_t *o = img->rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
            if (base == 1) {
                img->index[(size_t)y * (size_t)w + (size_t)x] = p[0];
                memcpy(o, img->cmap[p[0]], 3);
                o[3] = 255;
            } else {
                get_color(p, pbytes, o);
            }
        }
    free(raw);
    return 0;
}

void bn_tga_write_indexed(bn_wbuf *out, const uint8_t *index, int32_t w, int32_t h, const bn_palette *pal)
{
    static const uint8_t hdr[18] = { 0, 1, 1, 0, 0, 0, 1, 24, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0x20 };
    uint8_t hd[18];
    memcpy(hd, hdr, sizeof hd);
    hd[12] = (uint8_t)w; hd[13] = (uint8_t)(w >> 8);
    hd[14] = (uint8_t)h; hd[15] = (uint8_t)(h >> 8);
    bn_wbuf_bytes(out, hd, sizeof hd);
    for (int32_t i = 0; i < 256; ++i) {
        const uint8_t *c = pal->rgb[i];
        if (i == BN_PAL_TRANSPARENT) { bn_wbuf_u8(out, 255); bn_wbuf_u8(out, 0); bn_wbuf_u8(out, 255); continue; }
        bn_wbuf_u8(out, c[2]);
        bn_wbuf_u8(out, c[1]);
        bn_wbuf_u8(out, c[0]);
    }
    bn_wbuf_bytes(out, index, (size_t)w * (size_t)h);
}

static int is_key(const uint8_t *c) { return c[0] == 255 && c[1] == 0 && c[2] == 255; }

void bn_image_to_indices(const bn_image *img, const bn_palette *pal, int32_t limit, uint8_t *out)
{
    const size_t n = (size_t)img->w * (size_t)img->h;
    if (img->index) {
        int same = img->ncmap >= 255;
        for (int32_t i = 0; same && i < 255; ++i) same = memcmp(img->cmap[i], pal->rgb[i], 3) == 0;
        uint8_t map[256];
        for (int32_t i = 0; i < 256; ++i) {
            if (same) map[i] = (uint8_t)i;
            else if (i >= img->ncmap || is_key(img->cmap[i])) map[i] = BN_PAL_TRANSPARENT;
            else map[i] = bn_pal_nearest(pal, img->cmap[i][0], img->cmap[i][1], img->cmap[i][2], limit);
        }
        if (same) map[255] = BN_PAL_TRANSPARENT;
        for (size_t k = 0; k < n; ++k) out[k] = map[img->index[k]];
        return;
    }
    for (size_t k = 0; k < n; ++k) {
        const uint8_t *c = img->rgba + k * 4;
        out[k] = (c[3] < 128 || is_key(c)) ? BN_PAL_TRANSPARENT : bn_pal_nearest(pal, c[0], c[1], c[2], limit);
    }
}

static int32_t log2_ceil(int32_t v)
{
    int32_t l = 0;
    while ((1 << l) < v) ++l;
    return l;
}

int bn_tile_from_indices(bn_tile *t, const uint8_t *idx, int32_t w, int32_t h, int pad, char *err, size_t errlen)
{
    memset(t, 0, sizeof *t);
    if (w <= 0 || h <= 0) FAIL("empty image");
    const int32_t wl = log2_ceil(w), hl = log2_ceil(h);
    if (wl > BN_TILE_LOG_MAX || hl > BN_TILE_LOG_MAX) FAIL("image %dx%d is larger than 1024", (int)w, (int)h);
    if (!pad && ((1 << wl) != w || (1 << hl) != h))
        FAIL("texture %dx%d: sides must be powers of two (use 'sprite' to pad)", (int)w, (int)h);
    const int32_t tw = 1 << wl, th = 1 << hl, left = (tw - w) / 2, top = th - h;
    t->data = (uint8_t *)malloc((size_t)tw * (size_t)th);
    if (!t->data) FAIL("out of memory");
    t->wlog = (uint8_t)wl;
    t->hlog = (uint8_t)hl;
    int masked = 0;
    for (int32_t u = 0; u < tw; ++u)
        for (int32_t v = 0; v < th; ++v) {
            const int32_t x = u - left, y = v - top;
            const uint8_t c = (x >= 0 && x < w && y >= 0 && y < h) ? idx[(size_t)y * (size_t)w + (size_t)x] : BN_PAL_TRANSPARENT;
            masked |= c == BN_PAL_TRANSPARENT;
            t->data[(u << hl) | v] = c;
        }
    if (masked) t->flags |= BN_TILE_MASKED;
    return 0;
}

void bn_tile_to_indices(const bn_tile *t, uint8_t *out)
{
    const int32_t tw = 1 << t->wlog, th = 1 << t->hlog;
    for (int32_t v = 0; v < th; ++v)
        for (int32_t u = 0; u < tw; ++u) out[(size_t)v * (size_t)tw + (size_t)u] = t->data[(u << t->hlog) | v];
}
