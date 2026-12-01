/*
 * test_edui.c — интерфейс редактора (M7.2): события и журнал → правки карты; 2D и 3D; панель
 * свойств; отмена; запись журнала и его воспроизведение; кадры 2D/3D (эталон native = wasm).
 *
 * Эталоны BN_*_FNV меняются только намеренно и с записью в DEVLOG (CLAUDE.md, п. 7).
 */
#include "bn_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bn_hash.h"
#include "editor/bn_edui.h"
#include "edrobot.h"
#include "sim/bn_walk.h"
#include "world/bn_geom.h"
#include "world/bn_map_validate.h"
#include "world/bn_testmaps.h"

/* Приёмка M7: журнал «робота-пользователя» для «вертикального среза» и карта после его
 * воспроизведения (тот же журнал — build/slice.journal, edmacro; в браузере — smoke.cjs). */
#define BN_EDMACRO_JOURNAL_FNV UINT64_C(0xc37f29c9aaa1affb)
#define BN_EDMACRO_WORLD_FNV   UINT64_C(0x256c9077bcb75b71)
#define BN_EDUI_2D_FNV UINT64_C(0xa6f8ab33b754fb5e)
#define BN_EDUI_3D_FNV UINT64_C(0x062f73c1c1a3b38b)

static bn_world *g_w;

static int32_t errors(void)
{
    static bn_val_report r;
    return bn_map_validate(g_w, &r);
}

static int32_t links(void)
{
    int32_t n = 0;
    for (int32_t i = 0; i < g_w->numwalls; ++i) n += g_w->walls[i].nextwall >= 0;
    return n;
}

static uint64_t whash(const bn_world *w) { return bn_world_hash(BN_HASH_INIT, w); }

static int32_t play(bn_edui *ui, const char *text) { return bn_edui_play(ui, text, strlen(text)); }

static void key(bn_edui *ui, int32_t k, uint32_t mods)
{
    bn_ui_event e;
    memset(&e, 0, sizeof e);
    e.type = BN_UI_KEY;
    e.key = k;
    e.mods = mods;
    bn_edui_event(ui, &e);
}

static void ev(bn_edui *ui, uint8_t type, int32_t k, int32_t x, int32_t y, int32_t a)
{
    bn_ui_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.key = k;
    e.x = x;
    e.y = y;
    e.a = a;
    bn_edui_event(ui, &e);
}

static int32_t find_wall(const bn_world *w, bn_coord ax, bn_coord ay, bn_coord bx, bn_coord by)
{
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const bn_wall *p = &w->walls[i], *q = &w->walls[p->point2];
        if (p->x == ax && p->y == ay && q->x == bx && q->y == by) return i;
    }
    return -1;
}

static const char k_two_rooms[] =
    "view 0 0 65536\n"
    "ptr 0 0\nkey SPACE\nptr 1024 0\nkey SPACE\nptr 1024 1024\nkey SPACE\nptr 0 1024\nkey SPACE\nptr 0 0\nkey SPACE\n"
    "ptr 1024 0\nkey SPACE\nptr 2048 0\nkey SPACE\nptr 2048 1024\nkey SPACE\nptr 1024 1024\nkey SPACE\nptr 1024 0\nkey SPACE\n";

static void test_keys(void)
{
    int32_t named = 0;
    for (int32_t k = 1; k < BN_K_COUNT; ++k) {
        const char *n = bn_ui_key_name(k);
        if (strcmp(n, "?") == 0) continue;
        ++named;
        BN_CHECK(bn_ui_key_by_name(n) == k);
    }
    BN_CHECK_EQ_I64(named, 26 + 10 + 24 + 10);
    BN_CHECK(bn_ui_key_by_name("j") == BN_K_A + ('J' - 'A'));
    BN_CHECK(bn_ui_key_by_name("NOPE") == BN_K_NONE);
    BN_CHECK(strcmp(bn_ui_key_name(BN_K_A), "A") == 0 && strcmp(bn_ui_key_name(BN_K_9), "9") == 0);
}

static void test_2d(void)
{
    bn_world_clear(g_w);
    bn_edui *ui = bn_edui_create(g_w, 640, 400);
    BN_CHECK(ui != NULL);
    if (!ui) return;
    bn_edit *ed = bn_edui_edit(ui);

    /* две комнаты с общей стеной — портал */
    BN_CHECK(play(ui, k_two_rooms) == 0);
    BN_CHECK(g_w->numsectors == 2 && g_w->numwalls == 8 && links() == 2 && errors() == 0);
    BN_CHECK(bn_edui_refusals(ui) == 0);

    /* самопересечение — отказ, мир прежний; ESC сбрасывает контур */
    const uint64_t h0 = whash(g_w);
    BN_CHECK(play(ui, "ptr 3000 0\nkey SPACE\nptr 4000 1000\nkey SPACE\nptr 4000 0\nkey SPACE\nptr 3000 1000\nkey SPACE\n"
                      "ptr 3000 0\nkey SPACE\nkey ESC\n") == 0);
    BN_CHECK(bn_edui_refusals(ui) == 1 && whash(g_w) == h0);
    BN_CHECK(play(ui, "bogus line\nkey NOSUCHKEY\n# comment\nwait 30\n\n") == 2);

    /* разбить по диагонали и соединить обратно */
    BN_CHECK(play(ui, "ptr 1024 0\nkey SPACE\nptr 2048 1024\nkey SPACE\n") == 0);
    BN_CHECK(g_w->numsectors == 3 && errors() == 0);
    BN_CHECK(play(ui, "ptr 1800 200\nkey J\nptr 1200 800\nkey J\n") == 0);
    BN_CHECK(g_w->numsectors == 2 && links() == 2 && errors() == 0);

    /* вставить точку, перетащить её, удалить */
    BN_CHECK(play(ui, "ptr 512 0\nkey INSERT\n") == 0);
    BN_CHECK(g_w->numwalls == 9 && find_wall(g_w, 512, 0, 1024, 0) >= 0);
    BN_CHECK(play(ui, "btn 1 1\nptr 512 -256\nbtn 1 0\n") == 0);
    BN_CHECK(find_wall(g_w, 0, 0, 512, -256) >= 0 && errors() == 0);
    BN_CHECK(play(ui, "key DELETE\n") == 0);
    BN_CHECK(g_w->numwalls == 8 && find_wall(g_w, 0, 0, 1024, 0) >= 0);

    /* панель свойств: пол сектора (SHIFT+TAB — сектор под курсором), тень стены (TAB — стена) */
    const int32_t s0 = bn_edit_sector_at(g_w, 300, 300);
    BN_CHECK(play(ui, "ptr 300 300\nkey TAB shift\nkey DOWN\ntext 2048\nkey ENTER\nkey ESC\n") == 0);
    BN_CHECK(s0 >= 0 && g_w->sectors[s0].floor.z == 2048);
    BN_CHECK(play(ui, "ptr 4 512\nkey TAB\nkey DOWN\nkey DOWN\ntext -5\nkey ENTER\nkey ESC\n") == 0);
    const int32_t wl = find_wall(g_w, 0, 1024, 0, 0);
    BN_CHECK(wl >= 0 && g_w->walls[wl].shade == -5);
    int32_t hi = -1, hs = -1;
    BN_CHECK(play(ui, "ptr 1028 512\n") == 0);
    BN_CHECK(bn_edui_hover(ui, &hi, &hs) == BN_UI_HOVER_WALL && g_w->walls[hi].nextwall >= 0);
    BN_CHECK(bn_wall_sector(g_w, hi) == hs);       /* у портала — стена сектора под курсором */

    /* спрайт: поставить и перетащить в соседний сектор */
    BN_CHECK(play(ui, "ptr 400 400\nkey S\n") == 0);
    BN_CHECK(g_w->sprites_used == 1);
    int32_t spr = -1;
    for (int32_t i = 0; i < g_w->sprite_hiwater; ++i) if (bn_sprite_is_used(g_w, i)) spr = i;
    BN_CHECK(spr >= 0 && g_w->sprites[spr].picnum == 16);
    BN_CHECK(play(ui, "btn 1 1\nptr 1500 500\nbtn 1 0\n") == 0);
    BN_CHECK(g_w->sprites[spr].x == 1500 && g_w->sprites[spr].y == 500 && g_w->sprites[spr].sectnum == bn_edit_sector_at(g_w, 1500, 500));
    BN_CHECK(g_w->sprites[spr].z <= 0);    /* высота — в пределах нового сектора (пол 0) */

    /* старт игрока и его угол через панель */
    BN_CHECK(play(ui, "ptr 600 600\nkey P\nkey P shift\nkey END\nkey UP\ntext 512\nkey ENTER\nkey ESC\n") == 0);
    BN_CHECK(g_w->start.x == 600 && g_w->start.y == 600 && g_w->start.sector == s0);
    BN_CHECK(bn_angle_to_build(g_w->start.ang) == 512);

    /* внутренний сектор, удаление сектора и отмена */
    BN_CHECK(play(ui, "ptr 128 128\nkey SPACE\nptr 384 128\nkey SPACE\nptr 384 384\nkey SPACE\nptr 128 384\nkey SPACE\nptr 128 128\nkey SPACE\n") == 0);
    BN_CHECK(g_w->numsectors == 3 && errors() == 0 && bn_edit_sector_at(g_w, 256, 256) == 2);
    const uint64_t h1 = whash(g_w);
    BN_CHECK(play(ui, "ptr 1500 600\nkey DELETE ctrl\n") == 0);
    BN_CHECK(g_w->numsectors == 2 && g_w->sprites_used == 0 && errors() == 0);
    BN_CHECK(play(ui, "key Z ctrl\n") == 0);
    BN_CHECK(whash(g_w) == h1 && g_w->sprites_used == 1);
    BN_CHECK(play(ui, "key Y ctrl\nkey Z ctrl\n") == 0);
    BN_CHECK(whash(g_w) == h1);

    /* запросы приложению */
    BN_CHECK(play(ui, "key S ctrl\nkey E ctrl\nkey F9\n") == 0);
    BN_CHECK(bn_edui_requests(ui) == (BN_UI_REQ_SAVE | BN_UI_REQ_EXPORT | BN_UI_REQ_PLAY));
    BN_CHECK(bn_edui_requests(ui) == 0);
    BN_CHECK(bn_edui_refusals(ui) == 1);
    printf("2D: %d sectors, %d walls, undo %d\n", (int)g_w->numsectors, (int)g_w->numwalls, (int)bn_edit_undo_count(ed));
    bn_edui_destroy(ui);
}

static void test_3d(void)
{
    bn_world_clear(g_w);
    bn_edui *ui = bn_edui_create(g_w, 640, 400);
    BN_CHECK(ui != NULL);
    if (!ui) return;
    BN_CHECK(play(ui, k_two_rooms) == 0);
    const uint64_t h0 = whash(g_w);
    BN_CHECK(play(ui, "ptr 512 512\nkey ENTER\n") == 0);
    BN_CHECK(bn_edui_mode(ui) == BN_UI_MODE_3D);
    bn_camera cam;
    bn_edui_camera(ui, &cam);
    BN_CHECK(cam.x == 512 && cam.y == 512 && cam.sector == bn_edit_sector_at(g_w, 512, 512) && cam.z < 0);

    /* взгляд вдоль +X сквозь портал — дальняя стена второй комнаты */
    const int32_t far = find_wall(g_w, 2048, 0, 2048, 1024);
    BN_CHECK(far >= 0);
    BN_CHECK(play(ui, "look 512 512 -8192 0 0\nkey PLUS\nkey PLUS\nkey RBRACKET\nkey QUOTE\nkey QUOTE shift\n") == 0);
    BN_CHECK(g_w->walls[far].shade == -2 && g_w->walls[far].xpan == 8 * 256);
    const int32_t xr = g_w->walls[far].xrepeat, yr = g_w->walls[far].yrepeat;
    /* выравнивание вдоль контура: следующая стена продолжает текстуру */
    BN_CHECK(play(ui, "key SLASH\n") == 0);
    const int32_t next = g_w->walls[far].point2;
    BN_CHECK(g_w->walls[next].xpan == (uint16_t)(8 * 256 + xr * 8 * 256));
    /* флаги, копирование вида на стену первой комнаты */
    BN_CHECK(play(ui, "key F\nkey B\nkey C ctrl\nlook 512 512 -8192 1024 0\nkey V ctrl\n") == 0);
    const int32_t back = find_wall(g_w, 0, 1024, 0, 0);
    BN_CHECK(back >= 0 && g_w->walls[back].shade == -2 && g_w->walls[back].xrepeat == xr && g_w->walls[back].yrepeat == yr);
    BN_CHECK((g_w->walls[back].cstat & (BN_WALL_XFLIP | BN_WALL_BLOCK)) == (BN_WALL_XFLIP | BN_WALL_BLOCK));
    /* взгляд вниз — пол: высота, тайл, тень (луч под 37°: до пола ~700 единиц) */
    const int32_t s0 = bn_edit_sector_at(g_w, 512, 512);
    const int32_t fpic = g_w->sectors[s0].floor.picnum;
    BN_CHECK(play(ui, "look 100 512 -8192 0 -200\nkey PGDN\nkey PGDN ctrl\nkey PERIOD\nkey MINUS\n") == 0);
    BN_CHECK(g_w->sectors[s0].floor.z == 1024 + 128 && g_w->sectors[s0].floor.picnum == fpic + 1 && g_w->sectors[s0].floor.shade == 1);
    /* взгляд вверх — потолок; панель свойств плоскости */
    BN_CHECK(play(ui, "look 100 512 -8192 0 200\nkey PGUP\nkey TAB\ntext -20000\nkey ENTER\nkey ESC\n") == 0);
    BN_CHECK(g_w->sectors[s0].ceiling.z == -20000);
    BN_CHECK(errors() == 0);
    /* полёт: вперёд 10 кадров */
    for (int i = 0; i < 10; ++i) bn_edui_hold(ui, BN_UI_HOLD_FWD);
    bn_edui_camera(ui, &cam);
    BN_CHECK(cam.x == 100 + 320 && cam.y == 512);
    BN_CHECK(play(ui, "key ENTER\n") == 0);
    BN_CHECK(bn_edui_mode(ui) == BN_UI_MODE_2D);
    /* всё отменяется до двух пустых комнат */
    bn_edit *ed = bn_edui_edit(ui);
    while (bn_edit_undo_count(ed) > 2) key(ui, BN_K_A + ('Z' - 'A'), BN_UI_CTRL);
    BN_CHECK(whash(g_w) == h0);
    BN_CHECK(bn_edui_refusals(ui) == 0);
    bn_edui_destroy(ui);
}

/* События «как от платформы» (экранный указатель, колесо, кнопки), запись журнала и его
 * воспроизведение на пустой карте дают тот же мир. */
static void test_journal(void)
{
    bn_world_clear(g_w);
    bn_edui *ui = bn_edui_create(g_w, 640, 400);
    BN_CHECK(ui != NULL);
    if (!ui) return;
    bn_edui_record(ui, 1);
    static const int32_t sq[5][2] = { { 200, 100 }, { 300, 100 }, { 300, 200 }, { 200, 200 }, { 200, 100 } };
    for (int k = 0; k < 5; ++k) { ev(ui, BN_UI_PTR, 0, sq[k][0], sq[k][1], 0); key(ui, BN_K_SPACE, 0); }
    BN_CHECK(g_w->numsectors == 1);
    ev(ui, BN_UI_WHEEL, 0, 0, 0, 1);
    /* после приближения (точка под курсором на месте) — второй квадрат правее первого */
    static const int32_t sq2[5][2] = { { 450, 250 }, { 550, 250 }, { 550, 330 }, { 450, 330 }, { 450, 250 } };
    for (int k = 0; k < 5; ++k) { ev(ui, BN_UI_PTR, 0, sq2[k][0], sq2[k][1], 0); key(ui, BN_K_SPACE, 0); }
    BN_CHECK(g_w->numsectors == 2 && errors() == 0 && bn_edui_refusals(ui) == 0);
    ev(ui, BN_UI_PTR, 0, 250, 150, 0);
    key(ui, BN_K_A + ('S' - 'A'), 0);
    ev(ui, BN_UI_BUTTON, 1, 0, 0, 1);
    ev(ui, BN_UI_PTR, 0, 240, 160, 0);
    ev(ui, BN_UI_BUTTON, 1, 0, 0, 0);
    key(ui, BN_K_TAB, BN_UI_SHIFT);
    bn_ui_event t;
    memset(&t, 0, sizeof t);
    t.type = BN_UI_TEXT;
    snprintf(t.text, sizeof t.text, "-24576");
    bn_edui_event(ui, &t);
    key(ui, BN_K_ENTER, 0);
    key(ui, BN_K_ESC, 0);
    key(ui, BN_K_ENTER, 0);                    /* 3D */
    for (int i = 0; i < 5; ++i) bn_edui_hold(ui, BN_UI_HOLD_TURNL | BN_UI_HOLD_FWD);
    key(ui, BN_K_PLUS, 0);
    key(ui, BN_K_ENTER, 0);
    BN_CHECK(errors() == 0 && g_w->sprites_used == 1);
    size_t len = 0;
    const char *j = bn_edui_journal(ui, &len);
    BN_CHECK(len > 0 && strlen(j) == len);
    char *copy = (char *)malloc(len + 1);
    BN_CHECK(copy != NULL);
    if (!copy) return;
    memcpy(copy, j, len + 1);
    const uint64_t h = whash(g_w);
    const uint32_t ref = bn_edui_refusals(ui);
    printf("journal: %d bytes, world hash 0x%016llx\n", (int)len, (unsigned long long)h);
    if (getenv("BN_SHOW_JOURNAL")) fputs(copy, stdout);
    bn_edui_destroy(ui);

    bn_world_clear(g_w);
    ui = bn_edui_create(g_w, 320, 200);        /* другой размер кадра — тот же результат */
    BN_CHECK(ui != NULL);
    if (!ui) { free(copy); return; }
    BN_CHECK(bn_edui_play(ui, copy, len) == 0);
    BN_CHECK(whash(g_w) == h && bn_edui_refusals(ui) == ref);
    bn_edui_destroy(ui);
    free(copy);
}

static uint64_t frame_hash(const bn_frame8 *f)
{
    uint64_t h = BN_HASH_INIT;
    for (int32_t y = 0; y < f->height; ++y) h = bn_hash_bytes(h, f->pixels + (size_t)y * (size_t)f->pitch, (size_t)f->width);
    return h;
}

static int32_t colors(const bn_frame8 *f)
{
    uint8_t seen[256] = { 0 };
    int32_t n = 0;
    for (int32_t i = 0; i < f->pitch * f->height; ++i) if (!seen[f->pixels[i]]) { seen[f->pixels[i]] = 1; ++n; }
    return n;
}

static void test_frames(void)
{
    static bn_paldata pd;
    static bn_tileset ts;
    bn_pal_make_base(&pd);
    BN_CHECK(bn_tileset_make_test(&ts) == 0);
    bn_sw8_renderer *r = bn_sw8_renderer_create(&ts, &pd);
    bn_frame8 f;
    f.width = BN_SW8_CLASSIC_W;
    f.height = BN_SW8_CLASSIC_H;
    f.pitch = BN_SW8_CLASSIC_W;
    f.pixels = (uint8_t *)calloc((size_t)f.pitch * (size_t)f.height, 1);
    BN_CHECK(r != NULL && f.pixels != NULL);
    if (!r || !f.pixels) return;
    BN_CHECK(bn_testmap_build(g_w, BN_TESTMAP_SLICE, 0) == 0);
    bn_edui *ui = bn_edui_create(g_w, f.width, f.height);
    BN_CHECK(ui != NULL);
    if (!ui) return;
    /* 2D: наведение на стену, недорисованный контур, панель свойств, подсказка */
    char cmd[160];
    snprintf(cmd, sizeof cmd, "ptr %d %d\nkey TAB\nkey DOWN\n", (int)g_w->start.x, (int)g_w->start.y);
    BN_CHECK(play(ui, cmd) == 0);
    bn_edui_draw(ui, &f, r, &pd);
    const uint64_t h2 = frame_hash(&f);
    const int32_t c2 = colors(&f);
    key(ui, BN_K_ESC, 0);
    key(ui, BN_K_F1, 0);
    bn_edui_draw(ui, &f, r, &pd);
    BN_CHECK(frame_hash(&f) != h2);
    key(ui, BN_K_F1, 0);
    /* 3D со старта */
    snprintf(cmd, sizeof cmd, "ptr %d %d\nkey ENTER\nlook %d %d %d %d 0\n", (int)g_w->start.x, (int)g_w->start.y, (int)g_w->start.x,
             (int)g_w->start.y, (int)(g_w->start.z - 4096), (int)bn_angle_to_build(g_w->start.ang));
    BN_CHECK(play(ui, cmd) == 0);
    bn_edui_draw(ui, &f, r, &pd);
    const uint64_t h3 = frame_hash(&f);
    const int32_t c3 = colors(&f);
    printf("frames: 2D FNV=0x%016llx (%d colors), 3D FNV=0x%016llx (%d colors)\n", (unsigned long long)h2, (int)c2,
           (unsigned long long)h3, (int)c3);
    BN_CHECK(c2 >= 4 && c3 >= 16);
    BN_CHECK_EQ_U64(h2, BN_EDUI_2D_FNV);
    BN_CHECK_EQ_U64(h3, BN_EDUI_3D_FNV);
    bn_edui_destroy(ui);
    bn_sw8_renderer_destroy(r);
    bn_tileset_free(&ts);
    free(f.pixels);
}

/* Приёмка M7: «вертикальный срез» собирается в пустой карте только событиями интерфейса
 * (указатель, клавиши, панель свойств); журнал воспроизводится на другом кадре, карта совпадает
 * с образцом, проходит проверку и проходится ботом. */
static void test_robot_slice(void)
{
    bn_world *ref = bn_world_create(), *w2 = bn_world_create();
    BN_CHECK(ref && w2 && bn_testmap_build(ref, BN_TESTMAP_SLICE, 0) == 0);
    if (!ref || !w2) return;
    bn_world_clear(g_w);
    bn_edui *ui = bn_edui_create(g_w, 640, 400);
    BN_CHECK(ui != NULL);
    if (!ui) return;
    bn_edui_record(ui, 1);
    char err[256];
    const int rc = bn_edrobot_build(ui, ref, err, sizeof err);
    if (rc) printf("robot: %s\n", err);
    BN_CHECK(rc == 0);
    size_t len = 0;
    const char *j = bn_edui_journal(ui, &len);
    int32_t lines = 0;
    for (size_t i = 0; i < len; ++i) lines += j[i] == '\n';
    const uint64_t jh = bn_hash_bytes(BN_HASH_INIT, j, len);

    bn_edui *ui2 = bn_edui_create(w2, 320, 200);
    BN_CHECK(ui2 != NULL);
    if (!ui2) { bn_edui_destroy(ui); return; }
    BN_CHECK(bn_edui_play(ui2, j, len) == 0);
    BN_CHECK(bn_edui_refusals(ui2) == 0);
    char msg[256];
    const int same = bn_edrobot_same_map(ref, w2, msg, sizeof msg);
    if (!same) printf("  %s\n", msg);
    BN_CHECK(same);
    BN_CHECK(bn_edit_check(w2, msg, sizeof msg) == 0);
    const uint64_t wh = whash(w2);
    printf("robot slice: %d journal lines (FNV 0x%016llx), replay world hash 0x%016llx, undo steps %d\n", (int)lines,
           (unsigned long long)jh, (unsigned long long)wh, (int)bn_edit_undo_count(bn_edui_edit(ui2)));
    BN_CHECK_EQ_U64(jh, BN_EDMACRO_JOURNAL_FNV);
    BN_CHECK_EQ_U64(wh, BN_EDMACRO_WORLD_FNV);
    static bn_sim_state sim;
    bn_walk_result res;
    memset(&res, 0, sizeof res);
    bn_walkthrough_run(&sim, w2, 5, 60u * 60u * 6u, NULL, NULL, &res);
    printf("walkthrough on the slice built through the editor UI: %s in %u ticks, kills %d/%d\n",
           res.level_done ? "LEVEL DONE" : "NOT DONE", res.ticks, (int)res.kills, (int)res.kills_total);
    BN_CHECK(res.level_done && !res.dead);
    bn_edui_destroy(ui2);
    bn_edui_destroy(ui);
    bn_world_destroy(w2);
    bn_world_destroy(ref);
}

int main(void)
{
    g_w = bn_world_create();
    BN_CHECK(g_w != NULL);
    if (!g_w) BN_TEST_MAIN_END();
    BN_RUN(test_keys);
    BN_RUN(test_2d);
    BN_RUN(test_3d);
    BN_RUN(test_journal);
    BN_RUN(test_frames);
    BN_RUN(test_robot_slice);
    bn_world_destroy(g_w);
    BN_TEST_MAIN_END();
}
