/*
 * test_mapio.c — BNMAP, MAP v7 и JSONL: обратимость, совместимость, устойчивость к
 * повреждённым данным, эталонные хэши (native = wasm).
 */
#include "bn_test.h"
#include <stdlib.h>
#include <string.h>
#include "world/bn_world.h"
#include "world/bn_geom.h"
#include "world/bn_map_io.h"
#include "world/bn_map_validate.h"
#include "world/bn_testmaps.h"
#include "core/bn_hash.h"
#include "core/bn_rng.h"

#define BN_TESTBED_BNMAP_FNV UINT64_C(0x2539a45cb3f05008)
#define BN_TESTBED_JSONL_FNV UINT64_C(0x202f56792ca86a2c)
#define BN_GRID24_BNMAP_FNV  UINT64_C(0x39358d246c2c440b)

static uint64_t hash_buf(const bn_wbuf *b) { return bn_hash_bytes(BN_HASH_INIT, b->data, b->size); }

static int same_buf(const bn_wbuf *a, const bn_wbuf *b)
{
    return a->size == b->size && (a->size == 0 || memcmp(a->data, b->data, a->size) == 0);
}

static void test_bnmap_roundtrip(bn_world *w, bn_world *w2, bn_testmap_id id, int32_t param, uint64_t golden, const char *name)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, id, param), 0);
    bn_wbuf a, b, ja, jb;
    bn_wbuf_init(&a); bn_wbuf_init(&b); bn_wbuf_init(&ja); bn_wbuf_init(&jb);
    BN_CHECK_EQ_I64(bn_bnmap_write(w, &a), BN_MAPIO_OK);
    bn_mapio_info info;
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size, &info), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(bn_bnmap_write(w2, &b), BN_MAPIO_OK);
    BN_CHECK(same_buf(&a, &b));                               /* write(read(write(m))) == write(m) */
    BN_CHECK_EQ_I64(bn_map_dump_jsonl(w, &ja), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(bn_map_dump_jsonl(w2, &jb), BN_MAPIO_OK);
    BN_CHECK(same_buf(&ja, &jb));                             /* критерий приёмки M1 */
    bn_val_report r;
    BN_CHECK_EQ_I64(bn_map_validate(w2, &r), 0);
    BN_CHECK_EQ_I64(r.warnings, 0);
    BN_CHECK_EQ_I64(bn_world_check_lists(w2), 0);
    printf("%s: bnmap %zu bytes FNV=0x%016llx, jsonl %zu bytes FNV=0x%016llx\n", name, a.size,
           (unsigned long long)hash_buf(&a), ja.size, (unsigned long long)hash_buf(&ja));
    if (golden) BN_CHECK_EQ_U64(hash_buf(&a), golden);
    if (id == BN_TESTMAP_TESTBED) BN_CHECK_EQ_U64(hash_buf(&ja), BN_TESTBED_JSONL_FNV);
    bn_wbuf_free(&a); bn_wbuf_free(&b); bn_wbuf_free(&ja); bn_wbuf_free(&jb);
}

static void test_sprite_compaction_and_owner(bn_world *w, bn_world *w2)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    /* дыра в индексах: удаляем спрайт 1; owner спрайта 4 указывает на 3 → после сжатия на 2 */
    w->sprites[4].owner = 3;
    w->sprites[5].owner = 1;                   /* владелец удалён → -1 */
    BN_CHECK_EQ_I64(bn_sprite_delete(w, 1), 0);
    bn_wbuf a;
    bn_wbuf_init(&a);
    BN_CHECK_EQ_I64(bn_bnmap_write(w, &a), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size, NULL), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(w2->sprites_used, 5);
    BN_CHECK_EQ_I64(w2->sprites[2].x, w->sprites[3].x);
    BN_CHECK_EQ_I64(w2->sprites[3].owner, 2);
    BN_CHECK_EQ_I64(w2->sprites[4].owner, -1);
    bn_wbuf_free(&a);
}

/* Подменить в буфере BNMAP чанк/поле, чтобы проверить совместимость. */
static void test_forward_compat(bn_world *w, bn_world *w2)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    bn_wbuf a;
    bn_wbuf_init(&a);
    BN_CHECK_EQ_I64(bn_bnmap_write(w, &a), BN_MAPIO_OK);
    /* неизвестный чанк в конце пропускается */
    bn_wbuf_bytes(&a, "ZZZZ", 4);
    bn_wbuf_u32(&a, 3);
    bn_wbuf_bytes(&a, "abc", 3);
    bn_mapio_info info;
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size, &info), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(info.unknown_chunks, 1);
    /* переименуем поле "visibility" сектора: старый файл без поля → значение по умолчанию */
    size_t n = a.size;
    int renamed = 0;
    for (size_t i = 0; i + 10 <= n; ++i)
        if (!memcmp(a.data + i, "visibility", 10)) { memcpy(a.data + i, "visibilitX", 10); renamed = 1; break; }
    BN_CHECK(renamed);
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size, &info), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(info.unknown_fields, 1);
    BN_CHECK_EQ_I64(w2->sectors[4].visibility, 0);            /* в testbed у C было 16 */
    BN_CHECK_EQ_I64(w->sectors[4].visibility, 16);
    bn_wbuf_free(&a);
}

static void test_rejects_bad_input(bn_world *w, bn_world *w2)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    bn_wbuf a;
    bn_wbuf_init(&a);
    BN_CHECK_EQ_I64(bn_bnmap_write(w, &a), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, 3, NULL), BN_MAPIO_ERR_FORMAT);
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size - 1, NULL), BN_MAPIO_ERR_TRUNCATED);
    BN_CHECK_EQ_I64(w2->numsectors, 0);                       /* при ошибке мир пуст */
    a.data[0] = 'X';
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size, NULL), BN_MAPIO_ERR_FORMAT);
    a.data[0] = 'B';
    a.data[4] = 2;                                            /* версия 2 */
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size, NULL), BN_MAPIO_ERR_FORMAT);
    a.data[4] = 1;
    BN_CHECK_EQ_I64(bn_bnmap_read(w2, a.data, a.size, NULL), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(bn_mapv7_read(w2, a.data, a.size, NULL), BN_MAPIO_ERR_FORMAT);
    bn_wbuf_free(&a);
}

static void test_fuzz_no_crash(bn_world *w, bn_world *w2)
{
    /* Случайные порчи байтов: загрузчики не должны падать (ASan/UBSan в native-debug),
     * а при успехе карта обязана пройти структурные проверки (иначе списки и геометрия опасны). */
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    bn_wbuf bn, v7;
    bn_wbuf_init(&bn); bn_wbuf_init(&v7);
    BN_CHECK_EQ_I64(bn_bnmap_write(w, &bn), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(bn_mapv7_write(w, &v7, NULL), BN_MAPIO_OK);
    bn_rng r;
    bn_rng_seed(&r, 2026u, 28u);
    int32_t loaded = 0, bad_lists = 0;
    for (int iter = 0; iter < 600; ++iter) {
        const bn_wbuf *src = (iter & 1) ? &v7 : &bn;
        uint8_t *copy = (uint8_t *)malloc(src->size);
        if (!copy) { BN_CHECK(0); break; }
        memcpy(copy, src->data, src->size);
        int nmut = 1 + (int)bn_rng_below(&r, 6);
        for (int k = 0; k < nmut; ++k) copy[bn_rng_below(&r, (uint32_t)src->size)] = (uint8_t)bn_rng_u32(&r);
        size_t len = (iter % 7 == 0) ? bn_rng_below(&r, (uint32_t)src->size) : src->size;
        if (bn_map_read_any(w2, copy, len, NULL) == BN_MAPIO_OK) {
            loaded++;
            bad_lists += bn_world_check_lists(w2) != 0;
            bn_val_report rep;
            (void)bn_map_validate(w2, &rep);                 /* не падает на «принятом мусоре» */
            for (int k = 0; k < 20; ++k) (void)bn_updatesector(w2, (bn_coord)bn_rng_range(&r, -9000, 9000), (bn_coord)bn_rng_range(&r, -9000, 9000), -1);
        }
        free(copy);
    }
    printf("fuzz: %d of 600 mutated maps loaded\n", (int)loaded);
    BN_CHECK_EQ_I64(bad_lists, 0);
    bn_wbuf_free(&bn); bn_wbuf_free(&v7);
}

static void test_mapv7_roundtrip(bn_world *w, bn_world *w2)
{
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_TESTBED, 0), 0);
    bn_wbuf a, b;
    bn_wbuf_init(&a); bn_wbuf_init(&b);
    bn_mapio_info info;
    BN_CHECK_EQ_I64(bn_mapv7_write(w, &a, &info), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(info.lossy_fields, 0);
    /* размер = 20 + 2 + 40·S + 2 + 32·W + 2 + 44·P */
    BN_CHECK_EQ_I64(a.size, 26 + 40 * w->numsectors + 32 * w->numwalls + 44 * w->sprites_used);
    BN_CHECK_EQ_I64(a.data[0], 7);
    BN_CHECK_EQ_I64(bn_mapv7_read(w2, a.data, a.size, &info), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(info.dropped_sprites, 0);
    BN_CHECK_EQ_I64(bn_mapv7_write(w2, &b, NULL), BN_MAPIO_OK);
    BN_CHECK(same_buf(&a, &b));
    /* без потерь для тестовой карты: JSONL до и после совпадает */
    bn_wbuf ja, jb;
    bn_wbuf_init(&ja); bn_wbuf_init(&jb);
    bn_map_dump_jsonl(w, &ja);
    bn_map_dump_jsonl(w2, &jb);
    BN_CHECK(same_buf(&ja, &jb));
    /* углы: Build 512 ↔ 90° */
    BN_CHECK_EQ_U64(w2->sprites[0].ang, BN_ANG_90);
    /* потери честно считаются: дробный panning */
    w->walls[0].xpan = 0x0180;
    bn_wbuf c;
    bn_wbuf_init(&c);
    BN_CHECK_EQ_I64(bn_mapv7_write(w, &c, &info), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(info.lossy_fields, 1);
    /* большие карты: v8, и отказ сверх лимитов v8 */
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_GRID, 40), 0);       /* 1600 секторов > 1024 */
    bn_wbuf d;
    bn_wbuf_init(&d);
    BN_CHECK_EQ_I64(bn_mapv7_write(w, &d, NULL), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(d.data[0], 8);
    BN_CHECK_EQ_I64(bn_mapv7_read(w2, d.data, d.size, NULL), BN_MAPIO_OK);
    BN_CHECK_EQ_I64(w2->numsectors, 1600);
    BN_CHECK_EQ_I64(bn_testmap_build(w, BN_TESTMAP_GRID, 70), 0);       /* 4900 > 4096 */
    bn_wbuf e;
    bn_wbuf_init(&e);
    BN_CHECK_EQ_I64(bn_mapv7_write(w, &e, NULL), BN_MAPIO_ERR_LIMITS);
    bn_wbuf_free(&a); bn_wbuf_free(&b); bn_wbuf_free(&c); bn_wbuf_free(&d); bn_wbuf_free(&e);
    bn_wbuf_free(&ja); bn_wbuf_free(&jb);
}

int main(void)
{
    bn_world *w = bn_world_create(), *w2 = bn_world_create();
    BN_CHECK(w && w2);
    if (!w || !w2) BN_TEST_MAIN_END();
    test_bnmap_roundtrip(w, w2, BN_TESTMAP_TESTBED, 0, BN_TESTBED_BNMAP_FNV, "testbed");
    test_bnmap_roundtrip(w, w2, BN_TESTMAP_OVERLAP, 0, 0, "overlap");
    test_bnmap_roundtrip(w, w2, BN_TESTMAP_GRID, 24, BN_GRID24_BNMAP_FNV, "grid:24");
    test_bnmap_roundtrip(w, w2, BN_TESTMAP_SHOWCASE, 0, 0, "showcase");
    test_sprite_compaction_and_owner(w, w2);
    test_forward_compat(w, w2);
    test_rejects_bad_input(w, w2);
    test_mapv7_roundtrip(w, w2);
    test_fuzz_no_crash(w, w2);
    bn_world_destroy(w);
    bn_world_destroy(w2);
    BN_TEST_MAIN_END();
}
