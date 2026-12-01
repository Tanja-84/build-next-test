/*
 * sw8_testcard.c — тестовый кадр M0 («пустой кадр» с проверками вывода).
 *
 * Что проверяет картинка:
 *   - палитра: все 256 индексов сеткой 16×16 (индекс 255 — маркер прозрачности);
 *   - аспект: эллипс, рассчитанный под пиксель 1:1,2, после растяжения до 4:3
 *     должен выглядеть кругом;
 *   - интерполяция: полоса движется на 6 px за тик с учётом alpha и должна
 *     идти плавно при любой частоте экрана;
 *   - счётчики: TICK, TPS (ожидается 60), FPS.
 * Весь код целочисленный, поэтому кадр побайтно одинаков на native и wasm (tests/unit/test_sw8.c).
 */
#include "sw8.h"
#include "../palette.h"
#include <string.h>

/* ---- шрифт 3×5 (собственный) ------------------------------------------- */
typedef struct { char ch; const char *rows; } glyph;   /* 15 символов '0'/'1', построчно */

static const glyph k_font[] = {
    {'0',"111101101101111"},{'1',"010110010010111"},{'2',"111001111100111"},{'3',"111001111001111"},
    {'4',"101101111001001"},{'5',"111100111001111"},{'6',"111100111101111"},{'7',"111001001010010"},
    {'8',"111101111101111"},{'9',"111101111001111"},
    {'A',"010101111101101"},{'B',"110101110101110"},{'C',"011100100100011"},{'D',"110101101101110"},
    {'E',"111100110100111"},{'F',"111100110100100"},{'G',"011100101101011"},{'H',"101101111101101"},
    {'I',"111010010010111"},{'J',"001001001101010"},{'K',"101101110101101"},{'L',"100100100100111"},
    {'M',"101111111101101"},{'N',"110101101101101"},{'O',"010101101101010"},{'P',"110101110100100"},
    {'Q',"010101101110011"},{'R',"110101110101101"},{'S',"011100010001110"},{'T',"111010010010010"},
    {'U',"101101101101111"},{'V',"101101101101010"},{'W',"101101111111101"},{'X',"101101010101101"},
    {'Y',"101101010010010"},{'Z',"111001010100111"},
    {'-',"000000111000000"},{':',"000010000010000"},{'.',"000000000000010"},{'/',"001001010100100"},
    {'=',"000111000111000"},{'(',"010100100100010"},{')',"010001001001010"},{'+',"000010111010000"},
    {'x',"000101010101000"},
    {'!',"010010010000010"}, {'%',"101001010100101"}, {',',"000000000010100"}, {'?',"111001010000010"},
    /* M7: подписи редактора */
    {'_',"000000000000111"}, {'[',"110100100100110"}, {']',"011001001001011"}, {'>',"100010001010100"},
    {'<',"001010100010001"}, {';',"000010000010100"}, {'\'',"010010000000000"}, {'#',"101111101111101"},
    {'*',"101010111010101"}, {'"',"101101000000000"},
};

static const char *glyph_rows(char c)
{
    for (unsigned i = 0; i < sizeof k_font / sizeof k_font[0]; ++i)
        if (k_font[i].ch == c) return k_font[i].rows;
    return 0;   /* пробел и неизвестные символы */
}

/* ---- примитивы --------------------------------------------------------- */
static void put(bn_frame8 *f, int32_t x, int32_t y, uint8_t c)
{
    if (x >= 0 && y >= 0 && x < f->width && y < f->height) f->pixels[y * f->pitch + x] = c;
}

void bn_sw8_fill_rect(bn_frame8 *f, int32_t x, int32_t y, int32_t w, int32_t h, uint8_t c)
{
    int32_t x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int32_t x1 = x + w > f->width ? f->width : x + w;
    int32_t y1 = y + h > f->height ? f->height : y + h;
    for (int32_t yy = y0; yy < y1; ++yy)
        if (x1 > x0) memset(f->pixels + yy * f->pitch + x0, c, (size_t)(x1 - x0));
}

void bn_sw8_text(bn_frame8 *f, int32_t x, int32_t y, int32_t scale, uint8_t c, const char *s)
{
    for (; *s; ++s, x += 4 * scale) {
        const char *rows = glyph_rows(*s);
        if (!rows) continue;
        for (int r = 0; r < 5; ++r)
            for (int col = 0; col < 3; ++col)
                if (rows[r * 3 + col] == '1')
                    bn_sw8_fill_rect(f, x + col * scale, y + r * scale, scale, scale, c);
    }
}

/* Число в десятичную строку с ведущими нулями (без printf — код целочисленный и переносимый). */
static void fmt_u(char *out, uint32_t v, int digits)
{
    out[digits] = 0;
    for (int i = digits - 1; i >= 0; --i) { out[i] = (char)('0' + v % 10u); v /= 10u; }
}

/* Эллипс-контур: x²/rx² + y²/ry² ≈ 1, целочисленно по строкам. */
static void ellipse(bn_frame8 *f, int32_t cx, int32_t cy, int32_t rx, int32_t ry, uint8_t c)
{
    int64_t rx2 = (int64_t)rx * rx, ry2 = (int64_t)ry * ry;
    int32_t prev = -1;
    for (int32_t dy = -ry; dy <= ry; ++dy) {
        /* half-width = rx * sqrt(1 - dy²/ry²) = sqrt(rx² (ry² - dy²) / ry²) */
        int64_t num = rx2 * (ry2 - (int64_t)dy * dy);
        int32_t hw = 0;
        while ((int64_t)(hw + 1) * (hw + 1) * ry2 <= num) ++hw;
        if (prev < 0) prev = hw;
        int32_t a = hw < prev ? hw : prev, b = hw < prev ? prev : hw;
        for (int32_t k = a; k <= b; ++k) { put(f, cx - k, cy + dy, c); put(f, cx + k, cy + dy, c); }
        prev = hw;
    }
}

void bn_sw8_testcard(bn_frame8 *f, const bn_testcard_params *p)
{
    const int32_t W = f->width, H = f->height;

    /* фон и сетка 40 px */
    bn_sw8_fill_rect(f, 0, 0, W, H, (uint8_t)(BN_TC_RAMP_GRAY + 1));
    for (int32_t x = 0; x < W; x += 40) bn_sw8_fill_rect(f, x, 0, 1, H, (uint8_t)(14 * 16 + 4));
    for (int32_t y = 0; y < H; y += 40) bn_sw8_fill_rect(f, 0, y, W, 1, (uint8_t)(14 * 16 + 4));

    /* заголовок */
    bn_sw8_text(f, 16, 14, 4, BN_TC_WHITE, "BUILD-NEXT  M0");
    bn_sw8_text(f, 16, 42, 2, (uint8_t)(3 * 16 + 15), p->build_id ? "SW8 640x400 - WEBGL2 PRESENT" : "SW8 640x400 - GL33 PRESENT");

    /* палитра 16×16, ячейка 14×10 */
    const int32_t px = 16, py = 72, cw = 14, ch = 10;
    bn_sw8_fill_rect(f, px - 2, py - 2, 16 * cw + 4, 16 * ch + 4, BN_TC_BLACK);
    for (int32_t i = 0; i < 256; ++i)
        bn_sw8_fill_rect(f, px + (i % 16) * cw, py + (i / 16) * ch, cw - 1, ch - 1, (uint8_t)i);

    /* проверка аспекта: пиксель 1:1,2 → по вертикали радиус в 1,2 раза меньше */
    const int32_t rx = 96, ry = rx * 5 / 6;
    ellipse(f, 440, 160, rx, ry, (uint8_t)(6 * 16 + 15));
    ellipse(f, 440, 160, rx - 1, ry - 1, (uint8_t)(6 * 16 + 15));
    bn_sw8_fill_rect(f, 440 - rx, 160, 2 * rx + 1, 1, (uint8_t)(6 * 16 + 9));
    bn_sw8_fill_rect(f, 440, 160 - ry, 1, 2 * ry + 1, (uint8_t)(6 * 16 + 9));
    bn_sw8_text(f, 376, 252, 2, (uint8_t)(6 * 16 + 15), "ROUND = 4:3 OK");

    /* интерполируемая полоса: 6 px за тик, позиция = (tick + alpha) * 6 */
    const int32_t lane_y = 300, lane_h = 36, speed = 6;
    bn_sw8_fill_rect(f, 0, lane_y, W, lane_h, BN_TC_BLACK);
    int64_t pos_q16 = ((int64_t)p->tick << 16) + p->alpha_q16;
    int32_t bx = (int32_t)(((pos_q16 * speed) >> 16) % (W + 24)) - 24;
    bn_sw8_fill_rect(f, bx, lane_y + 4, 24, lane_h - 8, (uint8_t)(BN_TC_ACCENT + 6));

    /* счётчики */
    char num[11], line[40];
    fmt_u(num, p->tick, 8);
    memcpy(line, "TICK ", 5); memcpy(line + 5, num, 9);
    bn_sw8_text(f, 16, 350, 3, BN_TC_WHITE, line);
    fmt_u(num, p->tps, 3);
    memcpy(line, "TPS ", 4); memcpy(line + 4, num, 4);
    bn_sw8_text(f, 280, 350, 3, (uint8_t)(5 * 16 + 15), line);
    fmt_u(num, p->fps, 3);
    memcpy(line, "FPS ", 4); memcpy(line + 4, num, 4);
    bn_sw8_text(f, 440, 350, 3, (uint8_t)(7 * 16 + 15), line);
}
