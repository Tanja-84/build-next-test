/*
 * bn_map_io.h — сериализация карт (ADR-0006). Спецификация формата — docs/formats/BNMAP.md.
 *
 * Все функции работают с буферами в памяти: файловый ввод-вывод — забота платформы и
 * инструментов (в браузере данные приходят из IndexedDB, fetch или drag-and-drop).
 *
 *   BNMAP  — собственный формат: чанки, поля по именам (SoA), версии, forward-compat.
 *   MAP v7 — формат Build/Duke3D (и v8 EDuke32 с той же раскладкой) для импорта/экспорта.
 *            Инструмент разработчика (ADR-0001): работает с копией игры пользователя.
 *   JSONL  — текстовый дамп для ревью и тестов (только запись).
 */
#ifndef BN_MAP_IO_H
#define BN_MAP_IO_H

#include <stddef.h>
#include "bn_world.h"
#include "core/bn_buf.h"

#define BN_BNMAP_VERSION 1u

typedef enum {
    BN_MAPIO_OK = 0,
    BN_MAPIO_ERR_FORMAT,      /* не тот формат / неподдерживаемая версия */
    BN_MAPIO_ERR_TRUNCATED,   /* данные оборваны */
    BN_MAPIO_ERR_CHUNK,       /* обязательный чанк отсутствует или повторяется */
    BN_MAPIO_ERR_FIELD,       /* тип поля не совпадает со схемой */
    BN_MAPIO_ERR_LIMITS,      /* превышены лимиты движка или формата */
    BN_MAPIO_ERR_STRUCTURE,   /* индексы вне диапазона (wallptr, point2, sectnum…) */
    BN_MAPIO_ERR_MEMORY
} bn_mapio_status;

typedef struct {
    int32_t dropped_sprites;   /* импорт v7: спрайты с неверным sectnum/statnum пропущены */
    int32_t unknown_chunks;    /* BNMAP: пропущенные неизвестные чанки */
    int32_t unknown_fields;    /* BNMAP: пропущенные неизвестные поля */
    int32_t lossy_fields;      /* экспорт v7: значения, не влезшие в формат (обрезаны) */
    char    message[96];       /* пояснение к ошибке */
} bn_mapio_info;

const char *bn_mapio_status_name(bn_mapio_status s);

/* ---- BNMAP ---- */
bn_mapio_status bn_bnmap_write(const bn_world *w, bn_wbuf *out);
/* Загрузить в w (w очищается). После успешной загрузки производные данные пересчитаны. */
bn_mapio_status bn_bnmap_read(bn_world *w, const void *data, size_t size, bn_mapio_info *info);

/* ---- MAP v7/v8 (Build) ---- */
bn_mapio_status bn_mapv7_read(bn_world *w, const void *data, size_t size, bn_mapio_info *info);
bn_mapio_status bn_mapv7_write(const bn_world *w, bn_wbuf *out, bn_mapio_info *info);

/* ---- автоопределение: BNMAP или MAP v7/v8 ---- */
bn_mapio_status bn_map_read_any(bn_world *w, const void *data, size_t size, bn_mapio_info *info);

/* ---- текстовый дамп JSON Lines (детерминированный, только целые) ---- */
bn_mapio_status bn_map_dump_jsonl(const bn_world *w, bn_wbuf *out);

#endif /* BN_MAP_IO_H */
