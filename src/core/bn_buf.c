#include "bn_buf.h"
#include <stdlib.h>
#include <string.h>

void bn_wbuf_init(bn_wbuf *b)
{
    b->data = NULL;
    b->size = 0;
    b->cap = 0;
    b->failed = 0;
}

void bn_wbuf_free(bn_wbuf *b)
{
    free(b->data);
    bn_wbuf_init(b);
}

static int reserve(bn_wbuf *b, size_t extra)
{
    if (b->failed) return 0;
    if (extra > SIZE_MAX - b->size) { b->failed = 1; return 0; }
    size_t need = b->size + extra;
    if (need <= b->cap) return 1;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    uint8_t *p = (uint8_t *)realloc(b->data, cap);
    if (!p) { b->failed = 1; return 0; }
    b->data = p;
    b->cap = cap;
    return 1;
}

void bn_wbuf_bytes(bn_wbuf *b, const void *p, size_t n)
{
    if (n == 0 || !reserve(b, n)) return;
    memcpy(b->data + b->size, p, n);
    b->size += n;
}

void bn_wbuf_u8(bn_wbuf *b, uint8_t v) { bn_wbuf_bytes(b, &v, 1); }

void bn_wbuf_u16(bn_wbuf *b, uint16_t v)
{
    uint8_t t[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    bn_wbuf_bytes(b, t, 2);
}

void bn_wbuf_u32(bn_wbuf *b, uint32_t v)
{
    uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    bn_wbuf_bytes(b, t, 4);
}

void bn_wbuf_i16(bn_wbuf *b, int16_t v) { bn_wbuf_u16(b, (uint16_t)v); }
void bn_wbuf_i32(bn_wbuf *b, int32_t v) { bn_wbuf_u32(b, (uint32_t)v); }

void bn_wbuf_patch_u32(bn_wbuf *b, size_t at, uint32_t v)
{
    if (b->failed || at + 4 > b->size) { b->failed = 1; return; }
    b->data[at]     = (uint8_t)v;
    b->data[at + 1] = (uint8_t)(v >> 8);
    b->data[at + 2] = (uint8_t)(v >> 16);
    b->data[at + 3] = (uint8_t)(v >> 24);
}

void bn_wbuf_str(bn_wbuf *b, const char *s) { bn_wbuf_bytes(b, s, strlen(s)); }

void bn_wbuf_dec(bn_wbuf *b, int64_t v)
{
    char tmp[24];
    int n = 0;
    /* модуль через uint64, чтобы INT64_MIN не переполнялся */
    uint64_t u = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    do { tmp[n++] = (char)('0' + (int)(u % 10u)); u /= 10u; } while (u);
    if (v < 0) tmp[n++] = '-';
    while (n) bn_wbuf_u8(b, (uint8_t)tmp[--n]);
}

void bn_rbuf_init(bn_rbuf *b, const void *data, size_t size)
{
    b->data = (const uint8_t *)data;
    b->size = data ? size : 0;
    b->pos = 0;
    b->failed = 0;
}

size_t bn_rbuf_left(const bn_rbuf *b) { return b->failed ? 0 : b->size - b->pos; }

int bn_rbuf_bytes(bn_rbuf *b, void *out, size_t n)
{
    if (b->failed || n > b->size - b->pos) { b->failed = 1; if (out && n) memset(out, 0, n); return 0; }
    if (n) memcpy(out, b->data + b->pos, n);
    b->pos += n;
    return 1;
}

int bn_rbuf_skip(bn_rbuf *b, size_t n)
{
    if (b->failed || n > b->size - b->pos) { b->failed = 1; return 0; }
    b->pos += n;
    return 1;
}

uint8_t bn_rbuf_u8(bn_rbuf *b)
{
    uint8_t v = 0;
    bn_rbuf_bytes(b, &v, 1);
    return v;
}

uint16_t bn_rbuf_u16(bn_rbuf *b)
{
    uint8_t t[2];
    if (!bn_rbuf_bytes(b, t, 2)) return 0;
    return (uint16_t)(t[0] | (t[1] << 8));
}

uint32_t bn_rbuf_u32(bn_rbuf *b)
{
    uint8_t t[4];
    if (!bn_rbuf_bytes(b, t, 4)) return 0;
    return (uint32_t)t[0] | ((uint32_t)t[1] << 8) | ((uint32_t)t[2] << 16) | ((uint32_t)t[3] << 24);
}

int8_t  bn_rbuf_i8(bn_rbuf *b)  { return (int8_t)bn_rbuf_u8(b); }
int16_t bn_rbuf_i16(bn_rbuf *b) { return (int16_t)bn_rbuf_u16(b); }
int32_t bn_rbuf_i32(bn_rbuf *b) { return (int32_t)bn_rbuf_u32(b); }
