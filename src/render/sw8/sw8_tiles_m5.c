/*
 * sw8_tiles_m5.c — процедурные тайлы боя M5 (номера 40…97, world/bn_pics.h): пехотинец и
 * дрон (8 направлений через ROT5: шаг, выстрел; боль, смерть), снаряды, взрыв, обломок,
 * предметы, оружие в руках для HUD. До своего художественного набора (M6) — простые формы
 * в цветах базовой палитры; всё детерминированно (одинаково на native и wasm).
 *
 * Координаты тайла: u — слева направо, v — сверху вниз; спрайт стоит нижним краем на полу.
 */
#include "sw8_tiles_internal.h"
#include "core/bn_fixed.h"

#define P(ramp, s) bn_pal_index(BN_RAMP_##ramp, (s))
#define T  BN_PAL_TRANSPARENT
#define FB(k) ((uint8_t)(BN_PAL_FULLBRIGHT + (k)))
#define sq bn_tl_sq
#define hash2 bn_tl_hash2

static int ell(int32_t u, int32_t v, int32_t cu, int32_t cv, int32_t rx, int32_t ry)
{
    return sq(u - cu) * sq(ry) + sq(v - cv) * sq(rx) <= sq(rx) * sq(ry);
}
static int box(int32_t u, int32_t v, int32_t u0, int32_t v0, int32_t u1, int32_t v1)
{
    return u >= u0 && u < u1 && v >= v0 && v < v1;
}
static int32_t clampi(int32_t x, int32_t lo, int32_t hi) { return x < lo ? lo : (x > hi ? hi : x); }

/* ---- пехотинец 64×64: f — направление 0 (анфас) … 4 (спина), pose: 0/1 шаг, 2 выстрел ---- */

static uint8_t trooper(int32_t f, int32_t pose, int32_t u, int32_t v)
{
    static const int32_t half[5] = { 9, 8, 6, 8, 9 };
    static const int32_t hoff[5] = { 0, 2, 3, 1, 0 };
    const int32_t hw = half[f];
    /* вспышка выстрела — поверх всего */
    if (pose == 2) {
        static const int32_t fu[5] = { 32, 48, 58, 49, 44 }, fv[5] = { 29, 28, 27, 27, 25 }, fr[5] = { 6, 5, 5, 4, 3 };
        const int32_t d2 = sq(u - fu[f]) + sq(v - fv[f]);
        if (d2 <= sq(fr[f] / 2 + 1)) return FB(0);
        if (d2 <= sq(fr[f])) return FB(1);
        if (d2 <= sq(fr[f] + 2) && ((u + v) & 1)) return FB(2);
    }
    /* шлем и визор */
    const int32_t hc = 32 + hoff[f];
    if (ell(u, v, hc, 9, 6, 7)) {
        if (f <= 2) {
            static const int32_t vu0[3] = { 28, 31, 34 }, vu1[3] = { 37, 38, 39 };
            if (v >= 8 && v < 11 && u >= vu0[f] && u < vu1[f]) return FB(3);
        }
        return P(KHAKI, 7 - (u > hc + 2) * 2 + (v < 5));
    }
    /* оружие */
    switch (f) {
    case 0:
        if (sq(u - 32) + sq(v - 29) <= 4) return P(GRAY, 1);
        if (box(u, v, 29, 26, 36, 34)) return P(METAL, 4);
        break;
    case 1: if (box(u, v, 34, 26, 47, 30)) return P(METAL, 4 + (v == 26)); break;
    case 2:
        if (box(u, v, 36, 25, 57, 29)) return P(METAL, 4 + (v == 25) * 3);
        if (box(u, v, 33, 21, 41, 30)) return P(KHAKI, 6);          /* рука вперёд */
        break;
    case 3: if (box(u, v, 39, 26, 49, 29)) return P(METAL, 3); break;
    default: if (box(u, v, 40, 24, 44, 27)) return P(METAL, 3); break;
    }
    /* ранец сзади */
    if (f >= 3 && box(u, v, 32 - 6 + (f == 3) * -2, 19, 32 + 6 + (f == 3) * -2, 35)) return P(GREEN, 4 + (u & 1));
    /* руки по бокам (кроме профиля) */
    if (f != 2 && (box(u, v, 32 - hw - 4, 18, 32 - hw, 34) || box(u, v, 32 + hw, 18, 32 + hw + 4, 34)))
        return P(KHAKI, 6 - (u > 32) * 2);
    /* корпус и ремень */
    if (box(u, v, 32 - hw, 17, 32 + hw, 40)) {
        if (v >= 37) return P(WOOD, 4);
        if (f <= 1 && box(u, v, 30, 20, 34, 34)) return P(GREEN, 7);  /* нагрудник */
        return P(KHAKI, 9 - (u - (32 - hw)) * 4 / (2 * hw) - (v > 30));
    }
    /* ноги: шаг — одна короче (поднята) */
    const int32_t left_end = pose == 1 ? 58 : 62, right_end = pose == 0 ? 58 : 62;
    int32_t lu0 = 32 - hw + 1, lu1 = 31, ru0 = 33, ru1 = 32 + hw - 1;
    if (f == 2) { lu0 = 27 + (pose == 0) * 3; lu1 = lu0 + 6; ru0 = 31 - (pose == 0) * 3; ru1 = ru0 + 6; }
    if (box(u, v, lu0, 40, lu1, left_end + 1)) return v > left_end - 4 ? P(GRAY, 3) : P(KHAKI, 5);
    if (box(u, v, ru0, 40, ru1, right_end + 1)) return v > right_end - 4 ? P(GRAY, 2) : P(KHAKI, 4);
    return T;
}

/* Поворот кадра вокруг нижней середины (падение): cs, sn — ×256. */
static uint8_t trooper_rot(int32_t f, int32_t u, int32_t v, int32_t cs, int32_t sn, int32_t squash)
{
    const int32_t du = u - 32, dv = v - 63;
    int32_t su = 32 + (du * cs + dv * sn) / 256, sv = 63 + (-du * sn + dv * cs) / 256;
    if (squash) sv = 63 - (63 - sv) * 3 / 2;
    if (su < 0 || su > 63 || sv < 0 || sv > 63) return T;
    return trooper(f, 0, su, sv);
}

#define TROOPER_FN(name, f, pose) static uint8_t name(int32_t u, int32_t v) { return trooper(f, pose, u, v); }
TROOPER_FN(t_tw_a0, 0, 0) TROOPER_FN(t_tw_a1, 1, 0) TROOPER_FN(t_tw_a2, 2, 0) TROOPER_FN(t_tw_a3, 3, 0) TROOPER_FN(t_tw_a4, 4, 0)
TROOPER_FN(t_tw_b0, 0, 1) TROOPER_FN(t_tw_b1, 1, 1) TROOPER_FN(t_tw_b2, 2, 1) TROOPER_FN(t_tw_b3, 3, 1) TROOPER_FN(t_tw_b4, 4, 1)
TROOPER_FN(t_tf_0, 0, 2) TROOPER_FN(t_tf_1, 1, 2) TROOPER_FN(t_tf_2, 2, 2) TROOPER_FN(t_tf_3, 3, 2) TROOPER_FN(t_tf_4, 4, 2)

static uint8_t t_trooper_pain(int32_t u, int32_t v)
{
    const uint8_t c = trooper_rot(0, u, v, 251, 50, 0);
    if (c != T && box(u, v, 24, 18, 40, 36) && (hash2((uint32_t)u / 2, (uint32_t)v / 2, 60) & 7) == 0) return FB(11);
    return c;
}
static uint8_t t_trooper_die0(int32_t u, int32_t v) { return trooper_rot(0, u, v, 232, 108, 0); }
static uint8_t t_trooper_die1(int32_t u, int32_t v) { return trooper_rot(0, u, v, 181, 181, 1); }
static uint8_t t_trooper_die2(int32_t u, int32_t v) { return trooper_rot(2, u, v, 88, 240, 1); }
static uint8_t t_trooper_die3(int32_t u, int32_t v)
{
    if (v >= 58 && ell(u, v, 30, 62, 22, 4)) {
        const uint8_t c = trooper_rot(2, u, v, 0, 256, 1);
        return c != T ? c : P(BRICK, 3 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 61) & 1));
    }
    return trooper_rot(2, u, v, 0, 256, 1);
}

/* ---- дрон 64×64: шар с ротором, линза «смотрит», куда он повёрнут ---- */

static uint8_t drone(int32_t f, int32_t firing, int32_t u, int32_t v)
{
    static const int32_t rxs[5] = { 16, 15, 12, 15, 16 };
    static const int32_t lu[5] = { 32, 38, 43, 26, 32 }, lr[5] = { 6, 5, 4, 3, 4 };
    if (box(u, v, 10, 17, 54, 20)) return P(METAL, 10 - (u & 1) * 3);   /* ротор */
    if (box(u, v, 31, 20, 33, 24)) return P(METAL, 6);
    if (f <= 2) {
        const int32_t r = lr[f] + firing * 2, d2 = sq(u - lu[f]) + sq(v - 35);
        if (d2 <= sq(r / 2)) return FB(0);
        if (d2 <= sq(r)) return firing ? FB(7) : FB(5);
        if (firing && d2 <= sq(r + 2)) return FB(13);
    } else if (sq(u - lu[f]) + sq(v - 35) <= sq(lr[f])) {
        return FB(2);                                                     /* сопло */
    }
    if (ell(u, v, 32, 34, rxs[f], 11)) return P(STEEL, 12 - (v - 23) / 3 - (u > 32 + rxs[f] / 2));
    if (box(u, v, 22, 44, 26, 51) || box(u, v, 38, 44, 42, 51)) return P(METAL, 6);   /* стабилизаторы */
    return T;
}
#define DRONE_FN(name, f, fire) static uint8_t name(int32_t u, int32_t v) { return drone(f, fire, u, v); }
DRONE_FN(t_dr_0, 0, 0) DRONE_FN(t_dr_1, 1, 0) DRONE_FN(t_dr_2, 2, 0) DRONE_FN(t_dr_3, 3, 0) DRONE_FN(t_dr_4, 4, 0)
DRONE_FN(t_df_0, 0, 1) DRONE_FN(t_df_1, 1, 1) DRONE_FN(t_df_2, 2, 1) DRONE_FN(t_df_3, 3, 1) DRONE_FN(t_df_4, 4, 1)

static uint8_t t_drone_die0(int32_t u, int32_t v)
{
    const uint8_t c = drone(0, 0, u, v);
    if (c != T && (hash2((uint32_t)u, (uint32_t)v, 62) & 15) == 0) return FB(1);   /* искры */
    if (c == FB(5) || c == FB(0)) return P(GRAY, 2);                            /* линза погасла */
    return c;
}
static uint8_t t_drone_die1(int32_t u, int32_t v)
{
    const int32_t du = u - 32, dv = v - 34;
    const int32_t su = 32 + (du * 222 + dv * 128) / 256, sv = 34 + (-du * 128 + dv * 222) / 256 - 6;
    if (su < 0 || su > 63 || sv < 0 || sv > 63) return T;
    const uint8_t c = t_drone_die0(su, sv);
    if (c == T && ell(u, v, 40, 14, 9, 7) && (hash2((uint32_t)u / 2, (uint32_t)v / 2, 63) & 1)) return P(GRAY, 6);   /* дым */
    return c;
}
static uint8_t t_drone_die2(int32_t u, int32_t v)
{
    if (v < 48) return ell(u, v, 34, 40, 12, 8) && (hash2((uint32_t)u / 3, (uint32_t)v / 3, 64) & 1) ? P(GRAY, 5) : T;
    const uint32_t h = hash2((uint32_t)u / 5, (uint32_t)v / 4, 65);
    if (ell(u, v, 32, 60, 24, 6) && (h & 3)) return (h & 8) ? P(STEEL, 6 + (int32_t)(h % 4)) : P(METAL, 4);
    return T;
}

/* ---- снаряды и эффекты ---- */

static uint8_t t_puff(int32_t u, int32_t v)
{
    const int32_t du = u > 8 ? u - 8 : 8 - u, dv = v > 8 ? v - 8 : 8 - v;
    if (du + dv <= 2) return FB(0);
    if ((du == 0 || dv == 0) && du + dv < 7) return FB(1);
    if (du == dv && du < 5) return FB(10);
    return T;
}

static uint8_t t_rocket(int32_t u, int32_t v)
{
    if (box(u, v, 0, 6, 6, 10)) return (u + v) & 1 ? FB(2) : FB(1);       /* пламя */
    if (u >= 24 && u < 31 && (v > 8 ? v - 8 : 8 - v) <= (30 - u) / 2) return P(BRICK, 10);
    if (box(u, v, 6, 6, 24, 11)) return P(METAL, 11 - (v > 8) * 3);
    if (box(u, v, 5, 3, 10, 14) && ((v < 6 && v >= 3 + (u - 5) / 2) || (v > 10 && v <= 13 - (u - 5) / 2))) return P(METAL, 6);
    return T;
}

static uint8_t t_plasma(int32_t u, int32_t v)
{
    const int32_t d2 = sq(u - 16) + sq(v - 16);
    if (d2 < 16) return FB(0);
    if (d2 < 49) return FB(13);
    if (d2 < 100) return FB(7);
    if (d2 < 169 && (hash2((uint32_t)u, (uint32_t)v, 66) & 3) == 0) return FB(7);
    return T;
}

static uint8_t t_grenade(int32_t u, int32_t v)
{
    if (box(u, v, 7, 1, 9, 4)) return P(METAL, 12);
    if (ell(u, v, 8, 9, 5, 6)) return P(GREEN, 6 - (u > 9) * 2 + ((v & 3) == 0));
    return T;
}

static uint8_t explosion(int32_t k, int32_t u, int32_t v)
{
    const int32_t r = 14 + k * 5;
    const int32_t n = (int32_t)(hash2((uint32_t)u / 3, (uint32_t)v / 3, 50u + (uint32_t)k) % 8);
    const int32_t d = (int32_t)bn_isqrt64((uint64_t)(sq(u - 32) + sq(v - 34)));
    if (d > r + n - 3) return T;
    if (k == 3) return d < r / 3 && n < 3 ? FB(2) : P(GRAY, 4 + n / 2);   /* дым */
    if (d < r * 35 / 100) return k < 2 ? FB(0) : FB(1);
    if (d < r * 60 / 100) return n < 5 ? FB(1) : FB(10);
    if (d < r * 85 / 100) return FB(2);
    return n < 4 ? FB(3) : P(GRAY, 6);
}
static uint8_t t_expl0(int32_t u, int32_t v) { return explosion(0, u, v); }
static uint8_t t_expl1(int32_t u, int32_t v) { return explosion(1, u, v); }
static uint8_t t_expl2(int32_t u, int32_t v) { return explosion(2, u, v); }
static uint8_t t_expl3(int32_t u, int32_t v) { return explosion(3, u, v); }

static uint8_t t_debris(int32_t u, int32_t v)
{
    const int32_t r = 4 + (int32_t)(hash2((uint32_t)(u + v) / 3, 0, 67) % 3);
    if (sq(u - 8) + sq(v - 9) > sq(r)) return T;
    return P(CONCRETE, 6 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 68) % 4));
}

/* ---- предметы 32×32 ---- */

static uint8_t t_health(int32_t u, int32_t v)
{
    if (!box(u, v, 6, 16, 26, 32)) return T;
    if (box(u, v, 14, 18, 18, 30) || box(u, v, 9, 22, 23, 26)) return P(BRICK, 11);
    return (u == 6 || u == 25 || v == 16) ? P(GRAY, 9) : P(GRAY, 13);
}

static uint8_t t_medkit(int32_t u, int32_t v)
{
    if (box(u, v, 12, 6, 20, 10) && !box(u, v, 14, 8, 18, 10)) return P(GRAY, 8);
    if (!box(u, v, 2, 10, 30, 32)) return T;
    if (box(u, v, 13, 13, 19, 29) || box(u, v, 7, 18, 25, 24)) return FB(11);
    return (u == 2 || u == 29 || v == 10) ? P(GRAY, 10) : P(GRAY, 14);
}

static uint8_t t_armor(int32_t u, int32_t v)
{
    if (!box(u, v, 7, 8, 25, 32) || ell(u, v, 16, 8, 5, 5)) return T;
    if (box(u, v, 7, 8, 11, 14) || box(u, v, 21, 8, 25, 14)) return P(STEEL, 8);   /* лямки */
    if ((v - 14) % 6 == 0 && v > 14) return P(STEEL, 6);
    return P(SKY, 9 - (u > 18) * 2);
}

static uint8_t t_ammo_pistol(int32_t u, int32_t v)
{
    for (int32_t k = 0; k < 4; ++k)
        if (box(u, v, 9 + k * 4, 14, 12 + k * 4, 20)) return v < 16 ? P(GOLD, 13) : P(GOLD, 9);
    if (box(u, v, 8, 20, 24, 32)) return (v == 20 || u == 8) ? P(WOOD, 9) : P(WOOD, 6);
    return T;
}

static uint8_t t_ammo_rockets(int32_t u, int32_t v)
{
    for (int32_t k = 0; k < 3; ++k) {
        const int32_t c = 9 + k * 7;
        if (v >= 4 && v < 10 && (u > c ? u - c : c - u) <= (v - 4) / 2) return P(BRICK, 10);
        if (box(u, v, c - 2, 10, c + 3, 32)) return P(METAL, 10 - (u > c) * 3);
    }
    return T;
}

static uint8_t t_ammo_grenades(int32_t u, int32_t v)
{
    if (ell(u, v, 11, 13, 4, 4) || ell(u, v, 21, 13, 4, 4)) return P(GREEN, 6);
    if (box(u, v, 4, 16, 28, 32)) return ((v - 16) % 5 == 0) ? P(WOOD, 4) : P(WOOD, 7);
    return T;
}

static uint8_t t_weapon_launcher(int32_t u, int32_t v)
{
    if (box(u, v, 16, 17, 21, 20)) return P(METAL, 4);
    if (box(u, v, 27, 19, 31, 28)) return P(METAL, 12);
    if (box(u, v, 1, 20, 27, 27)) return P(METAL, 7 - (v > 23) * 2 + (v == 20) * 3);
    if (box(u, v, 10, 27, 14, 32)) return P(WOOD, 4);
    return T;
}

static uint8_t t_weapon_grenades(int32_t u, int32_t v)
{
    if (!box(u, v, 2, 12, 30, 32)) return T;
    if (sq(u - 16) + sq(v - 22) <= 25) return sq(u - 16) + sq(v - 22) <= 9 ? P(GREEN, 6) : P(KHAKI, 11);
    return ((u - 2) % 7 == 0 || v == 12) ? P(WOOD, 5) : P(WOOD, 8);
}

static uint8_t keycard(int32_t ramp, int32_t glow, int32_t u, int32_t v)
{
    if (!box(u, v, 8, 10, 24, 31)) return T;
    if (box(u, v, 8, 14, 24, 17)) return FB(glow);
    if (box(u, v, 11, 21, 16, 26)) return P(GOLD, 12);
    return (u == 8 || u == 23 || v == 10 || v == 30) ? bn_pal_index(ramp, 5) : bn_pal_index(ramp, 9);
}
static uint8_t t_key_red(int32_t u, int32_t v) { return keycard(BN_RAMP_BRICK, 3, u, v); }
static uint8_t t_key_blue(int32_t u, int32_t v) { return keycard(BN_RAMP_SKY, 6, u, v); }

/* ---- оружие в руках, 128×64 (HUD рисует внизу по центру) ---- */

static uint8_t hand(int32_t u, int32_t v, int32_t cu, int32_t cv, int32_t rx, int32_t ry)
{
    if (!ell(u, v, cu, cv, rx, ry)) return T;
    return P(SKIN, clampi(10 - (u - cu + rx) * 4 / (2 * rx) + ((v - cv) % 5 == 0), 3, 13));
}

static uint8_t view_pistol(int32_t fire, int32_t u, int32_t v)
{
    const int32_t up = fire ? 3 : 0;
    if (fire) {
        const int32_t du = u > 66 ? u - 66 : 66 - u, dv = v > 12 ? v - 12 : 12 - v;
        if (du + dv < 6) return FB(0);
        if (du + dv < 11 || (du < 2 && dv < 12) || (dv < 2 && du < 14)) return FB(1);
        if (du + dv < 15 && ((u + v) & 1)) return FB(2);
    }
    if ((sq(u - 60) + sq(v - 24 + up) <= 2) || (sq(u - 72) + sq(v - 24 + up) <= 2)) return FB(4);   /* мушка */
    if (box(u, v, 56, 20 - up, 77, 30 - up)) return P(METAL, 8 + (v == 20 - up) * 3);
    if (box(u, v, 58, 30 - up, 75, 48)) return P(METAL, 4 + (u < 60));
    const uint8_t h = hand(u, v, 66, 56, 15, 12);
    return h;
}
static uint8_t t_view_pistol(int32_t u, int32_t v) { return view_pistol(0, u, v); }
static uint8_t t_view_pistol_fire(int32_t u, int32_t v) { return view_pistol(1, u, v); }

static uint8_t view_launcher(int32_t fire, int32_t u, int32_t v)
{
    if (ell(u, v, 80, 24, 14, 8)) {
        if (ell(u, v, 80, 24, 10, 5)) return fire ? FB(2) : P(GRAY, 1);
        return P(METAL, 11);
    }
    if (fire && ell(u, v, 80, 16, 22, 12) && (hash2((uint32_t)u / 3, (uint32_t)v / 3, 69) & 1)) return P(GRAY, 10);
    if (box(u, v, 66, 24, 95, 64)) return P(METAL, 4 + (u - 66) / 6 - (u > 88) * 3);
    return hand(u, v, 64, 58, 12, 10);
}
static uint8_t t_view_launcher(int32_t u, int32_t v) { return view_launcher(0, u, v); }
static uint8_t t_view_launcher_fire(int32_t u, int32_t v) { return view_launcher(1, u, v); }

static uint8_t t_view_grenade(int32_t u, int32_t v)
{
    if (sq(u - 90) + sq(v - 26) <= 9 && sq(u - 90) + sq(v - 26) >= 3) return P(METAL, 12);
    if (ell(u, v, 84, 38, 9, 11)) return P(GREEN, 6 - (u > 86) * 2 + ((v & 3) == 0));
    return hand(u, v, 84, 54, 16, 12);
}

static uint8_t t_view_grenade_throw(int32_t u, int32_t v)
{
    if (ell(u, v, 98, 20, 10, 8)) return hand(u, v, 98, 20, 10, 8);
    /* предплечье по диагонали из правого нижнего угла */
    const int32_t d = (u - 98) * 44 - (v - 20) * 22;           /* расстояние до прямой (98,20)–(120,64) ×√… */
    if (u >= 92 && v >= 20 && (d < 0 ? -d : d) < 7 * 49) return P(SKIN, 8 - (d > 0) * 2);
    return T;
}

/* ---- таблица: номера 40…97 по порядку ---- */

#define M BN_TILE_MASKED
#define R5 (BN_TILE_MASKED | BN_TILE_ROT5)
const bn_tile_def bn_sw8_tiles_m5[] = {
    { t_tw_a0, 6, 6, R5, 0, 0 }, { t_tw_a1, 6, 6, M, 0, 0 }, { t_tw_a2, 6, 6, M, 0, 0 }, { t_tw_a3, 6, 6, M, 0, 0 }, { t_tw_a4, 6, 6, M, 0, 0 },
    { t_tw_b0, 6, 6, R5, 0, 0 }, { t_tw_b1, 6, 6, M, 0, 0 }, { t_tw_b2, 6, 6, M, 0, 0 }, { t_tw_b3, 6, 6, M, 0, 0 }, { t_tw_b4, 6, 6, M, 0, 0 },
    { t_tf_0, 6, 6, R5, 0, 0 },  { t_tf_1, 6, 6, M, 0, 0 },  { t_tf_2, 6, 6, M, 0, 0 },  { t_tf_3, 6, 6, M, 0, 0 },  { t_tf_4, 6, 6, M, 0, 0 },
    { t_trooper_pain, 6, 6, M, 0, 0 },
    { t_trooper_die0, 6, 6, M, 0, 0 }, { t_trooper_die1, 6, 6, M, 0, 0 }, { t_trooper_die2, 6, 6, M, 0, 0 }, { t_trooper_die3, 6, 6, M, 0, 0 },
    { t_dr_0, 6, 6, R5, 0, 0 },  { t_dr_1, 6, 6, M, 0, 0 },  { t_dr_2, 6, 6, M, 0, 0 },  { t_dr_3, 6, 6, M, 0, 0 },  { t_dr_4, 6, 6, M, 0, 0 },
    { t_df_0, 6, 6, R5, 0, 0 },  { t_df_1, 6, 6, M, 0, 0 },  { t_df_2, 6, 6, M, 0, 0 },  { t_df_3, 6, 6, M, 0, 0 },  { t_df_4, 6, 6, M, 0, 0 },
    { t_drone_die0, 6, 6, M, 0, 0 }, { t_drone_die1, 6, 6, M, 0, 0 }, { t_drone_die2, 6, 6, M, 0, 0 },
    { t_puff, 4, 4, M, 0, 0 },
    { t_rocket, 5, 4, M, 0, 0 },
    { t_plasma, 5, 5, M, 0, 0 },
    { t_grenade, 4, 4, M, 0, 0 },
    { t_expl0, 6, 6, M, 0, 0 }, { t_expl1, 6, 6, M, 0, 0 }, { t_expl2, 6, 6, M, 0, 0 }, { t_expl3, 6, 6, M, 0, 0 },
    { t_debris, 4, 4, M, 0, 0 },
    { t_health, 5, 5, M, 0, 0 }, { t_medkit, 5, 5, M, 0, 0 }, { t_armor, 5, 5, M, 0, 0 },
    { t_ammo_pistol, 5, 5, M, 0, 0 }, { t_ammo_rockets, 5, 5, M, 0, 0 }, { t_ammo_grenades, 5, 5, M, 0, 0 },
    { t_weapon_launcher, 5, 5, M, 0, 0 }, { t_weapon_grenades, 5, 5, M, 0, 0 },
    { t_key_red, 5, 5, M, 0, 0 }, { t_key_blue, 5, 5, M, 0, 0 },
    { t_view_pistol, 7, 6, M, 0, 0 }, { t_view_pistol_fire, 7, 6, M, 0, 0 },
    { t_view_launcher, 7, 6, M, 0, 0 }, { t_view_launcher_fire, 7, 6, M, 0, 0 },
    { t_view_grenade, 7, 6, M, 0, 0 }, { t_view_grenade_throw, 7, 6, M, 0, 0 },
};
_Static_assert(sizeof bn_sw8_tiles_m5 / sizeof bn_sw8_tiles_m5[0] == BN_PIC_COUNT - BN_TILES_M5_FIRST,
               "bn_sw8_tiles_m5 и BN_PIC_* расходятся");
