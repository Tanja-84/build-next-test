/*
 * bn_player.h — игрок (M4, spec v2 §7 M4). Часть состояния симуляции: целые числа,
 * никакого float, ввод — только bn_input за тик (ADR-0002, ADR-0007).
 *
 * Параметры заданы «в секунду» (bn_player_params: единицы XY в секунду, Z-единицы,
 * ускорения в секунду²) и один раз переводятся в «за тик» (bn_player_tuning, Q8) при
 * создании: менять частоту тика или подбирать управление можно, не трогая формулы.
 *
 * Тик игрока: поворот и наклон взгляда — из ввода; рост (стоя/сидя, встать нельзя под
 * низким потолком); желаемая скорость из fvel/svel; разгон и трение (в воздухе — слабее);
 * bn_clipmove по XY со скольжением и ступеньками; bn_getzrange; гравитация, прыжок,
 * плавание (сектор с lotag BN_LOTAG_WATER), джетпак; прилипание к полу на спуске;
 * плавная камера при подъёме на ступеньку (view_dz, затухает).
 */
#ifndef BN_PLAYER_H
#define BN_PLAYER_H

#include <stdint.h>
#include "bn_input.h"
#include "core/bn_angle.h"
#include "world/bn_world.h"

#define BN_LOTAG_WATER 2            /* сектор под водой (как lotag 2 в Duke3D) */

/* Кнопки bn_input.buttons */
#define BN_BTN_JUMP     (1u << 0)
#define BN_BTN_CROUCH   (1u << 1)
#define BN_BTN_RUN      (1u << 2)
#define BN_BTN_USE      (1u << 3)
#define BN_BTN_JETPACK  (1u << 4)   /* по нажатию: включить или выключить */
#define BN_BTN_FIRE     (1u << 5)
#define BN_INPUT_MAX    127         /* |fvel|, |svel| для полной скорости */

/* Флаги состояния */
#define BN_PL_ON_GROUND (1u << 0)
#define BN_PL_CROUCH    (1u << 1)
#define BN_PL_JETPACK   (1u << 2)
#define BN_PL_IN_WATER  (1u << 3)

typedef struct {
    int32_t radius;           /* единицы XY */
    int32_t stand_height;     /* рост стоя, Z-единицы */
    int32_t crouch_height;
    int32_t stand_eye;        /* глаза над ногами, Z-единицы */
    int32_t crouch_eye;
    int32_t step;             /* наибольшая ступенька, Z-единицы */
    int32_t walk_speed;       /* единиц XY в секунду */
    int32_t run_speed;
    int32_t crouch_speed;
    int32_t swim_speed;
    int32_t ground_accel;     /* единиц XY в секунду² (разгон и торможение на земле) */
    int32_t air_accel;
    int32_t water_accel;
    int32_t gravity;          /* Z-единиц в секунду² */
    int32_t water_gravity;
    int32_t jump_speed;       /* Z-единиц в секунду (вверх) */
    int32_t swim_up_speed;
    int32_t jetpack_speed;
    int32_t max_fall_speed;
    int32_t crouch_rate;      /* скорость смены роста, Z-единиц в секунду */
} bn_player_params;

/* Значения по умолчанию (масштаб тестовых карт: проёмы 256, комнаты 1024 в высоту). */
void bn_player_params_default(bn_player_params *p);

/* Те же параметры «за тик» в Q8 (для XY — единицы Q8 за тик, для Z — Z-единицы Q8). */
typedef struct {
    int32_t radius, stand_height, crouch_height, stand_eye, crouch_eye, step;
    int64_t walk, run, crouch, swim;              /* скорость, Q8 за тик */
    int64_t ground_accel, air_accel, water_accel; /* Q8 за тик² */
    int64_t gravity, water_gravity;               /* Z Q8 за тик² */
    int64_t jump, swim_up, jetpack, max_fall;     /* Z Q8 за тик */
    int32_t crouch_rate;                          /* Z за тик */
} bn_player_tuning;

void bn_player_tune(bn_player_tuning *t, const bn_player_params *p, int32_t tick_hz);

typedef struct {
    int64_t  x_q8, y_q8;      /* центр, Q8 единиц XY */
    int64_t  z_q8;            /* ноги, Q8 Z-единиц */
    int64_t  vx_q8, vy_q8;    /* скорость, Q8 за тик */
    int64_t  vz_q8;           /* Q8 Z за тик, + вниз */
    bn_angle ang;
    int32_t  horiz;
    int32_t  sector;
    int32_t  height;          /* текущий рост, Z */
    int32_t  eye;             /* глаза над ногами, Z */
    int32_t  view_dz;         /* плавная камера после ступеньки, Z (затухает) */
    uint32_t flags;           /* BN_PL_* */
    uint32_t prev_buttons;
    uint32_t teleports;       /* счётчик телепортов: рендер сбрасывает интерполяцию */
    int32_t  use_wall, use_sector, use_sprite;   /* что нашёл neartag по USE (−1 — ничего) */
    int32_t  body;            /* M5: спрайт тела игрока (отсечение его не учитывает), −1 */
} bn_player;

/* Поставить игрока в точку (ноги на пол), сбросить скорость, увеличить teleports. */
void bn_player_spawn(bn_player *pl, const bn_world *w, const bn_player_tuning *t,
                     bn_coord x, bn_coord y, int32_t sector, bn_angle ang);

/* Один тик игрока. */
void bn_player_tick(bn_player *pl, const bn_world *w, const bn_player_tuning *t, const bn_input *in);

/* Глаза игрока (Z) для камеры: ноги − eye + view_dz. */
static inline int32_t bn_player_eye_z(const bn_player *pl)
{
    return (int32_t)(pl->z_q8 >> 8) - pl->eye + pl->view_dz;
}

uint64_t bn_player_hash(uint64_t h, const bn_player *pl);

#endif /* BN_PLAYER_H */
