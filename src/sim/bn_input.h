/*
 * bn_input.h — ввод одного игрока за один тик (ADR-0007).
 * По образцу Duke3D input{avel, horz, fvel, svel, bits}: это единственное, что
 * передаётся по сети в lockstep и записывается в демо.
 */
#ifndef BN_INPUT_H
#define BN_INPUT_H

#include <stdint.h>

#define BN_MAX_PLAYERS 8

typedef struct {
    int16_t  fvel;      /* вперёд/назад */
    int16_t  svel;      /* вбок */
    uint16_t ang;       /* абсолютный угол взгляда, квантованный до 16 бит (ADR-0004) */
    int16_t  horiz;     /* наклон взгляда (Y-shearing) */
    uint32_t buttons;   /* битовая маска действий */
} bn_input;

#endif /* BN_INPUT_H */
