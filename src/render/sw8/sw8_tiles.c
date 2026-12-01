#include "sw8_tiles.h"
#include "sw8_tiles_internal.h"
#include <stdlib.h>
#include <string.h>

#define hash2 bn_tl_hash2

/* Гладкий периодический шум 0..255: решётка с шагом cell, период period по u. */
static int32_t smooth_noise(int32_t u, int32_t cell, int32_t period, uint32_t seed)
{
    int32_t i0 = u / cell, f = u % cell;
    int32_t n = period / cell;
    int32_t a = (int32_t)(hash2((uint32_t)(i0 % n), 0, seed) & 255u);
    int32_t b = (int32_t)(hash2((uint32_t)((i0 + 1) % n), 0, seed) & 255u);
    return a + (b - a) * f / cell;
}

#define P(ramp, s) bn_pal_index(BN_RAMP_##ramp, (s))

typedef bn_tile_fn tile_fn;

static uint8_t t_brick(int32_t u, int32_t v)
{
    int32_t row = v / 16, off = (row & 1) ? 16 : 0;
    int32_t bu = (u + off) & 31, bv = v & 15;
    if (bu < 2 || bv < 2) return P(CONCRETE, 7 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 1) & 1));   /* шов */
    int32_t brick = ((u + off) / 32) + row * 3;
    return P(BRICK, 8 + (int32_t)(hash2((uint32_t)brick, 0, 2) % 4) + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 3) % 3) - 1);
}

static uint8_t t_floor(int32_t u, int32_t v)
{
    if ((u & 31) == 0 || (v & 31) == 0) return P(WOOD, 3);
    int32_t tile = (u / 32) + (v / 32) * 2;
    return P(WOOD, 8 + (tile & 1) * 2 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 4) % 2));
}

static uint8_t t_ceiling(int32_t u, int32_t v)
{
    if ((u & 15) == 0 || (v & 15) == 0) return P(STEEL, 5);
    return P(STEEL, 10 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 5) % 2));
}

static uint8_t t_moss(int32_t u, int32_t v)
{
    uint32_t h = hash2((uint32_t)u / 2, (uint32_t)v / 2, 6);
    return P(GREEN, 6 + (int32_t)(h % 6));
}

/* Небо 256×128: строка 64 — горизонт. Сверху вниз: глубокая синева → светлая дымка,
 * облака, силуэт гор (период 256 по u, без шва), ниже горизонта — тёмная дымка. */
static uint8_t t_sky(int32_t u, int32_t v)
{
    int32_t ridge = 40 + smooth_noise(u, 32, 256, 21) / 16 + smooth_noise(u, 8, 256, 22) / 48;
    if (v >= 64) return P(STEEL, 3 - (v - 64) / 24);
    if (v >= ridge) return P(PURPLE, 3 + (int32_t)((hash2((uint32_t)u / 3, (uint32_t)v / 3, 23) & 1)) + (v - ridge) / 10);
    int32_t cloud = smooth_noise(u, 32, 256, 24) + smooth_noise(u, 16, 256, 25) / 2 - (v - 24) * (v - 24) / 4;
    if (v > 10 && v < 38 && cloud > 230) return P(GRAY, 13 + (cloud > 270));
    return P(SKY, 6 + v / 8);
}

static uint8_t t_concrete(int32_t u, int32_t v)
{
    uint32_t h = hash2((uint32_t)u, (uint32_t)v, 7);
    int32_t crack = ((u * 3 + v) % 61) == 0;
    return P(CONCRETE, crack ? 5 : 9 + (int32_t)(h % 3));
}

static uint8_t t_planks(int32_t u, int32_t v)
{
    int32_t plank = u / 16;
    if ((u & 15) == 0) return P(WOOD, 2);
    int32_t grain = (int32_t)(hash2((uint32_t)plank, (uint32_t)v / 4, 8) % 3);
    return P(WOOD, 7 + grain + (plank & 1));
}

static uint8_t t_metal(int32_t u, int32_t v)
{
    int32_t cu = u & 31, cv = v & 31;
    if ((cu == 4 || cu == 27) && (cv == 4 || cv == 27)) return P(METAL, 15);   /* заклёпки */
    if (cu == 0 || cv == 0) return P(METAL, 5);
    return P(METAL, 9 + ((u + v) & 1));
}

/* Тайл «F»: несимметричный знак — по нему видно отражения и поворот текстуры.
 * Буква F идёт сверху вниз по v и слева направо по u. */
static uint8_t t_letter_f(int32_t u, int32_t v)
{
    int32_t in_stem = u >= 16 && u < 24 && v >= 8 && v < 56;
    int32_t in_top  = u >= 16 && u < 48 && v >= 8 && v < 16;
    int32_t in_mid  = u >= 16 && u < 40 && v >= 28 && v < 36;
    if (in_stem || in_top || in_mid) return P(GRAY, 15);
    if (u == 0 || v == 0) return P(GOLD, 12);                                    /* рамка: левый и верхний край */
    return P(STEEL, 6 + ((u / 8 + v / 8) & 1) * 2);
}

#define T BN_PAL_TRANSPARENT

#define sq bn_tl_sq
static int32_t in_circle(int32_t u, int32_t v, int32_t cu, int32_t cv, int32_t rad)
{
    return sq(u - cu) + sq(v - cv) <= sq(rad);
}

/* Решётка: прутья 4 px через 16 px, рамка; между прутьями — прозрачно. */
static uint8_t t_grate(int32_t u, int32_t v)
{
    int32_t bu = (u + 2) & 15, bv = (v + 2) & 15;
    if (u < 2 || v < 2 || u > 61 || v > 61) return P(METAL, 6);
    if (bu < 4) return P(METAL, 8 + (bu == 1));
    if (bv < 4) return P(METAL, 7 + (bv == 1));
    return T;
}

/* Стекло: светлая бирюза с бликами и рамкой (рисуется полупрозрачным). */
static uint8_t t_glass(int32_t u, int32_t v)
{
    if (u < 3 || v < 3 || u > 60 || v > 60) return P(METAL, 5);
    int32_t streak = ((u + v) & 31) < 3 || ((u + v + 9) & 63) < 2;
    return streak ? P(TEAL, 15) : P(TEAL, 11 + (int32_t)(hash2((uint32_t)u / 8, (uint32_t)v / 8, 31) & 1));
}

/* Зеркало: серебристый градиент (видно, только если зеркала выключены). */
static uint8_t t_mirror(int32_t u, int32_t v)
{
    (void)u;
    return P(METAL, 11 + v / 22);
}

/* Плакат: срезанные углы, фиолетовый фон, золотая стрелка вверх и «строки текста». */
static uint8_t t_poster(int32_t u, int32_t v)
{
    if (u + v < 8 || (63 - u) + v < 8 || u + (63 - v) < 6 || (63 - u) + (63 - v) < 6) return T;
    if (u < 2 || v < 2 || u > 61 || v > 61) return P(GRAY, 14);
    int32_t head = v >= 8 && v < 26 && (u - 32 < (v - 8)) && (32 - u < (v - 8));
    int32_t shaft = v >= 26 && v < 42 && u >= 26 && u < 38;
    if (head || shaft) return P(GOLD, 13);
    if (v >= 48 && v < 51 && u >= 10 && u < 54) return P(GRAY, 12);
    if (v >= 54 && v < 57 && u >= 10 && u < 40) return P(GRAY, 12);
    return P(PURPLE, 6 + ((u / 4 + v / 4) & 1));
}

/* Коврик: круг с кольцами, вне круга прозрачно; «верх» отмечен золотым треугольником. */
static uint8_t t_rug(int32_t u, int32_t v)
{
    int32_t d2 = sq(u - 32) + sq(v - 32);
    if (d2 > 30 * 30) return T;
    if (v < 14 && v > 6 && (u - 32 < v - 6) && (32 - u < v - 6)) return P(GOLD, 14);
    int32_t ring = 0;
    while ((ring + 1) * (ring + 1) * 36 <= d2) ++ring;
    return (ring & 1) ? P(BRICK, 7) : P(GOLD, 9);
}

/* Фонарь 32×64: светящаяся лампа (fullbright), столб, основание. */
static uint8_t t_lamp(int32_t u, int32_t v)
{
    if (in_circle(u, v, 16, 10, 4)) return (uint8_t)BN_PAL_FULLBRIGHT;            /* белый центр */
    if (in_circle(u, v, 16, 10, 8)) return (uint8_t)(BN_PAL_FULLBRIGHT + 1);      /* тёплый ореол */
    if (v >= 17 && v < 58 && u >= 14 && u < 18) return P(METAL, 7 + (u == 15));
    if (v >= 58 && u >= 8 && u < 24) return P(METAL, 5 + (v & 1));
    return T;
}

/* Бочка 32×64: цилиндр (ярче посередине), обручи, верхняя крышка. */
static uint8_t t_barrel(int32_t u, int32_t v)
{
    if (u < 3 || u > 28 || v < 18) return T;
    if (v < 24) return in_circle(u * 2, v * 6, 32, 126, 26) ? P(ORANGE, 4) : T;
    int32_t lit = 13 - sq(u - 13) / 16;
    if (v == 30 || v == 31 || v == 52 || v == 53) return P(METAL, lit - 3);
    return P(ORANGE, lit - (int32_t)(hash2((uint32_t)u, (uint32_t)v, 33) & 1));
}

/* «Часовой» 64×64, 5 кадров: 0 — анфас, 1 — ¾ анфас (смотрит вправо), 2 — профиль вправо,
 * 3 — ¾ спины, 4 — спина. Красные «глаза» и ствол показывают, куда он смотрит. */
static uint8_t sentry(int32_t frame, int32_t u, int32_t v)
{
    static const int32_t half_w[5] = { 16, 14, 10, 14, 16 };      /* полуширина корпуса */
    const int32_t hw = half_w[frame];
    const int32_t body = v >= 22 && v < 60 && u >= 32 - hw && u < 32 + hw;
    const int32_t head = in_circle(u, v, 32, 14, 9);
    const int32_t legs = v >= 56 && ((u >= 24 && u < 30) || (u >= 34 && u < 40));
    if (frame <= 2) {                                               /* лицо видно */
        static const int32_t eye_l[3] = { 27, 31, 37 }, eye_r[3] = { 37, 39, 99 };
        if (in_circle(u, v, eye_l[frame], 13, 2) || in_circle(u, v, eye_r[frame], 13, 2))
            return (uint8_t)(BN_PAL_FULLBRIGHT + 3);
        if (frame >= 1 && v >= 32 && v < 37 && u >= 32 + hw - 2 && u < 32 + hw + 4 * frame + 6) return P(METAL, 4);
    } else if (body && u >= 26 - (frame == 3) * 4 && u < 38 - (frame == 3) * 4 && v >= 26 && v < 46) {
        return P(KHAKI, 5);                                         /* ранец */
    }
    if (frame == 0 && in_circle(u, v, 32, 38, 3)) return (uint8_t)(BN_PAL_FULLBRIGHT + 9);   /* огонёк на груди */
    if (head) return P(STEEL, 10 - (u > 34) * 2);
    if (body) return P(STEEL, 9 - (u > 32 + hw / 2) * 2 + (v < 25));
    if (legs) return P(STEEL, 5);
    return T;
}
static uint8_t t_sentry0(int32_t u, int32_t v) { return sentry(0, u, v); }
static uint8_t t_sentry1(int32_t u, int32_t v) { return sentry(1, u, v); }
static uint8_t t_sentry2(int32_t u, int32_t v) { return sentry(2, u, v); }
static uint8_t t_sentry3(int32_t u, int32_t v) { return sentry(3, u, v); }
static uint8_t t_sentry4(int32_t u, int32_t v) { return sentry(4, u, v); }

/* Дерево 64×128: крона из кругов с «шумом» освещения, ствол. */
static uint8_t t_tree(int32_t u, int32_t v)
{
    if (v >= 84 && u >= 28 && u < 36) return P(WOOD, 4 + (u == 30) + (int32_t)(hash2(0, (uint32_t)v / 3, 34) & 1));
    int32_t crown = in_circle(u, v, 32, 54, 28) || in_circle(u, v, 18, 68, 15) || in_circle(u, v, 46, 68, 15) ||
                    in_circle(u, v, 32, 28, 20);
    if (!crown) return T;
    int32_t light = 9 - (u + v) / 32 + (int32_t)(hash2((uint32_t)u / 3, (uint32_t)v / 3, 35) % 3);
    return P(GREEN, light);
}

/* Прицел 16×16: светящийся крест с пустым центром. */
static uint8_t t_crosshair(int32_t u, int32_t v)
{
    int32_t on = ((u == 7 || u == 8) && (v < 6 || v > 9)) || ((v == 7 || v == 8) && (u < 6 || u > 9));
    return on ? (uint8_t)BN_PAL_FULLBRIGHT : T;
}

/* Экран 128×128 «нет сигнала»: цветные полосы и шум (камера перезаписывает его). */
static uint8_t t_viewscreen(int32_t u, int32_t v)
{
    if (v < 80) {
        static const int32_t bars[8] = { BN_RAMP_GRAY, BN_RAMP_GOLD, BN_RAMP_TEAL, BN_RAMP_GREEN,
                                         BN_RAMP_PURPLE, BN_RAMP_BRICK, BN_RAMP_SKY, BN_RAMP_EARTH };
        return bn_pal_index(bars[u / 16], 13);
    }
    return P(GRAY, 3 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 36) % 10));
}

/* Панель HUD 128×32: тёмная плашка с рамкой и тремя индикаторами. */
static uint8_t t_hud_panel(int32_t u, int32_t v)
{
    if (u < 2 || v < 2 || u > 125 || v > 29) return P(METAL, 12);
    if (v >= 10 && v < 22 && u >= 8 && u < 40) return (uint8_t)(BN_PAL_FULLBRIGHT + 4);
    if (v >= 10 && v < 22 && u >= 48 && u < 80) return (uint8_t)(BN_PAL_FULLBRIGHT + 10);
    if (v >= 10 && v < 22 && u >= 88 && u < 120) return (uint8_t)(BN_PAL_FULLBRIGHT + 5);
    return P(EARTH, 3);
}


/* ---- M5: интерактивный мир ---- */

/* Маркеры редактора 16×16 (в игре невидимы): эффектор — ромб, локатор — флажок. */
static uint8_t t_effector(int32_t u, int32_t v)
{
    const int32_t d = (u > 7 ? u - 8 : 7 - u) + (v > 7 ? v - 8 : 7 - v);
    return d < 7 ? (d < 3 ? (uint8_t)(BN_PAL_FULLBRIGHT + 4) : P(PURPLE, 12)) : T;
}

static uint8_t t_locator(int32_t u, int32_t v)
{
    if (u >= 3 && u < 5) return P(GRAY, 13);
    if (u >= 5 && u < 14 && v >= 2 && v < 8) return (uint8_t)(BN_PAL_FULLBRIGHT + 10);
    return T;
}

/* Выключатель 64×64: металлическая пластина, рычаг вниз (выкл.) или вверх (вкл.), лампочка. */
static uint8_t switch_tile(int32_t on, int32_t u, int32_t v)
{
    if (u < 4 || u > 59 || v < 4 || v > 59) return P(CONCRETE, 7 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 40) & 1));
    if (u < 14 || u > 49 || v < 8 || v > 55) return P(METAL, 9 + ((u + v) & 1));
    if (u == 14 || u == 49 || v == 8 || v == 55) return P(METAL, 5);
    if (in_circle(u, v, 32, 16, 4)) return on ? (uint8_t)(BN_PAL_FULLBRIGHT + 10) : (uint8_t)(BN_PAL_FULLBRIGHT + 3);
    const int32_t knob_v = on ? 26 : 46;
    if (u >= 29 && u < 35 && v >= (on ? 26 : 34) && v < (on ? 40 : 48)) return P(GRAY, 12 - (u > 31));
    if (in_circle(u, v, 32, knob_v, 5)) return P(BRICK, 11 - (u > 33) * 2);
    return P(STEEL, 4);
}
static uint8_t t_switch_off(int32_t u, int32_t v) { return switch_tile(0, u, v); }
static uint8_t t_switch_on(int32_t u, int32_t v) { return switch_tile(1, u, v); }

/* Дверь 64×64: стальная панель с рёбрами; цветные двери — с полосой цвета ключа. */
static uint8_t door_tile(int32_t ramp, int32_t u, int32_t v)
{
    if (u < 2 || u > 61) return P(METAL, 5);
    if (ramp >= 0 && v >= 26 && v < 38) {
        if (in_circle(u, v, 32, 32, 5)) return (uint8_t)(BN_PAL_FULLBRIGHT + (ramp == BN_RAMP_BRICK ? 3 : 9));
        return bn_pal_index(ramp, 11 - ((u / 4) & 1));
    }
    if ((v & 15) < 2) return P(METAL, 6);
    if ((u & 31) == 16) return P(METAL, 7);
    return P(STEEL, 9 + (int32_t)(hash2((uint32_t)u / 2, (uint32_t)v / 4, 41) % 2) - (v & 15) / 12);
}
static uint8_t t_door(int32_t u, int32_t v) { return door_tile(-1, u, v); }
static uint8_t t_door_red(int32_t u, int32_t v) { return door_tile(BN_RAMP_BRICK, u, v); }
static uint8_t t_door_blue(int32_t u, int32_t v) { return door_tile(BN_RAMP_SKY, u, v); }

/* Трещина: бетон с ломаной тёмной трещиной (стена под подрыв), обломки — щебень. */
static uint8_t t_crack(int32_t u, int32_t v)
{
    const int32_t path = 32 + smooth_noise(v, 8, 64, 42) / 12 - 10;
    const int32_t branch = v > 20 && v < 40 && (u - path) > 0 && (u - path) < 18 && (u - path) == (v - 20) / 2 + 2;
    if ((u - path) * (u - path) <= 1 || branch) return P(EARTH, 2);
    if ((u - path) * (u - path) <= 9) return P(CONCRETE, 6);
    return P(CONCRETE, 9 + (int32_t)(hash2((uint32_t)u, (uint32_t)v, 43) % 3) - 1);
}

static uint8_t t_rubble(int32_t u, int32_t v)
{
    const uint32_t h = hash2((uint32_t)u / 6, (uint32_t)v / 5, 44);
    const int32_t edge = (u % 6 == 0) || (v % 5 == 0);
    return edge ? P(EARTH, 3) : P(CONCRETE, 5 + (int32_t)(h % 6));
}

/* Вода: тёмная бирюза с «рябью» (две волны), блики fullbright. */
static uint8_t t_water(int32_t u, int32_t v)
{
    const int32_t w1 = smooth_noise(u + v * 2, 16, 64, 45) / 32, w2 = smooth_noise(v + u / 2 + 64, 8, 64, 46) / 48;
    if (((u * 3 + v * 7) & 63) == 0) return (uint8_t)(BN_PAL_FULLBRIGHT + 5);
    return P(TEAL, 4 + w1 + w2);
}

/* Конвейер: поперечные планки и стрелки «вперёд» (+u). */
static uint8_t t_conveyor(int32_t u, int32_t v)
{
    if (v < 3 || v > 60) return P(GOLD, 10);
    const int32_t a = (u & 31), cv = v - 32;
    if (a >= 8 && a < 22 && (cv < 0 ? -cv : cv) < (a - 8)) return P(GOLD, 12);
    if ((u & 7) == 0) return P(STEEL, 3);
    return P(STEEL, 6 + ((v >> 2) & 1));
}

/* Площадка телепорта: светящиеся кольца на тёмном. */
static uint8_t t_telepad(int32_t u, int32_t v)
{
    const int32_t d2 = sq(u - 32) + sq(v - 32);
    if (d2 > 31 * 31) return P(METAL, 4);
    int32_t ring = 0;
    while ((ring + 1) * (ring + 1) * 64 <= d2) ++ring;
    return (ring & 1) ? (uint8_t)(BN_PAL_FULLBRIGHT + 5) : P(PURPLE, 4 + ring);
}

/* Выход: красная табличка со стрелкой на тёмной стене, большая кнопка. */
static uint8_t t_exit(int32_t u, int32_t v)
{
    if (v >= 6 && v < 24 && u >= 8 && u < 56) {
        const int32_t arrow = (v >= 13 && v < 17 && u >= 16 && u < 40) || (u >= 40 && u < 48 && (v - 15 < 48 - u) && (15 - v < 48 - u));
        return arrow ? (uint8_t)BN_PAL_FULLBRIGHT : (uint8_t)(BN_PAL_FULLBRIGHT + 3);
    }
    if (in_circle(u, v, 32, 44, 12)) return P(BRICK, 12 - (sq(u - 28) + sq(v - 40) > 40));
    if (in_circle(u, v, 32, 44, 15)) return P(METAL, 6);
    return P(METAL, 10 + ((u ^ v) & 1));
}

/* Разбитый фонарь 32×64: столб без лампы, осколки. */
static uint8_t t_lamp_broken(int32_t u, int32_t v)
{
    if (v >= 8 && v < 14 && u >= 11 && u < 21) return ((u + v) & 1) ? P(METAL, 5) : T;
    if (v >= 14 && v < 58 && u >= 14 && u < 18) return P(METAL, 7 + (u == 15));
    if (v >= 58 && u >= 8 && u < 24) return P(METAL, 5 + (v & 1));
    return T;
}

/* Жёлто-чёрные полосы под 45°. */
static uint8_t t_hazard(int32_t u, int32_t v)
{
    return (((u + v) >> 3) & 1) ? P(GOLD, 12) : P(GRAY, 2);
}


typedef bn_tile_def tile_def;

static const tile_def k_tiles[] = {
    { t_brick,    6, 6, 0, 0, 0 },
    { t_floor,    6, 6, 0, 0, 0 },
    { t_ceiling,  6, 6, 0, 0, 0 },
    { t_moss,     6, 6, 0, 0, 0 },
    { t_sky,      8, 7, 0, 0, 0 },
    { t_concrete, 6, 6, 0, 0, 0 },
    { t_planks,   6, 6, 0, 0, 0 },
    { t_metal,    6, 6, 0, 0, 0 },
    { t_letter_f, 6, 6, 0, 0, 0 },
    { t_grate,       6, 6, BN_TILE_MASKED, 0, 0 },
    { t_glass,       6, 6, 0, 0, 0 },
    { t_mirror,      6, 6, BN_TILE_MIRROR, 0, 0 },
    { t_poster,      6, 6, BN_TILE_MASKED, 0, 0 },
    { t_rug,         6, 6, BN_TILE_MASKED, 0, 0 },
    { t_lamp,        5, 6, BN_TILE_MASKED, 0, 0 },
    { t_barrel,      5, 6, BN_TILE_MASKED, 0, 0 },
    { t_sentry0,     6, 6, BN_TILE_MASKED | BN_TILE_ROT5, 0, 0 },
    { t_sentry1,     6, 6, BN_TILE_MASKED, 0, 0 },
    { t_sentry2,     6, 6, BN_TILE_MASKED, 0, 0 },
    { t_sentry3,     6, 6, BN_TILE_MASKED, 0, 0 },
    { t_sentry4,     6, 6, BN_TILE_MASKED, 0, 0 },
    { t_tree,        6, 7, BN_TILE_MASKED, 0, 0 },
    { t_crosshair,   4, 4, BN_TILE_MASKED, 0, 0 },
    { t_viewscreen,  7, 7, 0, 0, 0 },
    { t_hud_panel,   7, 5, 0, 0, 0 },
    /* M5: интерактивный мир */
    { t_effector,    4, 4, BN_TILE_MASKED, 0, 0 },
    { t_locator,     4, 4, BN_TILE_MASKED, 0, 0 },
    { t_switch_off,  6, 6, 0, 0, 0 },
    { t_switch_on,   6, 6, 0, 0, 0 },
    { t_door,        6, 6, 0, 0, 0 },
    { t_door_red,    6, 6, 0, 0, 0 },
    { t_door_blue,   6, 6, 0, 0, 0 },
    { t_crack,       6, 6, 0, 0, 0 },
    { t_rubble,      6, 6, 0, 0, 0 },
    { t_water,       6, 6, 0, 0, 0 },
    { t_conveyor,    6, 6, 0, 0, 0 },
    { t_telepad,     6, 6, 0, 0, 0 },
    { t_exit,        6, 6, 0, 0, 0 },
    { t_lamp_broken, 5, 6, BN_TILE_MASKED, 0, 0 },
    { t_hazard,      6, 6, 0, 0, 0 },
};

int bn_tileset_make_test(bn_tileset *ts)
{
    const int32_t n = BN_PIC_COUNT;
    _Static_assert(sizeof k_tiles / sizeof k_tiles[0] == BN_TILES_M5_FIRST, "k_tiles и BN_PIC_* расходятся");
    size_t total = 0;
    for (int32_t i = 0; i < n; ++i) {
        const tile_def *d = i < BN_TILES_M5_FIRST ? &k_tiles[i] : &bn_sw8_tiles_m5[i - BN_TILES_M5_FIRST];
        total += (size_t)1 << (d->wlog + d->hlog);
    }
    memset(ts, 0, sizeof *ts);
    ts->storage = (uint8_t *)malloc(total);
    if (!ts->storage) return -1;
    size_t at = 0;
    for (int32_t i = 0; i < n; ++i) {
        const tile_def *d = i < BN_TILES_M5_FIRST ? &k_tiles[i] : &bn_sw8_tiles_m5[i - BN_TILES_M5_FIRST];
        bn_tile *t = &ts->tiles[i];
        t->wlog = d->wlog;
        t->hlog = d->hlog;
        t->flags = d->flags;
        t->xoff = d->xoff;
        t->yoff = d->yoff;
        t->data = ts->storage + at;
        at += (size_t)1 << (d->wlog + d->hlog);
        for (int32_t u = 0; u < (1 << d->wlog); ++u)
            for (int32_t v = 0; v < (1 << d->hlog); ++v)
                t->data[(u << d->hlog) | v] = d->fn(u, v);
    }
    ts->count = n;
    return 0;
}

void bn_tileset_free(bn_tileset *ts)
{
    free(ts->storage);
    for (int32_t i = 0; i < ts->npacks; ++i) free(ts->packs[i]);
    memset(ts, 0, sizeof *ts);
}
