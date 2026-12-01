/*
 * bn_buf.h — буферы байтов для сериализации (BNMAP, MAP v7, позже сохранения и сеть).
 *
 * Все форматы little-endian и читаются и пишутся побайтно, без memcpy структур.
 * Поэтому порядок байтов и выравнивание платформы на результат не влияют
 * (native = wasm). Ошибки «залипают»: после первой ошибки failed = 1, чтения возвращают 0,
 * записи игнорируются. Проверять failed достаточно в конце.
 */
#ifndef BN_BUF_H
#define BN_BUF_H

#include <stddef.h>
#include <stdint.h>

/* ---- запись (растущий буфер) ---- */
typedef struct {
    uint8_t *data;
    size_t   size;
    size_t   cap;
    int      failed;
} bn_wbuf;

void bn_wbuf_init(bn_wbuf *b);
void bn_wbuf_free(bn_wbuf *b);
void bn_wbuf_bytes(bn_wbuf *b, const void *p, size_t n);
void bn_wbuf_u8(bn_wbuf *b, uint8_t v);
void bn_wbuf_u16(bn_wbuf *b, uint16_t v);
void bn_wbuf_u32(bn_wbuf *b, uint32_t v);
void bn_wbuf_i16(bn_wbuf *b, int16_t v);
void bn_wbuf_i32(bn_wbuf *b, int32_t v);
/* Перезаписать u32 по смещению (размер чанка после записи содержимого). */
void bn_wbuf_patch_u32(bn_wbuf *b, size_t at, uint32_t v);
/* Текст: строка и целые числа в десятичном виде (для JSONL-дампа). */
void bn_wbuf_str(bn_wbuf *b, const char *s);
void bn_wbuf_dec(bn_wbuf *b, int64_t v);

/* ---- чтение ---- */
typedef struct {
    const uint8_t *data;
    size_t         size;
    size_t         pos;
    int            failed;
} bn_rbuf;

void     bn_rbuf_init(bn_rbuf *b, const void *data, size_t size);
size_t   bn_rbuf_left(const bn_rbuf *b);
int      bn_rbuf_bytes(bn_rbuf *b, void *out, size_t n);
int      bn_rbuf_skip(bn_rbuf *b, size_t n);
uint8_t  bn_rbuf_u8(bn_rbuf *b);
uint16_t bn_rbuf_u16(bn_rbuf *b);
uint32_t bn_rbuf_u32(bn_rbuf *b);
int16_t  bn_rbuf_i16(bn_rbuf *b);
int32_t  bn_rbuf_i32(bn_rbuf *b);
int8_t   bn_rbuf_i8(bn_rbuf *b);

#endif /* BN_BUF_H */
