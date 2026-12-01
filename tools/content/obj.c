/*
 * obj.c — модели OBJ и материалы MTL (bn_content.h).
 *
 * Wavefront OBJ/MTL — текстовые форматы с открытым описанием. Числа разбираются своим
 * парсером bn_parse_q16 (десятичная запись → Q16, без float), поэтому модель читается
 * одинаково на любой платформе.
 */
#include "bn_content.h"
#include "core/bn_fixed.h"
#include "render/sw8/sw8_pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VERTS 1000000
#define FAIL(...) do { if (err && errlen) snprintf(err, errlen, __VA_ARGS__); return -1; } while (0)

void bn_model_init(bn_model *m) { memset(m, 0, sizeof *m); }

void bn_model_free(bn_model *m)
{
    free(m->verts);
    free(m->tris);
    memset(m, 0, sizeof *m);
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }

int bn_parse_q16(const char *s, const char **end, int64_t *out)
{
    const char *p = s;
    int neg = 0;
    if (*p == '+' || *p == '-') neg = *p++ == '-';
    uint64_t mant = 0;
    int32_t digits = 0, dexp = 0, any = 0;
    for (; is_digit(*p); ++p) {
        any = 1;
        if (digits < 18) { mant = mant * 10 + (uint64_t)(*p - '0'); if (mant) ++digits; }
        else ++dexp;
    }
    if (*p == '.') {
        for (++p; is_digit(*p); ++p) {
            any = 1;
            if (digits < 18) { mant = mant * 10 + (uint64_t)(*p - '0'); if (mant) ++digits; --dexp; }
        }
    }
    if (!any) return -1;
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        int eneg = 0;
        if (*q == '+' || *q == '-') eneg = *q++ == '-';
        if (is_digit(*q)) {
            int32_t e = 0;
            for (; is_digit(*q); ++q) if (e < 1000) e = e * 10 + (*q - '0');
            dexp += eneg ? -e : e;
            p = q;
        }
    }
    if (end) *end = p;
    /* значение = mant · 10^dexp; Q16 = mant · 65536 · 10^dexp с округлением */
    uint64_t q16;
    if (mant == 0) {
        q16 = 0;
    } else if (dexp >= 0) {
        q16 = mant;
        for (int32_t i = 0; i < dexp; ++i) { if (q16 > UINT64_C(1) << 40) return -1; q16 *= 10; }
        if (q16 > UINT64_C(1) << 40) return -1;            /* |x| < 2^40 единиц */
        q16 <<= 16;
    } else {
        int32_t k = -dexp;
        while (k > 18) { mant = (mant + 5) / 10; --k; }
        uint64_t div = 1;
        for (int32_t i = 0; i < k; ++i) div *= 10;
        bn_u128 n = bn_umul64(mant, 65536);
        const uint64_t half = div / 2, lo = n.lo + half;
        n.hi += lo < n.lo;
        n.lo = lo;
        q16 = bn_udiv128(n, div);
        if (q16 > UINT64_C(1) << 56) return -1;
    }
    *out = neg ? -(int64_t)q16 : (int64_t)q16;
    return 0;
}

int32_t bn_ramp_by_name(const char *name)
{
    static const char *const k_names[BN_PAL_RAMPS] = {
        "GRAY", "BRICK", "SKIN", "WOOD", "KHAKI", "GREEN", "TEAL", "SKY", "STEEL", "PURPLE",
        "ORANGE", "GOLD", "CONCRETE", "METAL", "EARTH"
    };
    for (int32_t r = 0; r < BN_PAL_RAMPS; ++r) {
        const char *a = name, *b = k_names[r];
        while (*a && *b && (*a == *b || *a == *b + ('a' - 'A'))) { ++a; ++b; }
        if (!*a && !*b) return r;
    }
    return -1;
}

/* ---- строки и слова ---- */

typedef struct { const char *p, *end; int32_t line; } reader;

/* Следующая строка в буфер (без комментария #); 0 — конец текста. */
static int next_line(reader *r, char *buf, size_t cap)
{
    if (r->p >= r->end) return 0;
    const char *e = r->p;
    while (e < r->end && *e != '\n') ++e;
    size_t n = (size_t)(e - r->p);
    if (n >= cap) n = cap - 1;
    memcpy(buf, r->p, n);
    buf[n] = '\0';
    char *hash = strchr(buf, '#');
    if (hash) *hash = '\0';
    r->p = e < r->end ? e + 1 : e;
    r->line++;
    return 1;
}

static const char *skip_ws(const char *p) { while (is_space(*p)) ++p; return p; }

/* Слово в out (до пробела); возвращает указатель после него. */
static const char *word(const char *p, char *out, size_t cap)
{
    p = skip_ws(p);
    size_t n = 0;
    while (*p && !is_space(*p)) { if (n + 1 < cap) out[n++] = *p; ++p; }
    out[n] = '\0';
    return p;
}

static int32_t material(bn_model *m, const char *name)
{
    for (int32_t i = 0; i < m->nmats; ++i) if (strcmp(m->mats[i].name, name) == 0) return i;
    if (m->nmats >= BN_MODEL_MATS) return -1;
    bn_material *mt = &m->mats[m->nmats];
    memset(mt, 0, sizeof *mt);
    snprintf(mt->name, sizeof mt->name, "%s", name);
    mt->r = mt->g = mt->b = 200;
    mt->ramp = -1;
    return m->nmats++;
}

static int add_vert(bn_model *m, const bn_v3 *v)
{
    if (m->nverts >= MAX_VERTS) return -1;
    if (m->nverts == m->capv) {
        const int32_t cap = m->capv ? m->capv * 2 : 256;
        bn_v3 *nv = (bn_v3 *)realloc(m->verts, (size_t)cap * sizeof *nv);
        if (!nv) return -1;
        m->verts = nv;
        m->capv = cap;
    }
    m->verts[m->nverts++] = *v;
    return 0;
}

static int add_tri(bn_model *m, int32_t a, int32_t b, int32_t c, int32_t mat)
{
    if (m->ntris == m->capt) {
        const int32_t cap = m->capt ? m->capt * 2 : 256;
        bn_tri *nt = (bn_tri *)realloc(m->tris, (size_t)cap * sizeof *nt);
        if (!nt) return -1;
        m->tris = nt;
        m->capt = cap;
    }
    bn_tri *t = &m->tris[m->ntris++];
    t->v[0] = a; t->v[1] = b; t->v[2] = c;
    t->mat = mat;
    return 0;
}

int bn_obj_parse(bn_model *m, const char *text, size_t len, const char *object, char *err, size_t errlen)
{
    reader r = { text, text + len, 0 };
    char line[1024], w[256];
    int32_t mat = -1, active = object == NULL, found = 0;
    while (next_line(&r, line, sizeof line)) {
        const char *p = word(line, w, sizeof w);
        if (strcmp(w, "v") == 0) {
            int64_t c[3];
            for (int k = 0; k < 3; ++k) {
                p = skip_ws(p);
                if (bn_parse_q16(p, &p, &c[k]) != 0) FAIL("line %d: bad vertex coordinate", (int)r.line);
            }
            const bn_v3 v = { c[0], c[1], c[2] };
            if (add_vert(m, &v) != 0) FAIL("line %d: too many vertices", (int)r.line);
        } else if (strcmp(w, "f") == 0) {
            if (!active) continue;
            int32_t idx[64], n = 0;
            for (;;) {
                p = word(p, w, sizeof w);
                if (!w[0]) break;
                const char *q = w;
                int neg = *q == '-';
                if (neg) ++q;
                int64_t v = 0;
                if (!is_digit(*q)) FAIL("line %d: bad face index '%s'", (int)r.line, w);
                while (is_digit(*q)) { v = v * 10 + (*q++ - '0'); if (v > MAX_VERTS) FAIL("line %d: face index out of range", (int)r.line); }
                const int64_t i = neg ? m->nverts - v : v - 1;
                if (v == 0 || i < 0 || i >= m->nverts) FAIL("line %d: face refers to a missing vertex", (int)r.line);
                if (n < 64) idx[n++] = (int32_t)i;
            }
            if (n < 3) FAIL("line %d: a face needs at least 3 vertices", (int)r.line);
            if (mat < 0 && (mat = material(m, "default")) < 0) FAIL("too many materials");
            for (int32_t k = 1; k + 1 < n; ++k)
                if (add_tri(m, idx[0], idx[k], idx[k + 1], mat) != 0) FAIL("out of memory");
            found = 1;
        } else if (strcmp(w, "usemtl") == 0) {
            word(p, w, sizeof w);
            if ((mat = material(m, w)) < 0) FAIL("line %d: too many materials (max %d)", (int)r.line, BN_MODEL_MATS);
        } else if (strcmp(w, "o") == 0 || strcmp(w, "g") == 0) {
            word(p, w, sizeof w);
            if (object) active = strcmp(w, object) == 0;
        }
    }
    if (object && !found) FAIL("object or group '%s' not found (or has no faces)", object);
    if (m->ntris == 0) FAIL("the model has no faces");
    return 0;
}

static int parse_rgb(const char *p, uint8_t out[3])
{
    for (int k = 0; k < 3; ++k) {
        int64_t v;
        p = skip_ws(p);
        if (bn_parse_q16(p, &p, &v) != 0) return -1;
        int64_t c = (v * 255 + 32768) >> 16;
        out[k] = (uint8_t)(c < 0 ? 0 : c > 255 ? 255 : c);
    }
    return 0;
}

int bn_mtl_parse(bn_model *m, const char *text, size_t len, char *err, size_t errlen)
{
    reader r = { text, text + len, 0 };
    char line[1024], w[256];
    int32_t cur = -1;
    while (next_line(&r, line, sizeof line)) {
        const char *p = word(line, w, sizeof w);
        if (strcmp(w, "newmtl") == 0) {
            word(p, w, sizeof w);
            if ((cur = material(m, w)) < 0) FAIL("line %d: too many materials (max %d)", (int)r.line, BN_MODEL_MATS);
            continue;
        }
        if (cur < 0) continue;
        bn_material *mt = &m->mats[cur];
        if (strcmp(w, "Kd") == 0) {
            uint8_t c[3];
            if (parse_rgb(p, c) != 0) FAIL("line %d: bad Kd", (int)r.line);
            mt->r = c[0]; mt->g = c[1]; mt->b = c[2];
        } else if (strcmp(w, "Ke") == 0) {
            uint8_t c[3];
            if (parse_rgb(p, c) != 0) FAIL("line %d: bad Ke", (int)r.line);
            if (c[0] | c[1] | c[2]) mt->fullbright = 1;
        } else if (strcmp(w, "bn_ramp") == 0) {
            word(p, w, sizeof w);
            if ((mt->ramp = bn_ramp_by_name(w)) < 0) FAIL("line %d: unknown palette ramp '%s'", (int)r.line, w);
        } else if (strcmp(w, "bn_fullbright") == 0) {
            word(p, w, sizeof w);
            mt->fullbright = strcmp(w, "0") != 0;
        }
    }
    return 0;
}
