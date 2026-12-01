/*
 * sw8_tilepack.c — пакеты тайлов BNTILES (формат — docs/formats/BNTILES.md, M6).
 *
 * Little-endian, побайтно (bn_buf): "BNTILES\0", u32 версия (1), u32 first, u32 count,
 * u32 флаги (0); count заголовков по 8 байт (wlog, hlog, flags u16, xoff, yoff, present,
 * резерв); пиксели присутствующих тайлов подряд, по столбцам, как в наборе; в конце u64 —
 * FNV-1a всего предыдущего (повреждённый файл не загружается).
 *
 * Загрузка «всё или ничего»: сначала полная проверка, потом замена тайлов. Код целочисленный
 * (проверяется sim_purity): одинаковые тайлы — одинаковый кадр на native и wasm.
 */
#include "sw8_tiles.h"
#include "core/bn_hash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PACK_VERSION 1u
#define HEADER_BYTES 24u
#define ENTRY_BYTES  8u
#define KNOWN_FLAGS  (BN_TILE_ROT5 | BN_TILE_MIRROR | BN_TILE_MASKED | BN_TILE_ROT8)

static const uint8_t k_magic[8] = { 'B', 'N', 'T', 'I', 'L', 'E', 'S', 0 };

/* ошибка: текст в err, выход с −1 (формат — литерал, его проверяет компилятор) */
#define FAIL(...) do { if (err && errlen) snprintf(err, errlen, __VA_ARGS__); return -1; } while (0)

typedef struct { uint8_t wlog, hlog, present; uint16_t flags; int8_t xoff, yoff; } entry;

int bn_tileset_load_pack(bn_tileset *ts, const void *data, size_t size, char *err, size_t errlen)
{
    const uint8_t *bytes = (const uint8_t *)data;
    if (err && errlen) err[0] = '\0';
    if (size < HEADER_BYTES + 8 || memcmp(bytes, k_magic, 8) != 0) FAIL("not a BNTILES pack");
    uint64_t want = 0;
    for (int i = 7; i >= 0; --i) want = (want << 8) | bytes[size - 8 + (size_t)i];
    if (bn_hash_bytes(BN_HASH_INIT, bytes, size - 8) != want) FAIL("checksum mismatch: the pack is damaged");
    bn_rbuf b;
    bn_rbuf_init(&b, bytes, size - 8);
    bn_rbuf_skip(&b, 8);
    const uint32_t version = bn_rbuf_u32(&b), first = bn_rbuf_u32(&b), count = bn_rbuf_u32(&b), flags = bn_rbuf_u32(&b);
    if (version != PACK_VERSION) FAIL("unsupported BNTILES version %ld", (long)version);
    if (flags != 0) FAIL("unknown pack flags 0x%lx", (long)flags);
    if (count == 0 || first >= BN_TILES_MAX || count > BN_TILES_MAX - first)
        FAIL("tile range %ld..+%ld is outside 0..4095", (long)first, (long)count);
    if (ts->npacks >= BN_TILE_PACKS_MAX) FAIL("too many packs (max %ld)", (long)BN_TILE_PACKS_MAX);
    if (bn_rbuf_left(&b) < (size_t)count * ENTRY_BYTES) FAIL("truncated tile table");

    entry *e = (entry *)calloc(count, sizeof *e);
    if (!e) FAIL("out of memory");
    size_t total = 0;
    const int32_t end = (int32_t)(first + count), new_count = end > ts->count ? end : ts->count;
    for (uint32_t i = 0; i < count; ++i) {
        e[i].wlog = bn_rbuf_u8(&b);
        e[i].hlog = bn_rbuf_u8(&b);
        e[i].flags = bn_rbuf_u16(&b);
        e[i].xoff = bn_rbuf_i8(&b);
        e[i].yoff = bn_rbuf_i8(&b);
        e[i].present = bn_rbuf_u8(&b);
        const uint8_t reserved = bn_rbuf_u8(&b);
        const long pic = (long)(first + i);
        if (e[i].present > 1 || reserved != 0) { free(e); FAIL("tile %ld: bad entry", pic); }
        if (!e[i].present) continue;
        if (e[i].wlog > BN_TILE_LOG_MAX || e[i].hlog > BN_TILE_LOG_MAX) { free(e); FAIL("tile %ld: side over 1024", pic); }
        const long fl = (long)e[i].flags;
        if (fl & ~(long)KNOWN_FLAGS) { free(e); FAIL("tile %ld: unknown flags 0x%lx", pic, fl); }
        const int32_t frames = (e[i].flags & BN_TILE_ROT8) ? 8 : (e[i].flags & BN_TILE_ROT5) ? 5 : 1;
        if ((int32_t)(first + i) + frames > new_count) { free(e); FAIL("tile %ld: rotation frames run past the last tile", pic); }
        total += (size_t)1 << (e[i].wlog + e[i].hlog);
    }
    if (b.failed || bn_rbuf_left(&b) != total) { free(e); FAIL("pixel data size mismatch"); }
    uint8_t *store = (uint8_t *)malloc(total ? total : 1);
    if (!store) { free(e); FAIL("out of memory"); }
    bn_rbuf_bytes(&b, store, total);

    /* применить: пропуски — «нет арта» (тайл тестовой буквы F набора до пакета; в пустом наборе — пусто) */
    bn_tile missing;
    memset(&missing, 0, sizeof missing);
    if (ts->count > BN_PIC_TEST_F) missing = ts->tiles[BN_PIC_TEST_F];
    for (int32_t i = ts->count; i < (int32_t)first; ++i) ts->tiles[i] = missing;
    size_t at = 0;
    for (uint32_t i = 0; i < count; ++i) {
        bn_tile *t = &ts->tiles[first + i];
        if (!e[i].present) {
            if ((int32_t)(first + i) >= ts->count) *t = missing;
            continue;
        }
        t->wlog = e[i].wlog;
        t->hlog = e[i].hlog;
        t->flags = e[i].flags;
        t->xoff = e[i].xoff;
        t->yoff = e[i].yoff;
        t->data = store + at;
        at += (size_t)1 << (e[i].wlog + e[i].hlog);
    }
    ts->count = new_count;
    ts->packs[ts->npacks++] = store;
    free(e);
    return 0;
}

int bn_tilepack_write(const bn_tile *tiles, int32_t first, int32_t count, bn_wbuf *out)
{
    if (first < 0 || count <= 0 || first >= BN_TILES_MAX || count > BN_TILES_MAX - first) return -1;
    const size_t start = out->size;
    bn_wbuf_bytes(out, k_magic, 8);
    bn_wbuf_u32(out, PACK_VERSION);
    bn_wbuf_u32(out, (uint32_t)first);
    bn_wbuf_u32(out, (uint32_t)count);
    bn_wbuf_u32(out, 0);
    for (int32_t i = 0; i < count; ++i) {
        const bn_tile *t = &tiles[i];
        const int present = t->data != NULL;
        if (present && (t->wlog > BN_TILE_LOG_MAX || t->hlog > BN_TILE_LOG_MAX || (t->flags & ~KNOWN_FLAGS))) return -1;
        bn_wbuf_u8(out, present ? t->wlog : 0);
        bn_wbuf_u8(out, present ? t->hlog : 0);
        bn_wbuf_u16(out, present ? t->flags : 0);
        bn_wbuf_u8(out, (uint8_t)(present ? t->xoff : 0));
        bn_wbuf_u8(out, (uint8_t)(present ? t->yoff : 0));
        bn_wbuf_u8(out, (uint8_t)present);
        bn_wbuf_u8(out, 0);
    }
    for (int32_t i = 0; i < count; ++i)
        if (tiles[i].data) bn_wbuf_bytes(out, tiles[i].data, (size_t)1 << (tiles[i].wlog + tiles[i].hlog));
    if (out->failed) return -1;
    const uint64_t h = bn_hash_bytes(BN_HASH_INIT, out->data + start, out->size - start);
    bn_wbuf_u32(out, (uint32_t)h);
    bn_wbuf_u32(out, (uint32_t)(h >> 32));
    return out->failed ? -1 : 0;
}
