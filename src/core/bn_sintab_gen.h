/*
 * bn_sintab_gen.h — целочисленный генератор таблицы синусов (ADR-0004).
 *
 * Используется в двух местах:
 *   - tools/sintab_gen при сборке пишет таблицу в build/.../gen/bn_sintab_data.c;
 *   - tests/unit/test_angle.c проверяет, что вкомпилированная таблица совпадает
 *     с повторной генерацией и с контрольным хэшем (native = wasm).
 */
#ifndef BN_SINTAB_GEN_H
#define BN_SINTAB_GEN_H

#include <stdint.h>

/* Заполняет out[0..16384] значениями sin(2π·i/16384) в Q30.
 * Без float и libm: ряд Тейлора в Q30 на первом октанте и точная симметрия. */
void bn_sintab_generate(int32_t out[16385]);

#endif /* BN_SINTAB_GEN_H */
