/*
 * bn_interp.h — реестр интерполяции (M4, spec v2 §7 M4; как setinterpolation() в Duke3D,
 * реализация своя). Рендер рисует состояние между двумя тиками: для каждого
 * зарегистрированного поля хранятся значения до и после последнего тика, кадр берёт
 * prev + (cur − prev)·alpha. Телепорт (и любой «скачок») сбрасывает запись: prev = cur,
 * иначе камера «пролетела» бы через стены.
 *
 * Реестр — состояние рендера, не симуляции: он только читает поля по указателям.
 */
#ifndef BN_INTERP_H
#define BN_INTERP_H

#include <stdint.h>

#define BN_INTERP_MAX 2048

typedef struct {
    int64_t *p64;
    int32_t *p32;
    int64_t  prev, cur;
} bn_interp_entry;

typedef struct {
    int32_t         n;
    bn_interp_entry e[BN_INTERP_MAX];
} bn_interp;

void    bn_interp_clear(bn_interp *ip);
int32_t bn_interp_add64(bn_interp *ip, int64_t *p);       /* индекс или −1 */
int32_t bn_interp_add32(bn_interp *ip, int32_t *p);
void    bn_interp_before_tick(bn_interp *ip);             /* prev = текущее значение */
void    bn_interp_after_tick(bn_interp *ip);              /* cur = текущее значение */
void    bn_interp_reset(bn_interp *ip, int32_t idx);       /* prev = cur = текущее (скачок) */
int64_t bn_interp_value(const bn_interp *ip, int32_t idx, int32_t alpha_q16);

#endif /* BN_INTERP_H */
