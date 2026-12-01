/*
 * sw8_voxgen.c — встроенные воксельные модели (M9.6, ADR-0014): генерируются кодом, в целых
 * числах (ADR-0001: без чужих данных; одинаковы на native и wasm). Размеры — как у картинок
 * тех же предметов в тайлах (ширина и высота непрозрачной части): спрайт типа 3 с тем же
 * xrepeat/yrepeat одного размера с «лицом».
 *
 *   фонарь (BN_PIC_LAMP)            12×12×62: основание, столб, плафон с лампой (fullbright —
 *                                   модель светит, ADR-0013);
 *   бочка (BN_PIC_BARREL)           26×26×46: бочка с выпуклостью, обручи, крышка с пробкой;
 *   дерево (BN_PIC_TREE)            56×56×120: ствол с корнями, крона из шаров с «шумом»;
 *   аптечка (BN_PIC_MEDKIT)         16×26×14: белый ящик, светящийся красный крест;
 *   ящик гранат (BN_PIC_WEAPON_GRENADES) 20×28×20: доски, рёбра, жёлтая метка;
 *   ключи (BN_PIC_KEY_RED / _BLUE)  3×16×21: кольцо, стержень, бородка (fullbright).
 */
#include "sw8_vox.h"
#include "sw8_pal.h"
#include "world/bn_pics.h"

/* детерминированный «шум» по точке */
static uint32_t hash3(int32_t x, int32_t y, int32_t z)
{
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

/* квадрат расстояния от центра вокселя i до центра c (полуединицы: 2i + 1 − 2c) */
static int32_t d2h(int32_t i, int32_t c2) { const int32_t d = 2 * i + 1 - c2; return d * d; }

static int lamp(bn_voxmodel *m)
{
    if (bn_voxmodel_init(m, 12, 12, 62)) return -1;
    for (int32_t x = 0; x < 12; ++x)
        for (int32_t y = 0; y < 12; ++y) {
            const int32_t r2 = d2h(x, 12) + d2h(y, 12);
            for (int32_t z = 0; z < 62; ++z) {
                uint8_t c = BN_VOX_EMPTY;
                if (z < 3 && r2 <= 100) c = bn_pal_index(BN_RAMP_STEEL, z == 2 ? 9 : 6);               /* основание */
                else if (z < 48 && r2 <= 8) c = bn_pal_index(BN_RAMP_METAL, 7 + (z % 6 == 0));         /* столб */
                else if (z >= 48 && z < 50 && r2 <= 36) c = bn_pal_index(BN_RAMP_STEEL, 8);             /* держатель */
                else if (z >= 50 && z < 58 && r2 <= 64)                                                 /* плафон */
                    c = r2 <= 20 ? (uint8_t)(BN_PAL_FULLBRIGHT + 0) : (uint8_t)(BN_PAL_FULLBRIGHT + 1);
                else if (z >= 58 && z < 61 && r2 <= 100 - (z - 58) * 30) c = bn_pal_index(BN_RAMP_STEEL, 10); /* колпак */
                else if (z == 61 && r2 <= 8) c = bn_pal_index(BN_RAMP_STEEL, 12);
                if (c != BN_VOX_EMPTY) bn_vox_set(m, x, y, z, c);
            }
        }
    return 0;
}

static int barrel(bn_voxmodel *m)
{
    const int32_t S = 26, H = 46;
    if (bn_voxmodel_init(m, S, S, H)) return -1;
    for (int32_t z = 0; z < H; ++z) {
        /* радиус в полуединицах: 22 у дна и крышки, 26 в середине */
        const int32_t dz = z - H / 2;
        const int32_t rh = 22 + (4 * ((H / 2) * (H / 2) - dz * dz)) / ((H / 2) * (H / 2));
        const int band = (z >= 3 && z < 6) || (z >= 21 && z < 25) || (z >= 39 && z < 42);
        for (int32_t x = 0; x < S; ++x)
            for (int32_t y = 0; y < S; ++y) {
                const int32_t r2 = d2h(x, S) + d2h(y, S);
                if (r2 > rh * rh) continue;
                uint8_t c;
                if (z == H - 1) {                                                  /* крышка */
                    const int32_t b2 = d2h(x, S - 10) + d2h(y, S + 2);             /* пробка ближе к краю */
                    c = r2 > (rh - 3) * (rh - 3) ? bn_pal_index(BN_RAMP_ORANGE, 6)
                      : b2 <= 9 ? bn_pal_index(BN_RAMP_STEEL, 4) : bn_pal_index(BN_RAMP_ORANGE, 9);
                } else if (band) {
                    c = bn_pal_index(BN_RAMP_STEEL, 8 + (int32_t)(hash3(x, y, z) & 1));
                } else {
                    c = bn_pal_index(BN_RAMP_ORANGE, 7 + (int32_t)(hash3(x, y, z) % 3));
                }
                bn_vox_set(m, x, y, z, c);
            }
    }
    return 0;
}

static int tree(bn_voxmodel *m)
{
    const int32_t S = 56, H = 120;
    if (bn_voxmodel_init(m, S, S, H)) return -1;
    /* ствол: радиус от 5 у корней до 3 под кроной, корни — 4 отростка у земли */
    for (int32_t z = 0; z < 80; ++z) {
        const int32_t rh = z < 6 ? 14 - z : (z < 40 ? 9 : 7);
        for (int32_t x = 0; x < S; ++x)
            for (int32_t y = 0; y < S; ++y) {
                const int32_t dx = 2 * x + 1 - S, dy = 2 * y + 1 - S;
                int in = dx * dx + dy * dy <= rh * rh;
                if (z < 4 && ((dx > -6 && dx < 6 && dy * dy < 30 * 30) || (dy > -6 && dy < 6 && dx * dx < 30 * 30))) in = 1;
                if (!in) continue;
                bn_vox_set(m, x, y, z, bn_pal_index(BN_RAMP_WOOD, 4 + (int32_t)(hash3(x, y, z) % 4) + ((z / 7) & 1)));
            }
    }
    /* крона — шары (центр, радиус в полуединицах), края «изъедены» шумом */
    static const int32_t balls[][4] = {
        { 56, 56, 170, 40 }, { 34, 44, 150, 26 }, { 78, 66, 152, 26 }, { 50, 80, 140, 24 },
        { 68, 30, 140, 24 }, { 56, 56, 210, 26 }, { 30, 74, 176, 20 }, { 84, 40, 180, 20 },
    };
    for (int32_t x = 0; x < S; ++x)
        for (int32_t y = 0; y < S; ++y)
            for (int32_t z = 80; z < H; ++z) {
                int32_t best = -1;
                for (int32_t k = 0; k < (int32_t)(sizeof balls / sizeof balls[0]); ++k) {
                    const int32_t dx = 2 * x + 1 - balls[k][0], dy = 2 * y + 1 - balls[k][1], dz = 2 * z + 1 - balls[k][2];
                    const int32_t r = balls[k][3] - (int32_t)(hash3(x, y, z) % 5);
                    const int32_t d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 <= r * r) { const int32_t depth = r * r - d2; if (depth > best) best = depth; }
                }
                if (best < 0) continue;
                const int32_t sh = 5 + (z - 80) / 8 + (int32_t)(hash3(y, z, x) % 3) - (best < 200 ? 1 : 0);
                bn_vox_set(m, x, y, z, bn_pal_index(BN_RAMP_GREEN, sh > 13 ? 13 : sh));
            }
    /* ствол под кроной (до 100) */
    for (int32_t z = 80; z < 100; ++z)
        for (int32_t x = S / 2 - 2; x < S / 2 + 2; ++x)
            for (int32_t y = S / 2 - 2; y < S / 2 + 2; ++y)
                if (!bn_vox_filled(m, x, y, z)) bn_vox_set(m, x, y, z, bn_pal_index(BN_RAMP_WOOD, 5));
    return 0;
}

static int medkit(bn_voxmodel *m)
{
    const int32_t X = 16, Y = 26, Z = 14;
    if (bn_voxmodel_init(m, X, Y, Z)) return -1;
    for (int32_t x = 0; x < X; ++x)
        for (int32_t y = 0; y < Y; ++y)
            for (int32_t z = 0; z < Z; ++z) {
                const int edge = (x == 0 || x == X - 1) + (y == 0 || y == Y - 1) + (z == 0 || z == Z - 1) >= 2;
                uint8_t c = bn_pal_index(BN_RAMP_GRAY, edge ? 11 : 14);
                /* крест на передней (+X) и задней грани и на крышке */
                const int cy = y >= Y / 2 - 6 && y < Y / 2 + 6, cyn = y >= Y / 2 - 2 && y < Y / 2 + 2;
                const int cz = z >= Z / 2 - 5 && z < Z / 2 + 5, czn = z >= Z / 2 - 2 && z < Z / 2 + 2;
                const int cx = x >= X / 2 - 5 && x < X / 2 + 5, cxn = x >= X / 2 - 2 && x < X / 2 + 2;
                if ((x == 0 || x == X - 1) && ((cy && czn) || (cyn && cz))) c = (uint8_t)(BN_PAL_FULLBRIGHT + 3);
                if (z == Z - 1 && ((cy && cxn) || (cyn && cx))) c = (uint8_t)(BN_PAL_FULLBRIGHT + 3);
                if (z == Z - 1 && x >= X / 2 - 1 && x < X / 2 + 1 && (y < 4 || y >= Y - 4)) c = bn_pal_index(BN_RAMP_STEEL, 6);
                bn_vox_set(m, x, y, z, c);
            }
    return 0;
}

static int crate(bn_voxmodel *m)
{
    const int32_t X = 20, Y = 28, Z = 20;
    if (bn_voxmodel_init(m, X, Y, Z)) return -1;
    for (int32_t x = 0; x < X; ++x)
        for (int32_t y = 0; y < Y; ++y)
            for (int32_t z = 0; z < Z; ++z) {
                const int ex = x < 2 || x >= X - 2, ey = y < 2 || y >= Y - 2, ez = z < 2 || z >= Z - 2;
                uint8_t c;
                if (ex + ey + ez >= 2) c = bn_pal_index(BN_RAMP_METAL, 6 + (int32_t)(hash3(x, y, z) & 1));      /* рёбра */
                else {
                    /* доски: полосы по высоте, щели между ними темнее */
                    const int32_t plank = z % 6;
                    c = bn_pal_index(BN_RAMP_WOOD, plank == 0 ? 4 : 8 + (int32_t)(hash3(x, y, z / 6) % 3));
                }
                /* жёлтая метка на передней грани (+X): ромб */
                const int32_t my = y - Y / 2, mz = z - Z / 2;
                if (x == X - 1 && (my < 0 ? -my : my) + (mz < 0 ? -mz : mz) <= 4 && !(ey || ez)) c = bn_pal_index(BN_RAMP_GOLD, 11);
                bn_vox_set(m, x, y, z, c);
            }
    return 0;
}

static int key(bn_voxmodel *m, uint8_t col)
{
    const int32_t X = 3, Y = 16, Z = 21;
    if (bn_voxmodel_init(m, X, Y, Z)) return -1;
    for (int32_t y = 0; y < Y; ++y)
        for (int32_t z = 0; z < Z; ++z) {
            const int32_t r2 = d2h(y, Y) + (2 * z + 1 - 2 * 15) * (2 * z + 1 - 2 * 15);   /* кольцо: центр y 8, z 15 */
            int in = r2 <= 12 * 12 && r2 >= 6 * 6;
            if (y >= 7 && y < 9 && z < 10) in = 1;                                       /* стержень */
            if (y >= 9 && y < 12 && (z == 1 || z == 2 || z == 4 || z == 5)) in = 1;     /* бородка */
            if (!in) continue;
            for (int32_t x = 0; x < X; ++x) bn_vox_set(m, x, y, z, x == 1 ? col : bn_pal_index(BN_RAMP_GOLD, 9));
        }
    return 0;
}

int bn_voxset_make_builtin(bn_voxset *vs)
{
    static const int32_t tiles[] = { BN_PIC_LAMP, BN_PIC_BARREL, BN_PIC_TREE, BN_PIC_MEDKIT, BN_PIC_WEAPON_GRENADES,
                                     BN_PIC_KEY_RED, BN_PIC_KEY_BLUE };
    for (int32_t i = 0; i < (int32_t)(sizeof tiles / sizeof tiles[0]); ++i) {
        bn_voxmodel m;
        int rc;
        switch (i) {
        case 0: rc = lamp(&m); break;
        case 1: rc = barrel(&m); break;
        case 2: rc = tree(&m); break;
        case 3: rc = medkit(&m); break;
        case 4: rc = crate(&m); break;
        case 5: rc = key(&m, (uint8_t)(BN_PAL_FULLBRIGHT + 3)); break;
        default: rc = key(&m, (uint8_t)(BN_PAL_FULLBRIGHT + 6)); break;
        }
        if (rc) return -1;
        const int32_t k = bn_voxset_add(vs, &m);
        if (k < 0) { bn_voxmodel_free(&m); return -1; }
        if (bn_voxset_bind(vs, tiles[i], k)) return -1;
    }
    return 0;
}
