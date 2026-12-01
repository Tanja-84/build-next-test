/*
 * map_bnmap.c — формат BNMAP v1 (docs/formats/BNMAP.md) и JSONL-дамп.
 *
 * Файл: "BNMP", u32 версия, затем чанки {fourcc, u32 size, payload}.
 * Табличный чанк: u32 count, u32 nfields, затем для каждого поля
 *   u8 name_len, name, u8 type, count значений (little-endian).
 * Поля сопоставляются по имени: неизвестные пропускаются, отсутствующие
 * получают значение по умолчанию. Так добавление поля не ломает старые файлы.
 */
#include "bn_map_io.h"
#include "bn_geom.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_I8 = 1, T_U8 = 2, T_I16 = 3, T_U16 = 4, T_I32 = 5, T_U32 = 6 };

typedef struct {
    const char *name;
    uint8_t     type;
    uint16_t    off;
    int32_t     def;
} field;

typedef struct {               /* запись чанка HEAD (только для схемы) */
    int32_t  sx, sy, sz;
    uint32_t sang;
    int32_t  ssect;
    uint32_t sim_hz;
    uint32_t units;            /* 0 — единицы Build (X/Y), Z ×16 */
} head_rec;

#define F(st, nm, mem, ty, df) { nm, ty, (uint16_t)offsetof(st, mem), df }
#define PLANE_FIELDS(pfx, mem) \
    F(bn_sector, pfx ".z",      mem.z,      T_I32, 0),  \
    F(bn_sector, pfx ".heinum", mem.heinum, T_I16, 0),  \
    F(bn_sector, pfx ".stat",   mem.stat,   T_U16, 0),  \
    F(bn_sector, pfx ".picnum", mem.picnum, T_I32, 0),  \
    F(bn_sector, pfx ".shade",  mem.shade,  T_I8,  0),  \
    F(bn_sector, pfx ".pal",    mem.pal,    T_U8,  0),  \
    F(bn_sector, pfx ".xpan",   mem.xpan,   T_U16, 0),  \
    F(bn_sector, pfx ".ypan",   mem.ypan,   T_U16, 0),  \
    F(bn_sector, pfx ".portal", mem.portal, T_I32, -1)

static const field k_head[] = {
    F(head_rec, "start.x", sx, T_I32, 0),  F(head_rec, "start.y", sy, T_I32, 0),
    F(head_rec, "start.z", sz, T_I32, 0),  F(head_rec, "start.ang", sang, T_U32, 0),
    F(head_rec, "start.sector", ssect, T_I32, -1),
    F(head_rec, "sim_hz", sim_hz, T_U32, 0), F(head_rec, "units", units, T_U32, 0),
};

static const field k_sector[] = {
    F(bn_sector, "wallptr", wallptr, T_I32, 0), F(bn_sector, "wallnum", wallnum, T_I32, 0),
    PLANE_FIELDS("ceiling", ceiling),
    PLANE_FIELDS("floor", floor),
    F(bn_sector, "visibility", visibility, T_U8, 0), F(bn_sector, "flags", flags, T_U8, 0),
    F(bn_sector, "lotag", lotag, T_I16, 0), F(bn_sector, "hitag", hitag, T_I16, 0),
    F(bn_sector, "extra", extra, T_I32, 0),
};

static const field k_wall[] = {
    F(bn_wall, "x", x, T_I32, 0), F(bn_wall, "y", y, T_I32, 0),
    F(bn_wall, "point2", point2, T_I32, 0),
    F(bn_wall, "nextwall", nextwall, T_I32, -1), F(bn_wall, "nextsector", nextsector, T_I32, -1),
    F(bn_wall, "cstat", cstat, T_U16, 0),
    F(bn_wall, "picnum", picnum, T_I32, 0), F(bn_wall, "overpicnum", overpicnum, T_I32, 0),
    F(bn_wall, "shade", shade, T_I8, 0), F(bn_wall, "pal", pal, T_U8, 0),
    F(bn_wall, "xrepeat", xrepeat, T_U8, 8), F(bn_wall, "yrepeat", yrepeat, T_U8, 8),
    F(bn_wall, "xpan", xpan, T_U16, 0), F(bn_wall, "ypan", ypan, T_U16, 0),
    F(bn_wall, "portal", portal, T_I32, -1),
    F(bn_wall, "lotag", lotag, T_I16, 0), F(bn_wall, "hitag", hitag, T_I16, 0),
    F(bn_wall, "extra", extra, T_I32, 0),
};

static const field k_sprite[] = {
    F(bn_sprite, "x", x, T_I32, 0), F(bn_sprite, "y", y, T_I32, 0), F(bn_sprite, "z", z, T_I32, 0),
    F(bn_sprite, "cstat", cstat, T_U16, 0), F(bn_sprite, "picnum", picnum, T_I32, 0),
    F(bn_sprite, "shade", shade, T_I8, 0), F(bn_sprite, "pal", pal, T_U8, 0),
    F(bn_sprite, "clipdist", clipdist, T_U8, 32),
    F(bn_sprite, "xrepeat", xrepeat, T_U8, 64), F(bn_sprite, "yrepeat", yrepeat, T_U8, 64),
    F(bn_sprite, "xoffset", xoffset, T_I8, 0), F(bn_sprite, "yoffset", yoffset, T_I8, 0),
    F(bn_sprite, "sectnum", sectnum, T_I32, -1), F(bn_sprite, "statnum", statnum, T_I16, 0),
    F(bn_sprite, "ang", ang, T_U32, 0), F(bn_sprite, "owner", owner, T_I32, -1),
    F(bn_sprite, "xvel", xvel, T_I32, 0), F(bn_sprite, "yvel", yvel, T_I32, 0), F(bn_sprite, "zvel", zvel, T_I32, 0),
    F(bn_sprite, "lotag", lotag, T_I16, 0), F(bn_sprite, "hitag", hitag, T_I16, 0),
    F(bn_sprite, "extra", extra, T_I32, 0),
};

static const field k_portal[] = {
    F(bn_portal, "dst_sector", dst_sector, T_I32, -1), F(bn_portal, "dst_wall", dst_wall, T_I32, -1),
    F(bn_portal, "dx", dx, T_I32, 0), F(bn_portal, "dy", dy, T_I32, 0), F(bn_portal, "dz", dz, T_I32, 0),
    F(bn_portal, "rot", rot, T_U32, 0), F(bn_portal, "flags", flags, T_U16, 0),
};
#undef F
#undef PLANE_FIELDS

#define NF(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int type_size(uint8_t t)
{
    switch (t) {
    case T_I8: case T_U8:   return 1;
    case T_I16: case T_U16: return 2;
    case T_I32: case T_U32: return 4;
    default:                return 0;
    }
}

static int64_t get_val(const void *rec, const field *f)
{
    const uint8_t *p = (const uint8_t *)rec + f->off;
    switch (f->type) {
    case T_I8:  { int8_t v;   memcpy(&v, p, 1); return v; }
    case T_U8:  { uint8_t v;  memcpy(&v, p, 1); return v; }
    case T_I16: { int16_t v;  memcpy(&v, p, 2); return v; }
    case T_U16: { uint16_t v; memcpy(&v, p, 2); return v; }
    case T_I32: { int32_t v;  memcpy(&v, p, 4); return v; }
    default:    { uint32_t v; memcpy(&v, p, 4); return v; }
    }
}

static void set_val(void *rec, const field *f, int64_t v)
{
    uint8_t *p = (uint8_t *)rec + f->off;
    switch (f->type) {
    case T_I8:  { int8_t t = (int8_t)v;     memcpy(p, &t, 1); break; }
    case T_U8:  { uint8_t t = (uint8_t)v;   memcpy(p, &t, 1); break; }
    case T_I16: { int16_t t = (int16_t)v;   memcpy(p, &t, 2); break; }
    case T_U16: { uint16_t t = (uint16_t)v; memcpy(p, &t, 2); break; }
    case T_I32: { int32_t t = (int32_t)v;   memcpy(p, &t, 4); break; }
    default:    { uint32_t t = (uint32_t)v; memcpy(p, &t, 4); break; }
    }
}

/* Доступ к записи i таблицы: массив с шагом или список индексов (спрайты без пропусков). */
typedef struct {
    uint8_t       *base;
    size_t         stride;
    const int32_t *index;    /* NULL — запись i лежит по base + i*stride */
} table_ref;

static void *rec_at(const table_ref *t, int32_t i)
{
    int32_t k = t->index ? t->index[i] : i;
    return t->base + (size_t)k * t->stride;
}

static void write_table(bn_wbuf *b, const char *fourcc, const field *fs, int nf, const table_ref *t, int32_t count)
{
    bn_wbuf_bytes(b, fourcc, 4);
    size_t size_at = b->size;
    bn_wbuf_u32(b, 0);
    size_t start = b->size;
    bn_wbuf_u32(b, (uint32_t)count);
    bn_wbuf_u32(b, (uint32_t)nf);
    for (int k = 0; k < nf; ++k) {
        const field *f = &fs[k];
        size_t len = strlen(f->name);
        bn_wbuf_u8(b, (uint8_t)len);
        bn_wbuf_bytes(b, f->name, len);
        bn_wbuf_u8(b, f->type);
        for (int32_t i = 0; i < count; ++i) {
            int64_t v = get_val(rec_at(t, i), f);
            switch (type_size(f->type)) {
            case 1:  bn_wbuf_u8(b, (uint8_t)v); break;
            case 2:  bn_wbuf_u16(b, (uint16_t)v); break;
            default: bn_wbuf_u32(b, (uint32_t)v); break;
            }
        }
    }
    bn_wbuf_patch_u32(b, size_at, (uint32_t)(b->size - start));
}

/* Индексы занятых спрайтов по возрастанию; возвращает количество. */
static int32_t used_sprites(const bn_world *w, int32_t *out)
{
    int32_t n = 0;
    for (int32_t i = 0; i < w->sprite_hiwater; ++i)
        if (w->sprites[i].statnum != BN_STAT_FREE) out[n++] = i;
    return n;
}

const char *bn_mapio_status_name(bn_mapio_status s)
{
    switch (s) {
    case BN_MAPIO_OK:             return "ok";
    case BN_MAPIO_ERR_FORMAT:     return "format";
    case BN_MAPIO_ERR_TRUNCATED:  return "truncated";
    case BN_MAPIO_ERR_CHUNK:      return "chunk";
    case BN_MAPIO_ERR_FIELD:      return "field";
    case BN_MAPIO_ERR_LIMITS:     return "limits";
    case BN_MAPIO_ERR_STRUCTURE:  return "structure";
    case BN_MAPIO_ERR_MEMORY:     return "memory";
    default:                      return "?";
    }
}

bn_mapio_status bn_bnmap_write(const bn_world *w, bn_wbuf *out)
{
    int32_t *idx = (int32_t *)malloc(sizeof(int32_t) * (size_t)(w->sprite_hiwater > 0 ? w->sprite_hiwater : 1));
    if (!idx) return BN_MAPIO_ERR_MEMORY;
    int32_t nspr = used_sprites(w, idx);
    /* Спрайты записываются без пропусков. Каждый сохраняет свой sectnum, а owner
     * переписывается из старых индексов в новые; -1, если владелец не сохраняется. */
    bn_sprite *tmp = (bn_sprite *)malloc(sizeof(bn_sprite) * (size_t)(nspr > 0 ? nspr : 1));
    int32_t *remap = (int32_t *)malloc(sizeof(int32_t) * (size_t)(w->sprite_hiwater > 0 ? w->sprite_hiwater : 1));
    if (!tmp || !remap) { free(idx); free(tmp); free(remap); return BN_MAPIO_ERR_MEMORY; }
    for (int32_t i = 0; i < w->sprite_hiwater; ++i) remap[i] = -1;
    for (int32_t k = 0; k < nspr; ++k) remap[idx[k]] = k;
    for (int32_t k = 0; k < nspr; ++k) {
        tmp[k] = w->sprites[idx[k]];
        int32_t o = tmp[k].owner;
        tmp[k].owner = (o >= 0 && o < w->sprite_hiwater) ? remap[o] : -1;
    }

    bn_wbuf_bytes(out, "BNMP", 4);
    bn_wbuf_u32(out, BN_BNMAP_VERSION);

    head_rec h;
    memset(&h, 0, sizeof h);
    h.sx = w->start.x; h.sy = w->start.y; h.sz = w->start.z;
    h.sang = w->start.ang; h.ssect = w->start.sector;
    h.sim_hz = 60; h.units = 0;
    table_ref th = { (uint8_t *)&h, sizeof h, NULL };
    write_table(out, "HEAD", k_head, NF(k_head), &th, 1);

    table_ref ts = { (uint8_t *)w->sectors, sizeof(bn_sector), NULL };
    write_table(out, "SECT", k_sector, NF(k_sector), &ts, w->numsectors);
    table_ref tw = { (uint8_t *)w->walls, sizeof(bn_wall), NULL };
    write_table(out, "WALL", k_wall, NF(k_wall), &tw, w->numwalls);
    table_ref tp = { (uint8_t *)tmp, sizeof(bn_sprite), NULL };
    write_table(out, "SPRT", k_sprite, NF(k_sprite), &tp, nspr);
    if (w->numportals > 0) {
        table_ref tt = { (uint8_t *)w->portals, sizeof(bn_portal), NULL };
        write_table(out, "PORT", k_portal, NF(k_portal), &tt, w->numportals);
    }
    free(idx); free(tmp); free(remap);
    return out->failed ? BN_MAPIO_ERR_MEMORY : BN_MAPIO_OK;
}

static void fail_msg(bn_mapio_info *info, const char *msg)
{
    if (info) snprintf(info->message, sizeof info->message, "%s", msg);
}

/* Прочитать табличный чанк в count записей (base, stride). max — допустимый count. */
static bn_mapio_status read_table(bn_rbuf *r, const field *fs, int nf, uint8_t *base, size_t stride,
                                  int32_t max, int32_t *count_out, bn_mapio_info *info)
{
    uint32_t count = bn_rbuf_u32(r);
    uint32_t nfields = bn_rbuf_u32(r);
    if (r->failed) return BN_MAPIO_ERR_TRUNCATED;
    if (count > (uint32_t)max) { fail_msg(info, "table count exceeds engine limit"); return BN_MAPIO_ERR_LIMITS; }
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *rec = base + (size_t)i * stride;
        memset(rec, 0, stride);
        for (int k = 0; k < nf; ++k) set_val(rec, &fs[k], fs[k].def);
    }
    for (uint32_t k = 0; k < nfields; ++k) {
        uint8_t len = bn_rbuf_u8(r);
        char name[256];
        bn_rbuf_bytes(r, name, len);
        name[len] = 0;
        uint8_t type = bn_rbuf_u8(r);
        if (r->failed) return BN_MAPIO_ERR_TRUNCATED;
        int ts = type_size(type);
        if (ts == 0) { fail_msg(info, "unknown field type"); return BN_MAPIO_ERR_FORMAT; }
        const field *f = NULL;
        for (int j = 0; j < nf; ++j) if (!strcmp(fs[j].name, name)) { f = &fs[j]; break; }
        if (!f) {
            if (info) info->unknown_fields++;
            if (!bn_rbuf_skip(r, (size_t)count * (size_t)ts)) return BN_MAPIO_ERR_TRUNCATED;
            continue;
        }
        if (f->type != type) { fail_msg(info, "field type mismatch"); return BN_MAPIO_ERR_FIELD; }
        if (bn_rbuf_left(r) < (size_t)count * (size_t)ts) return BN_MAPIO_ERR_TRUNCATED;
        for (uint32_t i = 0; i < count; ++i) {
            int64_t v;
            switch (type) {
            case T_I8:  v = bn_rbuf_i8(r); break;
            case T_U8:  v = bn_rbuf_u8(r); break;
            case T_I16: v = bn_rbuf_i16(r); break;
            case T_U16: v = bn_rbuf_u16(r); break;
            case T_I32: v = bn_rbuf_i32(r); break;
            default:    v = bn_rbuf_u32(r); break;
            }
            set_val(base + (size_t)i * stride, f, v);
        }
    }
    *count_out = (int32_t)count;
    return BN_MAPIO_OK;
}

/* Проверка индексов, без которой нельзя безопасно строить производные данные и списки.
 * Смысловые проверки (ориентация, симметрия порталов…) — в bn_map_validate. */
static bn_mapio_status check_structure(const bn_world *w, int32_t nspr, bn_mapio_info *info)
{
    for (int32_t s = 0; s < w->numsectors; ++s) {
        const bn_sector *sec = &w->sectors[s];
        if (sec->wallptr < 0 || sec->wallnum < 1 || sec->wallptr > w->numwalls - sec->wallnum) {
            fail_msg(info, "sector wall range out of bounds");
            return BN_MAPIO_ERR_STRUCTURE;
        }
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
            if (w->walls[i].point2 < sec->wallptr || w->walls[i].point2 >= sec->wallptr + sec->wallnum) {
                fail_msg(info, "point2 outside its sector");
                return BN_MAPIO_ERR_STRUCTURE;
            }
        if (sec->ceiling.portal < -1 || sec->ceiling.portal >= w->numportals ||
            sec->floor.portal < -1 || sec->floor.portal >= w->numportals) {
            fail_msg(info, "plane portal out of range");
            return BN_MAPIO_ERR_STRUCTURE;
        }
    }
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *wl = &w->walls[i];
        if (wl->nextwall < -1 || wl->nextwall >= w->numwalls || wl->nextsector < -1 || wl->nextsector >= w->numsectors ||
            wl->portal < -1 || wl->portal >= w->numportals) {
            fail_msg(info, "wall reference out of range");
            return BN_MAPIO_ERR_STRUCTURE;
        }
    }
    for (int32_t i = 0; i < nspr; ++i) {
        const bn_sprite *sp = &w->sprites[i];
        if (sp->sectnum < 0 || sp->sectnum >= w->numsectors || sp->statnum < 0 || sp->statnum >= BN_MAXSTATUS) {
            fail_msg(info, "sprite sectnum/statnum out of range");
            return BN_MAPIO_ERR_STRUCTURE;
        }
    }
    return BN_MAPIO_OK;
}

bn_mapio_status bn_bnmap_read(bn_world *w, const void *data, size_t size, bn_mapio_info *info)
{
    if (info) memset(info, 0, sizeof *info);
    bn_world_clear(w);
    bn_rbuf r;
    bn_rbuf_init(&r, data, size);
    char magic[4];
    bn_rbuf_bytes(&r, magic, 4);
    uint32_t version = bn_rbuf_u32(&r);
    if (r.failed || memcmp(magic, "BNMP", 4) != 0) { fail_msg(info, "not a BNMAP file"); return BN_MAPIO_ERR_FORMAT; }
    if (version != BN_BNMAP_VERSION) { fail_msg(info, "unsupported BNMAP version"); return BN_MAPIO_ERR_FORMAT; }

    int have_head = 0, have_sect = 0, have_wall = 0, have_sprt = 0, have_port = 0;
    int32_t nspr = 0;
    head_rec h;
    memset(&h, 0, sizeof h);
    bn_mapio_status st = BN_MAPIO_OK;

    while (bn_rbuf_left(&r) > 0) {
        char cc[4];
        bn_rbuf_bytes(&r, cc, 4);
        uint32_t csize = bn_rbuf_u32(&r);
        if (r.failed || csize > bn_rbuf_left(&r)) { st = BN_MAPIO_ERR_TRUNCATED; break; }
        bn_rbuf c;
        bn_rbuf_init(&c, r.data + r.pos, csize);
        bn_rbuf_skip(&r, csize);
        int32_t n = 0;
        int *seen = !memcmp(cc, "HEAD", 4) ? &have_head : !memcmp(cc, "SECT", 4) ? &have_sect :
                    !memcmp(cc, "WALL", 4) ? &have_wall : !memcmp(cc, "SPRT", 4) ? &have_sprt :
                    !memcmp(cc, "PORT", 4) ? &have_port : NULL;
        if (!seen) { if (info) info->unknown_chunks++; continue; }
        if (*seen) { fail_msg(info, "duplicate chunk"); st = BN_MAPIO_ERR_CHUNK; break; }
        *seen = 1;
        if (seen == &have_head) {
            st = read_table(&c, k_head, NF(k_head), (uint8_t *)&h, sizeof h, 1, &n, info);
            if (st == BN_MAPIO_OK && n != 1) { fail_msg(info, "HEAD must have one record"); st = BN_MAPIO_ERR_CHUNK; }
        } else if (seen == &have_sect) {
            st = read_table(&c, k_sector, NF(k_sector), (uint8_t *)w->sectors, sizeof(bn_sector), BN_MAXSECTORS, &n, info);
            w->numsectors = n;
        } else if (seen == &have_wall) {
            st = read_table(&c, k_wall, NF(k_wall), (uint8_t *)w->walls, sizeof(bn_wall), BN_MAXWALLS, &n, info);
            w->numwalls = n;
        } else if (seen == &have_sprt) {
            st = read_table(&c, k_sprite, NF(k_sprite), (uint8_t *)w->sprites, sizeof(bn_sprite), BN_MAXSPRITES, &n, info);
            nspr = n;
        } else {
            st = read_table(&c, k_portal, NF(k_portal), (uint8_t *)w->portals, sizeof(bn_portal), BN_MAXPORTALS, &n, info);
            w->numportals = n;
        }
        if (st != BN_MAPIO_OK) break;
        if (bn_rbuf_left(&c) != 0) { fail_msg(info, "trailing bytes in chunk"); st = BN_MAPIO_ERR_FORMAT; break; }
    }
    if (st == BN_MAPIO_OK && (!have_head || !have_sect || !have_wall || !have_sprt)) {
        fail_msg(info, "missing required chunk (HEAD/SECT/WALL/SPRT)");
        st = BN_MAPIO_ERR_CHUNK;
    }
    if (st == BN_MAPIO_OK) st = check_structure(w, nspr, info);
    if (st == BN_MAPIO_OK && bn_world_relink_sprites(w, nspr) != 0) st = BN_MAPIO_ERR_STRUCTURE;
    if (st == BN_MAPIO_OK && bn_world_rebuild_derived(w) != 0) st = BN_MAPIO_ERR_STRUCTURE;
    if (st != BN_MAPIO_OK) { bn_world_clear(w); return st; }

    w->start.x = h.sx; w->start.y = h.sy; w->start.z = h.sz;
    w->start.ang = h.sang; w->start.sector = h.ssect;
    return BN_MAPIO_OK;
}

bn_mapio_status bn_map_read_any(bn_world *w, const void *data, size_t size, bn_mapio_info *info)
{
    if (size >= 4 && memcmp(data, "BNMP", 4) == 0) return bn_bnmap_read(w, data, size, info);
    return bn_mapv7_read(w, data, size, info);
}

/* ---- JSONL ---- */
static void dump_rec(bn_wbuf *b, const char *type, int32_t index, const field *fs, int nf, const void *rec)
{
    bn_wbuf_str(b, "{\"t\":\"");
    bn_wbuf_str(b, type);
    bn_wbuf_str(b, "\"");
    if (index >= 0) { bn_wbuf_str(b, ",\"i\":"); bn_wbuf_dec(b, index); }
    for (int k = 0; k < nf; ++k) {
        bn_wbuf_str(b, ",\"");
        bn_wbuf_str(b, fs[k].name);
        bn_wbuf_str(b, "\":");
        bn_wbuf_dec(b, get_val(rec, &fs[k]));
    }
    bn_wbuf_str(b, "}\n");
}

bn_mapio_status bn_map_dump_jsonl(const bn_world *w, bn_wbuf *out)
{
    head_rec h;
    memset(&h, 0, sizeof h);
    h.sx = w->start.x; h.sy = w->start.y; h.sz = w->start.z;
    h.sang = w->start.ang; h.ssect = w->start.sector; h.sim_hz = 60; h.units = 0;
    dump_rec(out, "head", -1, k_head, NF(k_head), &h);
    for (int32_t i = 0; i < w->numsectors; ++i) dump_rec(out, "sector", i, k_sector, NF(k_sector), &w->sectors[i]);
    for (int32_t i = 0; i < w->numwalls; ++i)   dump_rec(out, "wall", i, k_wall, NF(k_wall), &w->walls[i]);
    int32_t k = 0;
    for (int32_t i = 0; i < w->sprite_hiwater; ++i)
        if (w->sprites[i].statnum != BN_STAT_FREE) dump_rec(out, "sprite", k++, k_sprite, NF(k_sprite), &w->sprites[i]);
    for (int32_t i = 0; i < w->numportals; ++i) dump_rec(out, "portal", i, k_portal, NF(k_portal), &w->portals[i]);
    return out->failed ? BN_MAPIO_ERR_MEMORY : BN_MAPIO_OK;
}
