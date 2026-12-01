/*
 * edui.c — интерфейс редактора карт (см. bn_edui.h, раскладка — docs/editor.md).
 */
#include "bn_edui.h"
#include "core/bn_fixed.h"
#include "render/palette.h"
#include "render/sw8/sw8_map2d.h"
#include "world/bn_geom.h"
#include "world/bn_ray.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DRAW     1024
#define JOURNAL_MAX  ((size_t)8 << 20)
#define HOVER_PX     8
#define EYE_Z        8192                /* камера 3D над полом, Z-единицы */

/* цвета (в 2D — тестовая палитра, в 3D — базовая; белый и акцент есть в обеих) */
#define C_BG      ((uint8_t)0)
#define C_GRID    ((uint8_t)(0 * 16 + 3))
#define C_TEXT    ((uint8_t)BN_TC_WHITE)
#define C_DIM     ((uint8_t)(0 * 16 + 9))
#define C_ACCENT  ((uint8_t)(BN_TC_ACCENT + 6))
#define C_DRAW    ((uint8_t)(5 * 16 + 13))
#define C_JOIN    ((uint8_t)(9 * 16 + 13))
#define C_PANEL   ((uint8_t)(0 * 16 + 1))

enum { HK_NONE = BN_UI_HOVER_NONE, HK_VERTEX = BN_UI_HOVER_VERTEX, HK_WALL = BN_UI_HOVER_WALL,
       HK_SPRITE = BN_UI_HOVER_SPRITE, HK_SECTOR = BN_UI_HOVER_SECTOR };

static int64_t bn_clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
enum { AK_NONE = 0, AK_WALL, AK_PLANE, AK_SPRITE };

struct bn_edui {
    bn_world *w;
    bn_edit  *ed;
    int32_t   fw, fh, mode;
    bn_map2d_view view;
    int32_t   grid;
    bn_coord  cx, cy;
    int32_t   hover, hover_index, hover_sector;
    bn_coord  hvx, hvy;
    bn_point  draw[MAX_DRAW];
    int32_t   ndraw;
    int32_t   drag, drag_sprite;
    bn_coord  dragx, dragy;
    int32_t   join_first;
    int32_t   last_pic;
    bn_camera cam;
    int32_t   aim, aim_index, aim_plane;
    int32_t   panel, pkind, pindex, pfield;
    char      ptext[16];
    int32_t   help;
    int32_t   clip_kind;
    int32_t   clip[16];
    char      msg[112];
    uint32_t  req, refusals;
    int32_t   recording;
    char     *jbuf;
    size_t    jlen, jcap;
    bn_coord  rx, ry;
    int32_t   rptr, rview;
    bn_map2d_view rv;
    bn_camera rcam;
    int32_t   rlook;
};

/* ---- клавиши ---- */

static const char *const k_names[BN_K_COUNT] = {
    [BN_K_SPACE] = "SPACE", [BN_K_ENTER] = "ENTER", [BN_K_ESC] = "ESC", [BN_K_TAB] = "TAB",
    [BN_K_BACKSPACE] = "BACKSPACE", [BN_K_DELETE] = "DELETE", [BN_K_INSERT] = "INSERT", [BN_K_LEFT] = "LEFT",
    [BN_K_RIGHT] = "RIGHT", [BN_K_UP] = "UP", [BN_K_DOWN] = "DOWN", [BN_K_PGUP] = "PGUP", [BN_K_PGDN] = "PGDN",
    [BN_K_HOME] = "HOME", [BN_K_END] = "END", [BN_K_PLUS] = "PLUS", [BN_K_MINUS] = "MINUS", [BN_K_COMMA] = "COMMA",
    [BN_K_PERIOD] = "PERIOD", [BN_K_SLASH] = "SLASH", [BN_K_LBRACKET] = "LBRACKET", [BN_K_RBRACKET] = "RBRACKET",
    [BN_K_SEMICOLON] = "SEMICOLON", [BN_K_QUOTE] = "QUOTE", [BN_K_F1] = "F1", [BN_K_F2] = "F2", [BN_K_F3] = "F3",
    [BN_K_F4] = "F4", [BN_K_F5] = "F5", [BN_K_F6] = "F6", [BN_K_F7] = "F7", [BN_K_F8] = "F8", [BN_K_F9] = "F9",
    [BN_K_F10] = "F10",
};

const char *bn_ui_key_name(int32_t key)
{
    static char one[2][2] = { { 0, 0 }, { 0, 0 } };
    static int which;
    if (key >= BN_K_A && key <= BN_K_Z) { which ^= 1; one[which][0] = (char)('A' + key - BN_K_A); return one[which]; }
    if (key >= BN_K_0 && key <= BN_K_9) { which ^= 1; one[which][0] = (char)('0' + key - BN_K_0); return one[which]; }
    return key > 0 && key < BN_K_COUNT && k_names[key] ? k_names[key] : "?";
}

int32_t bn_ui_key_by_name(const char *name)
{
    if (name[0] && !name[1]) {
        if (name[0] >= 'A' && name[0] <= 'Z') return BN_K_A + (name[0] - 'A');
        if (name[0] >= 'a' && name[0] <= 'z') return BN_K_A + (name[0] - 'a');
        if (name[0] >= '0' && name[0] <= '9') return BN_K_0 + (name[0] - '0');
    }
    for (int32_t k = 0; k < BN_K_COUNT; ++k) if (k_names[k] && strcmp(k_names[k], name) == 0) return k;
    return BN_K_NONE;
}

/* ---- журнал ---- */

static void jappend(bn_edui *ui, const char *s)
{
    const size_t n = strlen(s);
    if (ui->jlen + n + 1 > JOURNAL_MAX) return;
    if (ui->jlen + n + 1 > ui->jcap) {
        size_t cap = ui->jcap ? ui->jcap * 2 : 4096;
        while (cap < ui->jlen + n + 1) cap *= 2;
        char *b = (char *)realloc(ui->jbuf, cap);
        if (!b) return;
        ui->jbuf = b;
        ui->jcap = cap;
    }
    memcpy(ui->jbuf + ui->jlen, s, n + 1);
    ui->jlen += n;
}

static int32_t build_ang(bn_angle a) { return (int32_t)((a + (1u << 20)) >> 21) & 2047; }

/* перед действием — где был курсор или камера (если изменились) */
static void jpos(bn_edui *ui)
{
    char line[96];
    if (ui->mode == BN_UI_MODE_2D) {
        const bn_map2d_view *v = &ui->view;
        if (!ui->rview || ui->rv.world_cx != v->world_cx || ui->rv.world_cy != v->world_cy || ui->rv.scale_q16 != v->scale_q16) {
            snprintf(line, sizeof line, "view %d %d %d\n", (int)v->world_cx, (int)v->world_cy, (int)v->scale_q16);
            jappend(ui, line);
            ui->rv = *v;
            ui->rview = 1;
        }
        if (ui->rptr && ui->rx == ui->cx && ui->ry == ui->cy) return;
        snprintf(line, sizeof line, "ptr %d %d\n", (int)ui->cx, (int)ui->cy);
        ui->rx = ui->cx; ui->ry = ui->cy; ui->rptr = 1;
    } else {
        if (ui->rlook && memcmp(&ui->rcam, &ui->cam, sizeof ui->cam) == 0) return;
        snprintf(line, sizeof line, "look %d %d %d %d %d\n", (int)ui->cam.x, (int)ui->cam.y, (int)ui->cam.z,
                 (int)build_ang(ui->cam.ang), (int)ui->cam.horiz);
        ui->rcam = ui->cam; ui->rlook = 1;
    }
    jappend(ui, line);
}

static void jevent(bn_edui *ui, const bn_ui_event *e)
{
    if (!ui->recording) return;
    char line[96];
    switch (e->type) {
    case BN_UI_KEY:
        jpos(ui);
        snprintf(line, sizeof line, "key %s%s%s%s\n", bn_ui_key_name(e->key), (e->mods & BN_UI_CTRL) ? " ctrl" : "",
                 (e->mods & BN_UI_SHIFT) ? " shift" : "", (e->mods & BN_UI_ALT) ? " alt" : "");
        jappend(ui, line);
        break;
    case BN_UI_BUTTON:
        jpos(ui);
        snprintf(line, sizeof line, "btn %d %d\n", (int)e->key, (int)e->a);
        jappend(ui, line);
        break;
    case BN_UI_TEXT:
        snprintf(line, sizeof line, "text %s\n", e->text);
        jappend(ui, line);
        break;
    default:
        break;
    }
}

void bn_edui_record(bn_edui *ui, int on)
{
    ui->recording = on;
    if (on) {
        ui->jlen = 0;
        if (ui->jbuf) ui->jbuf[0] = '\0';
        ui->rptr = ui->rlook = ui->rview = 0;
        jappend(ui, "# Build-Next editor journal\n");
    }
}

void bn_edui_note(bn_edui *ui, const char *line)
{
    if (!ui->recording) return;
    jappend(ui, line);
    jappend(ui, "\n");
}

const char *bn_edui_journal(const bn_edui *ui, size_t *len)
{
    if (len) *len = ui->jlen;
    return ui->jbuf ? ui->jbuf : "";
}

/* ---- общее ---- */

static void say(bn_edui *ui, const char *s) { snprintf(ui->msg, sizeof ui->msg, "%s", s); }

static int check(bn_edui *ui, int rc, const char *ok)
{
    if (rc) { ui->refusals++; snprintf(ui->msg, sizeof ui->msg, "! %s", bn_edit_error(ui->ed)); }
    else if (ok) say(ui, ok);
    return rc;
}

void bn_edui_message(bn_edui *ui, const char *msg) { say(ui, msg); }
uint32_t bn_edui_refusals(const bn_edui *ui) { return ui->refusals; }
bn_edit *bn_edui_edit(bn_edui *ui) { return ui->ed; }
int32_t bn_edui_mode(const bn_edui *ui) { return ui->mode; }
void bn_edui_camera(const bn_edui *ui, bn_camera *out) { *out = ui->cam; }
void bn_edui_cursor(const bn_edui *ui, bn_coord *x, bn_coord *y) { *x = ui->cx; *y = ui->cy; }

int32_t bn_edui_hover(const bn_edui *ui, int32_t *index, int32_t *sector)
{
    if (index) *index = ui->hover_index;
    if (sector) *sector = ui->hover_sector;
    return ui->hover;
}

uint32_t bn_edui_requests(bn_edui *ui)
{
    const uint32_t r = ui->req;
    ui->req = 0;
    return r;
}

void bn_edui_fit(bn_edui *ui)
{
    bn_frame8 f;
    memset(&f, 0, sizeof f);
    f.width = ui->fw;
    f.height = ui->fh - 24;
    if (!ui->w->derived_ok) bn_world_rebuild_derived(ui->w);
    bn_map2d_fit(ui->w, &f, 24, &ui->view);
    if (ui->w->numsectors == 0) ui->view.scale_q16 = 1 << 12;   /* пустая карта: 16 единиц на пиксель */
}

bn_edui *bn_edui_create(bn_world *w, int32_t frame_w, int32_t frame_h)
{
    bn_edui *ui = (bn_edui *)calloc(1, sizeof *ui);
    if (!ui) return NULL;
    ui->w = w;
    ui->ed = bn_edit_create(w);
    if (!ui->ed) { free(ui); return NULL; }
    ui->fw = frame_w;
    ui->fh = frame_h;
    ui->grid = 64;
    ui->join_first = -1;
    ui->last_pic = 16;
    ui->drag_sprite = -1;
    ui->hover_sector = -1;
    bn_edui_fit(ui);
    ui->cam.x = w->start.x; ui->cam.y = w->start.y; ui->cam.z = w->start.z;
    ui->cam.ang = w->start.ang;
    ui->cam.sector = w->start.sector;
    say(ui, "F1 - help");
    return ui;
}

void bn_edui_destroy(bn_edui *ui)
{
    if (!ui) return;
    bn_edit_destroy(ui->ed);
    free(ui->jbuf);
    free(ui);
}

/* ---- 2D: координаты, наведение ---- */

static void w2s(const bn_edui *ui, int64_t x, int64_t y, int64_t *sx, int64_t *sy)
{
    const bn_map2d_view *v = &ui->view;
    *sx = v->screen_cx + (((x - v->world_cx) * v->scale_q16) >> 16);
    *sy = v->screen_cy + ((((y - v->world_cy) * v->scale_q16) >> 16) * 5) / 6;
}

static void s2w(const bn_edui *ui, int32_t sx, int32_t sy, int64_t *x, int64_t *y)
{
    const bn_map2d_view *v = &ui->view;
    *x = v->world_cx + bn_muldiv64((int64_t)sx - v->screen_cx, 65536, v->scale_q16);
    *y = v->world_cy + bn_muldiv64(((int64_t)sy - v->screen_cy) * 6, 65536, (int64_t)v->scale_q16 * 5);
}

static int64_t hover_units(const bn_edui *ui) { return bn_muldiv64(HOVER_PX, 65536, ui->view.scale_q16) + 1; }

/* Квадрат расстояния от точки до отрезка стены. */
static int64_t dist2_wall(const bn_world *w, int32_t i, int64_t x, int64_t y)
{
    const bn_wall *a = &w->walls[i], *b = &w->walls[a->point2];
    const int64_t dx = (int64_t)b->x - a->x, dy = (int64_t)b->y - a->y, len2 = dx * dx + dy * dy;
    int64_t px = a->x, py = a->y;
    if (len2 > 0) {
        int64_t t = (x - a->x) * dx + (y - a->y) * dy;
        if (t < 0) t = 0;
        if (t > len2) t = len2;
        px = a->x + bn_muldiv64(dx, t, len2);
        py = a->y + bn_muldiv64(dy, t, len2);
    }
    return (x - px) * (x - px) + (y - py) * (y - py);
}

static int32_t wall_sector(const bn_world *w, int32_t wall)
{
    if (w->derived_ok && w->wall_sect) return w->wall_sect[wall];
    for (int32_t s = 0; s < w->numsectors; ++s)
        if (wall >= w->sectors[s].wallptr && wall < w->sectors[s].wallptr + w->sectors[s].wallnum) return s;
    return -1;
}

static void update_hover(bn_edui *ui)
{
    const bn_world *w = ui->w;
    const int64_t thr = hover_units(ui), thr2 = thr * thr;
    ui->hover = HK_NONE;
    ui->hover_index = -1;
    ui->hover_sector = w->numsectors ? bn_edit_sector_at(w, ui->cx, ui->cy) : -1;
    int64_t best = thr2 + 1;
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const int64_t dx = (int64_t)w->walls[i].x - ui->cx, dy = (int64_t)w->walls[i].y - ui->cy, d = dx * dx + dy * dy;
        if (d < best) { best = d; ui->hover = HK_VERTEX; ui->hover_index = i; ui->hvx = w->walls[i].x; ui->hvy = w->walls[i].y; }
    }
    if (ui->hover) return;
    for (int32_t i = 0; i < w->sprite_hiwater; ++i) {
        if (!bn_sprite_is_used(w, i)) continue;
        const int64_t dx = (int64_t)w->sprites[i].x - ui->cx, dy = (int64_t)w->sprites[i].y - ui->cy, d = dx * dx + dy * dy;
        /* спрайты в одной точке: берётся последний (обычно только что поставленный) */
        if (d < best || (d == best && ui->hover == HK_SPRITE)) { best = d; ui->hover = HK_SPRITE; ui->hover_index = i; }
    }
    if (ui->hover) return;
    /* стены рядом: сначала стены сектора под курсором (у портала две стены на одном отрезке), потом ближняя */
    int32_t bw = -1, bin = 0;
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const int64_t d = dist2_wall(w, i, ui->cx, ui->cy);
        if (d > thr2) continue;
        const int in = ui->hover_sector >= 0 && wall_sector(w, i) == ui->hover_sector;
        if (bw < 0 || in > bin || (in == bin && d < best)) { best = d; bw = i; bin = in; }
    }
    if (bw >= 0) { ui->hover = HK_WALL; ui->hover_index = bw; return; }
    if (ui->hover_sector >= 0) { ui->hover = HK_SECTOR; ui->hover_index = ui->hover_sector; }
}

/* Указатель на экране → курсор: к вершине рядом, иначе к сетке. */
static void pointer_screen(bn_edui *ui, int32_t sx, int32_t sy)
{
    int64_t x, y;
    s2w(ui, sx, sy, &x, &y);
    const int64_t thr = hover_units(ui);
    int64_t best = thr * thr + 1;
    int found = 0;
    for (int32_t i = 0; i < ui->w->numwalls; ++i) {
        const int64_t dx = ui->w->walls[i].x - x, dy = ui->w->walls[i].y - y, d = dx * dx + dy * dy;
        if (d < best) { best = d; ui->cx = ui->w->walls[i].x; ui->cy = ui->w->walls[i].y; found = 1; }
    }
    if (!found) {
        if (ui->grid > 0) {
            const int64_t g = ui->grid;
            x = (x >= 0 ? x + g / 2 : x - g / 2) / g * g;
            y = (y >= 0 ? y + g / 2 : y - g / 2) / g * g;
        }
        ui->cx = (bn_coord)bn_clamp64(x, -BN_COORD_HARD_LIMIT + 1, BN_COORD_HARD_LIMIT - 1);
        ui->cy = (bn_coord)bn_clamp64(y, -BN_COORD_HARD_LIMIT + 1, BN_COORD_HARD_LIMIT - 1);
    }
    update_hover(ui);
}

/* ---- 2D: действия ---- */

static int is_vertex(const bn_world *w, bn_coord x, bn_coord y)
{
    int32_t t;
    return bn_edit_walls_at(w, x, y, &t, 1) > 0;
}

/* Сектор, у которого обе точки — вершины, а середина первого отрезка — внутри. */
static int32_t split_candidate(const bn_edui *ui, bn_coord ex, bn_coord ey)
{
    const bn_world *w = ui->w;
    const bn_point *a = &ui->draw[0], *b = ui->ndraw > 1 ? &ui->draw[1] : NULL;
    const bn_coord bx = b ? b->x : ex, by = b ? b->y : ey;
    const bn_coord mx = (bn_coord)(((int64_t)a->x + bx) / 2), my = (bn_coord)(((int64_t)a->y + by) / 2);
    for (int32_t i = 0; i < w->numwalls; ++i) if (dist2_wall(w, i, mx, my) == 0) return -1;
    const int32_t s = bn_edit_sector_at(w, mx, my);
    if (s < 0) return -1;
    int fa = 0, fb = 0;
    for (int32_t i = w->sectors[s].wallptr; i < w->sectors[s].wallptr + w->sectors[s].wallnum; ++i) {
        fa |= w->walls[i].x == a->x && w->walls[i].y == a->y;
        fb |= w->walls[i].x == ex && w->walls[i].y == ey;
    }
    return fa && fb ? s : -1;
}

static void key_space(bn_edui *ui)
{
    const bn_coord x = ui->cx, y = ui->cy;
    if (ui->ndraw == 0) {
        ui->draw[0].x = x; ui->draw[0].y = y;
        ui->ndraw = 1;
        say(ui, "drawing: SPACE adds a corner, the first corner closes, BACKSPACE/ESC");
        return;
    }
    if (x == ui->draw[0].x && y == ui->draw[0].y) {
        if (ui->ndraw < 3) { say(ui, "! a sector needs at least 3 corners"); return; }
        int32_t s = -1;
        if (!check(ui, bn_edit_add_sector(ui->ed, ui->draw, ui->ndraw, &s), "sector added")) ui->ndraw = 0;
        return;
    }
    if (is_vertex(ui->w, x, y) && is_vertex(ui->w, ui->draw[0].x, ui->draw[0].y)) {
        const int32_t s = split_candidate(ui, x, y);
        if (s >= 0) {
            if (ui->ndraw + 1 > MAX_DRAW) return;
            ui->draw[ui->ndraw].x = x; ui->draw[ui->ndraw].y = y;
            if (!check(ui, bn_edit_split_sector(ui->ed, s, ui->draw, ui->ndraw + 1), "sector split")) ui->ndraw = 0;
            return;
        }
    }
    for (int32_t i = 1; i < ui->ndraw; ++i)
        if (ui->draw[i].x == x && ui->draw[i].y == y) { say(ui, "! this corner is already in the outline"); return; }
    if (ui->ndraw >= MAX_DRAW) { say(ui, "! too many corners"); return; }
    ui->draw[ui->ndraw].x = x; ui->draw[ui->ndraw].y = y;
    ui->ndraw++;
}

static void open_panel(bn_edui *ui, int kind, int32_t index, int32_t field)
{
    ui->panel = 1;
    ui->pkind = kind;
    ui->pindex = index;
    ui->pfield = field;
    ui->ptext[0] = '\0';
}

static void open_panel_hover(bn_edui *ui, int sector)
{
    if (sector) {
        if (ui->hover_sector >= 0) open_panel(ui, BN_EK_SECTOR, ui->hover_sector, 0);
        else say(ui, "! the cursor is not inside a sector");
        return;
    }
    switch (ui->hover) {
    case HK_SPRITE: open_panel(ui, BN_EK_SPRITE, ui->hover_index, 0); return;
    case HK_WALL:   open_panel(ui, BN_EK_WALL, ui->hover_index, 0); return;
    case HK_VERTEX: open_panel(ui, BN_EK_WALL, ui->hover_index, 0); return;
    default:
        if (ui->hover_sector >= 0) open_panel(ui, BN_EK_SECTOR, ui->hover_sector, 0);
        else say(ui, "! nothing under the cursor");
    }
}

/* Масштаб ×2 или ÷2; точка под курсором остаётся на месте экрана. */
static void zoom(bn_edui *ui, int in)
{
    const int64_t old = ui->view.scale_q16;
    const int64_t s = bn_clamp64(in ? old * 2 : old / 2, 16, 1 << 22);
    if (s == old) return;
    ui->view.world_cx = (bn_coord)(ui->cx - bn_muldiv64((int64_t)ui->cx - ui->view.world_cx, old, s));
    ui->view.world_cy = (bn_coord)(ui->cy - bn_muldiv64((int64_t)ui->cy - ui->view.world_cy, old, s));
    ui->view.scale_q16 = (int32_t)s;
}

static void to_3d(bn_edui *ui)
{
    bn_world *w = ui->w;
    if (!w->numsectors) { say(ui, "! draw a sector first"); return; }
    int32_t s = bn_edit_sector_at(w, ui->cx, ui->cy);
    bn_camera c = ui->cam;
    if (s >= 0) { c.x = ui->cx; c.y = ui->cy; }
    else { c.x = w->start.x; c.y = w->start.y; s = bn_updatesector(w, c.x, c.y, -1); }
    if (s < 0) { say(ui, "! no sector to stand in"); return; }
    bn_coord cz, fz;
    bn_getzsofslope(w, s, c.x, c.y, &cz, &fz);
    c.z = fz - EYE_Z > cz ? fz - EYE_Z : (cz + fz) / 2;
    c.sector = s;
    ui->cam = c;
    ui->mode = BN_UI_MODE_3D;
    ui->ndraw = 0;
    say(ui, "3D: arrows/WASD fly, E/Q up/down, ENTER - back to 2D");
}

static void key_2d(bn_edui *ui, int32_t key, uint32_t mods)
{
    bn_edit *ed = ui->ed;
    const int ctrl = (mods & BN_UI_CTRL) != 0;
    switch (key) {
    case BN_K_SPACE: key_space(ui); break;
    case BN_K_BACKSPACE: if (ui->ndraw) ui->ndraw--; break;
    case BN_K_ESC: ui->ndraw = 0; ui->join_first = -1; say(ui, "cancelled"); break;
    case BN_K_INSERT:
        if (ui->hover == HK_WALL) check(ui, bn_edit_insert_point(ed, ui->hover_index, ui->cx, ui->cy), "corner inserted");
        else say(ui, "! point at a wall to insert a corner");
        break;
    case BN_K_DELETE:
        if (ctrl) {
            if (ui->hover_sector >= 0) check(ui, bn_edit_delete_sector(ed, ui->hover_sector), "sector deleted");
        } else if (ui->hover == HK_VERTEX) check(ui, bn_edit_delete_point(ed, ui->hvx, ui->hvy), "corner deleted");
        else if (ui->hover == HK_SPRITE) check(ui, bn_edit_delete_sprite(ed, ui->hover_index), "sprite deleted");
        else say(ui, "! DELETE: corner or sprite; CTRL+DELETE: sector");
        break;
    case BN_K_A + ('J' - 'A'):
        if (ui->hover_sector < 0) { say(ui, "! point inside a sector"); break; }
        if (ui->join_first < 0) { ui->join_first = ui->hover_sector; say(ui, "join: J on the neighbouring sector"); }
        else { check(ui, bn_edit_join_sectors(ed, ui->join_first, ui->hover_sector), "sectors joined"); ui->join_first = -1; }
        break;
    case BN_K_A + ('S' - 'A'):
        if (ctrl) { ui->req |= BN_UI_REQ_SAVE; break; }
        { int32_t i = -1; check(ui, bn_edit_add_sprite(ed, ui->cx, ui->cy, ui->last_pic, &i), "sprite added"); }
        break;
    case BN_K_A + ('P' - 'A'): {
        if (mods & BN_UI_SHIFT) { open_panel(ui, BN_EK_START, 0, 0); break; }
        const bn_world *w = ui->w;
        bn_coord z = w->start.z;
        if (ui->hover_sector >= 0) {            /* высота — в пределах нового сектора */
            bn_coord cz, fz;
            bn_getzsofslope(w, ui->hover_sector, ui->cx, ui->cy, &cz, &fz);
            if (z > fz || z < cz) z = fz;
        }
        check(ui, bn_edit_set_start(ed, ui->cx, ui->cy, z, build_ang(w->start.ang)), "player start placed");
        break;
    }
    case BN_K_A + ('G' - 'A'):
        ui->grid = ui->grid == 0 ? 8 : ui->grid >= 1024 ? 0 : ui->grid * 2;
        { char m[32]; snprintf(m, sizeof m, "grid %d", (int)ui->grid); say(ui, ui->grid ? m : "grid off"); }
        break;
    case BN_K_PLUS: zoom(ui, 1); break;
    case BN_K_MINUS: zoom(ui, 0); break;
    case BN_K_LEFT:  ui->view.world_cx -= (bn_coord)bn_muldiv64(ui->fw / 8, 65536, ui->view.scale_q16); break;
    case BN_K_RIGHT: ui->view.world_cx += (bn_coord)bn_muldiv64(ui->fw / 8, 65536, ui->view.scale_q16); break;
    case BN_K_UP:    ui->view.world_cy -= (bn_coord)bn_muldiv64(ui->fh / 8, 65536, ui->view.scale_q16); break;
    case BN_K_DOWN:  ui->view.world_cy += (bn_coord)bn_muldiv64(ui->fh / 8, 65536, ui->view.scale_q16); break;
    case BN_K_HOME: bn_edui_fit(ui); break;
    case BN_K_TAB: open_panel_hover(ui, (mods & BN_UI_SHIFT) != 0); break;
    case BN_K_A + ('E' - 'A'):
        if (ctrl) ui->req |= BN_UI_REQ_EXPORT;
        else open_panel_hover(ui, 0);
        break;
    case BN_K_ENTER: to_3d(ui); break;
    default: break;
    }
}

/* ---- 3D ---- */

static void update_aim(bn_edui *ui)
{
    const bn_camera *c = &ui->cam;
    ui->aim = AK_NONE;
    ui->aim_index = -1;
    if (c->sector < 0 || c->sector >= ui->w->numsectors) return;
    const int32_t vx = bn_cos_lerp(c->ang) >> 16, vy = bn_sin_lerp(c->ang) >> 16;
    /* луч через центр кадра: вертикальный фокус 2H/3 (bn_view_setup) */
    const int32_t vz = (int32_t)(-(int64_t)c->horiz * 16 * 16384 * 3 / (2 * (int64_t)(ui->fh > 0 ? ui->fh : 400)));
    bn_rayhit h;
    bn_hitscan(ui->w, c->x, c->y, c->z, c->sector, vx, vy, vz, BN_RAY_SPRITES, 0, &h);
    if (h.type == BN_HIT_WALL && h.wall >= 0) { ui->aim = AK_WALL; ui->aim_index = h.wall; }
    else if (h.type == BN_HIT_SPRITE && h.sprite >= 0) { ui->aim = AK_SPRITE; ui->aim_index = h.sprite; }
    else if (h.type == BN_HIT_SECTOR && h.sector >= 0) { ui->aim = AK_PLANE; ui->aim_index = h.sector; ui->aim_plane = h.plane; }
}

static void set_cam(bn_edui *ui, bn_coord x, bn_coord y, bn_coord z, bn_angle ang, int32_t horiz)
{
    const int32_t s = bn_updatesector_z(ui->w, x, y, z, ui->cam.sector);
    if (s < 0) return;
    ui->cam.x = x; ui->cam.y = y; ui->cam.z = z;
    ui->cam.ang = ang;
    ui->cam.horiz = bn_clamp32(horiz, -200, 200);
    ui->cam.sector = s;
}

/* поле плоскости, на которую смотрим: смещение от «потолочного» поля к «напольному» */
static int plane_field(const bn_edui *ui, int ceil_field, int floor_field)
{
    return ui->aim_plane == BN_PLANE_CEIL ? ceil_field : floor_field;
}

/* изменить поле на delta (с ограничением по диапазону) */
static void bump(bn_edui *ui, int kind, int32_t index, int field, int32_t delta, int32_t lo, int32_t hi)
{
    int32_t v;
    if (bn_edit_get(ui->w, kind, index, field, &v)) return;
    const int64_t nv = bn_clamp64((int64_t)v + delta, lo, hi);
    char m[64];
    if (!check(ui, bn_edit_set(ui->ed, kind, index, field, (int32_t)nv), NULL)) {
        snprintf(m, sizeof m, "%s = %d", bn_edit_field_name(kind, field), (int)nv);
        say(ui, m);
    }
}

static void toggle(bn_edui *ui, int kind, int32_t index, int field, int32_t bit)
{
    int32_t v;
    if (bn_edit_get(ui->w, kind, index, field, &v)) return;
    check(ui, bn_edit_set(ui->ed, kind, index, field, v ^ bit), (v & bit) ? "flag off" : "flag on");
}

/* выравнивание: продолжить текстуру по следующим стенам контура с тем же тайлом */
static void align_walls(bn_edui *ui, int32_t start)
{
    bn_world *w = ui->w;
    bn_edit_group_begin(ui->ed);
    int32_t cur = start, n = 0;
    while (n < 256) {
        const int32_t nx = w->walls[cur].point2;
        if (nx == start || w->walls[nx].picnum != w->walls[start].picnum) break;
        const int32_t xpan = (int32_t)(((uint32_t)w->walls[cur].xpan + (uint32_t)w->walls[cur].xrepeat * 8u * 256u) & 0xFFFFu);
        if (check(ui, bn_edit_set(ui->ed, BN_EK_WALL, nx, BN_EF_W_XPAN, xpan), NULL)) break;
        cur = nx;
        ++n;
    }
    bn_edit_group_end(ui->ed);
    char m[48];
    snprintf(m, sizeof m, "aligned %d wall(s)", (int)n);
    say(ui, m);
}

static const int k_clip_wall[] = { BN_EF_W_PICNUM, BN_EF_W_OVERPIC, BN_EF_W_SHADE, BN_EF_W_PAL, BN_EF_W_XREPEAT,
                                   BN_EF_W_YREPEAT, BN_EF_W_XPAN, BN_EF_W_YPAN, BN_EF_W_CSTAT };
static const int k_clip_ceil[] = { BN_EF_S_CEILPIC, BN_EF_S_CEILSHADE, BN_EF_S_CEILPAL, BN_EF_S_CEILSTAT, BN_EF_S_CEILXPAN, BN_EF_S_CEILYPAN };
static const int k_clip_floor[] = { BN_EF_S_FLOORPIC, BN_EF_S_FLOORSHADE, BN_EF_S_FLOORPAL, BN_EF_S_FLOORSTAT, BN_EF_S_FLOORXPAN, BN_EF_S_FLOORYPAN };
static const int k_clip_sprite[] = { BN_EF_P_PICNUM, BN_EF_P_SHADE, BN_EF_P_PAL, BN_EF_P_XREPEAT, BN_EF_P_YREPEAT, BN_EF_P_CSTAT };

static void copy_paste(bn_edui *ui, int paste)
{
    const int *f = NULL;
    int32_t nf = 0, kind = 0;
    switch (ui->aim) {
    case AK_WALL:   f = k_clip_wall; nf = 9; kind = BN_EK_WALL; break;
    case AK_SPRITE: f = k_clip_sprite; nf = 6; kind = BN_EK_SPRITE; break;
    case AK_PLANE:  f = ui->aim_plane == BN_PLANE_CEIL ? k_clip_ceil : k_clip_floor; nf = 6; kind = BN_EK_SECTOR; break;
    default: say(ui, "! aim at a wall, floor, ceiling or sprite"); return;
    }
    const int ckind = ui->aim == AK_PLANE ? 100 : kind;       /* у плоскостей потолок и пол взаимозаменяемы */
    if (!paste) {
        for (int32_t k = 0; k < nf; ++k) bn_edit_get(ui->w, kind, ui->aim_index, f[k], &ui->clip[k]);
        ui->clip_kind = ckind;
        say(ui, "copied");
        return;
    }
    if (ui->clip_kind != ckind) { say(ui, "! nothing of this kind copied"); return; }
    bn_edit_group_begin(ui->ed);
    for (int32_t k = 0; k < nf; ++k) if (check(ui, bn_edit_set(ui->ed, kind, ui->aim_index, f[k], ui->clip[k]), NULL)) break;
    bn_edit_group_end(ui->ed);
    say(ui, "pasted");
}

static void key_3d(bn_edui *ui, int32_t key, uint32_t mods)
{
    const int ctrl = (mods & BN_UI_CTRL) != 0, shift = (mods & BN_UI_SHIFT) != 0;
    update_aim(ui);
    const int32_t i = ui->aim_index;
    switch (key) {
    case BN_K_ENTER:
        ui->mode = BN_UI_MODE_2D;
        ui->cx = ui->cam.x; ui->cy = ui->cam.y;
        ui->view.world_cx = ui->cx; ui->view.world_cy = ui->cy;
        update_hover(ui);
        say(ui, "2D");
        return;
    case BN_K_PGUP: case BN_K_PGDN: {
        if (ui->aim != AK_PLANE) { say(ui, "! aim at a floor or ceiling"); return; }
        const int32_t step = ctrl ? 128 : 1024;
        bump(ui, BN_EK_SECTOR, i, plane_field(ui, BN_EF_S_CEILZ, BN_EF_S_FLOORZ), key == BN_K_PGUP ? -step : step,
             -BN_COORD_HARD_LIMIT * 16 + 1, BN_COORD_HARD_LIMIT * 16 - 1);
        return;
    }
    case BN_K_PLUS: case BN_K_MINUS: {
        const int32_t d = key == BN_K_PLUS ? -1 : 1;                  /* плюс — светлее */
        if (ui->aim == AK_WALL) bump(ui, BN_EK_WALL, i, BN_EF_W_SHADE, d, -128, 127);
        else if (ui->aim == AK_SPRITE) bump(ui, BN_EK_SPRITE, i, BN_EF_P_SHADE, d, -128, 127);
        else if (ui->aim == AK_PLANE) bump(ui, BN_EK_SECTOR, i, plane_field(ui, BN_EF_S_CEILSHADE, BN_EF_S_FLOORSHADE), d, -128, 127);
        return;
    }
    case BN_K_PERIOD: case BN_K_COMMA: {
        const int32_t d = key == BN_K_PERIOD ? 1 : -1;
        if (ui->aim == AK_WALL) bump(ui, BN_EK_WALL, i, BN_EF_W_PICNUM, d, 0, 32767);
        else if (ui->aim == AK_SPRITE) bump(ui, BN_EK_SPRITE, i, BN_EF_P_PICNUM, d, 0, 32767);
        else if (ui->aim == AK_PLANE) bump(ui, BN_EK_SECTOR, i, plane_field(ui, BN_EF_S_CEILPIC, BN_EF_S_FLOORPIC), d, 0, 32767);
        return;
    }
    case BN_K_LBRACKET: case BN_K_RBRACKET: {
        const int32_t d = (key == BN_K_RBRACKET ? 8 : -8) * 256;      /* 8 текселей */
        if (ui->aim == AK_WALL) bump(ui, BN_EK_WALL, i, shift ? BN_EF_W_YPAN : BN_EF_W_XPAN, d, 0, 65535);
        else if (ui->aim == AK_PLANE)
            bump(ui, BN_EK_SECTOR, i, shift ? plane_field(ui, BN_EF_S_CEILYPAN, BN_EF_S_FLOORYPAN)
                                            : plane_field(ui, BN_EF_S_CEILXPAN, BN_EF_S_FLOORXPAN), d, 0, 65535);
        return;
    }
    case BN_K_SEMICOLON: case BN_K_QUOTE: {
        const int32_t d = key == BN_K_QUOTE ? 1 : -1;
        if (ui->aim == AK_WALL) bump(ui, BN_EK_WALL, i, shift ? BN_EF_W_YREPEAT : BN_EF_W_XREPEAT, d, 1, 255);
        else if (ui->aim == AK_SPRITE) bump(ui, BN_EK_SPRITE, i, shift ? BN_EF_P_YREPEAT : BN_EF_P_XREPEAT, d, 1, 255);
        return;
    }
    case BN_K_A + ('F' - 'A'):
        if (ui->aim == AK_WALL) toggle(ui, BN_EK_WALL, i, BN_EF_W_CSTAT, BN_WALL_XFLIP);
        else if (ui->aim == AK_SPRITE) toggle(ui, BN_EK_SPRITE, i, BN_EF_P_CSTAT, BN_SPR_XFLIP);
        else if (ui->aim == AK_PLANE) toggle(ui, BN_EK_SECTOR, i, plane_field(ui, BN_EF_S_CEILSTAT, BN_EF_S_FLOORSTAT), BN_PLANE_XFLIP);
        return;
    case BN_K_A + ('B' - 'A'):
        if (ui->aim == AK_WALL) toggle(ui, BN_EK_WALL, i, BN_EF_W_CSTAT, BN_WALL_BLOCK);
        else if (ui->aim == AK_SPRITE) toggle(ui, BN_EK_SPRITE, i, BN_EF_P_CSTAT, BN_SPR_BLOCK);
        return;
    case BN_K_A + ('M' - 'A'):
        if (ui->aim == AK_WALL) toggle(ui, BN_EK_WALL, i, BN_EF_W_CSTAT, BN_WALL_MASKED);
        return;
    case BN_K_A + ('R' - 'A'):                     /* тип спрайта по кругу: лицо → стена → пол → воксели (M9.6) */
        if (ui->aim == AK_SPRITE) {
            int32_t v;
            if (bn_edit_get(ui->w, BN_EK_SPRITE, i, BN_EF_P_CSTAT, &v)) return;
            const int32_t t = (int32_t)(((uint32_t)v & BN_SPR_TYPE_MASK) + (1u << 4)) & (int32_t)BN_SPR_TYPE_MASK;
            static const char *const names[4] = { "face sprite", "wall sprite", "floor sprite", "voxel sprite" };
            check(ui, bn_edit_set(ui->ed, BN_EK_SPRITE, i, BN_EF_P_CSTAT, (v & ~(int32_t)BN_SPR_TYPE_MASK) | t), names[t >> 4]);
        }
        return;
    case BN_K_A + ('P' - 'A'):
        if (ui->aim == AK_PLANE) toggle(ui, BN_EK_SECTOR, i, plane_field(ui, BN_EF_S_CEILSTAT, BN_EF_S_FLOORSTAT), BN_PLANE_PARALLAX);
        return;
    case BN_K_SLASH:
        if (ui->aim == AK_WALL) align_walls(ui, i);
        else say(ui, "! aim at a wall to align");
        return;
    case BN_K_A + ('C' - 'A'): if (ctrl) copy_paste(ui, 0); return;
    case BN_K_A + ('V' - 'A'): if (ctrl) copy_paste(ui, 1); return;
    case BN_K_A + ('S' - 'A'): if (ctrl) ui->req |= BN_UI_REQ_SAVE; return;
    case BN_K_A + ('E' - 'A'): if (ctrl) ui->req |= BN_UI_REQ_EXPORT; return;
    case BN_K_TAB:
        if (ui->aim == AK_WALL) open_panel(ui, BN_EK_WALL, i, 0);
        else if (ui->aim == AK_SPRITE) open_panel(ui, BN_EK_SPRITE, i, 0);
        else if (ui->aim == AK_PLANE) open_panel(ui, BN_EK_SECTOR, i, ui->aim_plane == BN_PLANE_CEIL ? BN_EF_S_CEILZ : BN_EF_S_FLOORZ);
        else say(ui, "! aim at something");
        return;
    default: return;
    }
}

void bn_edui_hold(bn_edui *ui, uint32_t hold)
{
    if (ui->mode != BN_UI_MODE_3D || !hold || ui->panel) {
        if (ui->mode == BN_UI_MODE_2D && hold && !ui->panel) {
            const bn_coord step = (bn_coord)bn_muldiv64((hold & BN_UI_HOLD_FAST) ? 16 : 6, 65536, ui->view.scale_q16);
            if (hold & BN_UI_HOLD_FWD) ui->view.world_cy -= step;
            if (hold & BN_UI_HOLD_BACK) ui->view.world_cy += step;
            if (hold & BN_UI_HOLD_LEFT) ui->view.world_cx -= step;
            if (hold & BN_UI_HOLD_RIGHT) ui->view.world_cx += step;
        }
        return;
    }
    const int32_t sp = (hold & BN_UI_HOLD_FAST) ? 96 : 32;
    const int64_t c = bn_cos_lerp(ui->cam.ang), s = bn_sin_lerp(ui->cam.ang);
    int64_t dx = 0, dy = 0, dz = 0;
    if (hold & BN_UI_HOLD_FWD)   { dx += (c * sp) >> 30; dy += (s * sp) >> 30; }
    if (hold & BN_UI_HOLD_BACK)  { dx -= (c * sp) >> 30; dy -= (s * sp) >> 30; }
    if (hold & BN_UI_HOLD_RIGHT) { dx -= (s * sp) >> 30; dy += (c * sp) >> 30; }
    if (hold & BN_UI_HOLD_LEFT)  { dx += (s * sp) >> 30; dy -= (c * sp) >> 30; }
    if (hold & BN_UI_HOLD_UP)    dz -= sp * 16;
    if (hold & BN_UI_HOLD_DOWN)  dz += sp * 16;
    bn_angle ang = ui->cam.ang;
    if (hold & BN_UI_HOLD_TURNL) ang -= 0x02000000u;
    if (hold & BN_UI_HOLD_TURNR) ang += 0x02000000u;
    set_cam(ui, (bn_coord)(ui->cam.x + dx), (bn_coord)(ui->cam.y + dy), (bn_coord)(ui->cam.z + dz), ang, ui->cam.horiz);
}

/* ---- панель свойств ---- */

static void key_panel(bn_edui *ui, int32_t key)
{
    const int32_t nf = bn_edit_field_count(ui->pkind);
    switch (key) {
    case BN_K_ESC: case BN_K_TAB: ui->panel = 0; return;
    case BN_K_UP:   ui->pfield = (ui->pfield + nf - 1) % nf; ui->ptext[0] = '\0'; return;
    case BN_K_DOWN: ui->pfield = (ui->pfield + 1) % nf; ui->ptext[0] = '\0'; return;
    case BN_K_HOME: ui->pfield = 0; ui->ptext[0] = '\0'; return;
    case BN_K_BACKSPACE: { const size_t n = strlen(ui->ptext); if (n) ui->ptext[n - 1] = '\0'; return; }
    case BN_K_MINUS: if (!ui->ptext[0]) { ui->ptext[0] = '-'; ui->ptext[1] = '\0'; } return;
    case BN_K_ENTER: {
        if (!ui->ptext[0] || (ui->ptext[0] == '-' && !ui->ptext[1])) return;
        int64_t v = 0;
        int neg = ui->ptext[0] == '-';
        for (const char *p = ui->ptext + neg; *p; ++p) v = v * 10 + (*p - '0');
        if (neg) v = -v;
        ui->ptext[0] = '\0';
        if (v < INT32_MIN || v > INT32_MAX) { say(ui, "! number out of range"); return; }
        char m[64];
        snprintf(m, sizeof m, "%s = %d", bn_edit_field_name(ui->pkind, ui->pfield), (int)v);
        check(ui, bn_edit_set(ui->ed, ui->pkind, ui->pindex, ui->pfield, (int32_t)v), m);
        return;
    }
    default:
        if (key >= BN_K_0 && key <= BN_K_9) {
            const size_t n = strlen(ui->ptext);
            if (n < 11) { ui->ptext[n] = (char)('0' + key - BN_K_0); ui->ptext[n + 1] = '\0'; }
        }
        return;
    }
}

/* ---- события ---- */

void bn_edui_event(bn_edui *ui, const bn_ui_event *e)
{
    jevent(ui, e);
    switch (e->type) {
    case BN_UI_PTR:
        if (ui->mode == BN_UI_MODE_2D) pointer_screen(ui, e->x, e->y);
        return;
    case BN_UI_PTR_WORLD:
        ui->cx = bn_clamp32(e->x, -BN_COORD_HARD_LIMIT + 1, BN_COORD_HARD_LIMIT - 1);
        ui->cy = bn_clamp32(e->y, -BN_COORD_HARD_LIMIT + 1, BN_COORD_HARD_LIMIT - 1);
        update_hover(ui);
        return;
    case BN_UI_LOOK:
        if (ui->mode == BN_UI_MODE_3D) set_cam(ui, e->x, e->y, e->z, bn_angle_from_build(e->a & 2047), e->b);
        return;
    case BN_UI_WHEEL:
        if (ui->mode == BN_UI_MODE_2D) zoom(ui, e->a > 0);
        return;
    case BN_UI_VIEW:
        ui->view.world_cx = bn_clamp32(e->x, -BN_COORD_HARD_LIMIT + 1, BN_COORD_HARD_LIMIT - 1);
        ui->view.world_cy = bn_clamp32(e->y, -BN_COORD_HARD_LIMIT + 1, BN_COORD_HARD_LIMIT - 1);
        ui->view.scale_q16 = bn_clamp32(e->a, 16, 1 << 22);
        if (ui->mode == BN_UI_MODE_2D) update_hover(ui);
        return;
    case BN_UI_TEXT:
        if (!ui->panel) return;
        for (const char *p = e->text; *p; ++p) {
            if (*p == '-') key_panel(ui, BN_K_MINUS);
            else if (*p >= '0' && *p <= '9') key_panel(ui, BN_K_0 + (*p - '0'));
        }
        return;
    case BN_UI_BUTTON:
        if (ui->mode != BN_UI_MODE_2D || e->key != 1) return;
        if (e->a) {
            update_hover(ui);
            if (ui->hover == HK_VERTEX) { ui->drag = 1; ui->dragx = ui->hvx; ui->dragy = ui->hvy; }
            else if (ui->hover == HK_SPRITE) { ui->drag = 2; ui->drag_sprite = ui->hover_index; }
        } else if (ui->drag == 1) {
            ui->drag = 0;
            if (ui->cx != ui->dragx || ui->cy != ui->dragy) check(ui, bn_edit_move_point(ui->ed, ui->dragx, ui->dragy, ui->cx, ui->cy), "corner moved");
        } else if (ui->drag == 2) {
            ui->drag = 0;
            const bn_sprite *sp = &ui->w->sprites[ui->drag_sprite];
            if (bn_sprite_is_used(ui->w, ui->drag_sprite)) {
                bn_coord cz, fz;
                const int32_t s = bn_updatesector(ui->w, ui->cx, ui->cy, sp->sectnum);
                if (s >= 0) {                       /* высота — в пределах нового сектора */
                    bn_getzsofslope(ui->w, s, ui->cx, ui->cy, &cz, &fz);
                    const bn_coord z = sp->z > fz ? fz : sp->z < cz ? cz : sp->z;
                    check(ui, bn_edit_move_sprite(ui->ed, ui->drag_sprite, ui->cx, ui->cy, z), "sprite moved");
                } else {
                    say(ui, "! a sprite must be inside a sector");
                }
            }
        }
        update_hover(ui);
        return;
    case BN_UI_KEY:
        break;
    default:
        return;
    }
    const int32_t key = e->key;
    const int ctrl = (e->mods & BN_UI_CTRL) != 0;
    if (ui->panel) { key_panel(ui, key); return; }
    /* общие клавиши */
    if (key == BN_K_F1) { ui->help = !ui->help; return; }
    if (key == BN_K_F9) { ui->req |= BN_UI_REQ_PLAY; return; }
    if (ctrl && key == BN_K_A + ('Z' - 'A')) { check(ui, bn_edit_undo(ui->ed), "undone"); if (ui->mode == BN_UI_MODE_2D) update_hover(ui); return; }
    if (ctrl && key == BN_K_A + ('Y' - 'A')) { check(ui, bn_edit_redo(ui->ed), "redone"); if (ui->mode == BN_UI_MODE_2D) update_hover(ui); return; }
    if (ctrl && key == BN_K_A + ('Q' - 'A')) { ui->req |= BN_UI_REQ_QUIT; return; }
    if (ui->mode == BN_UI_MODE_2D) { key_2d(ui, key, e->mods); update_hover(ui); }
    else key_3d(ui, key, e->mods);
}

/* ---- журнал: воспроизведение ---- */

int bn_edui_play_line(bn_edui *ui, const char *line)
{
    char cmd[16] = "", a[32] = "", b[16] = "", c[16] = "", d[16] = "";
    while (*line == ' ' || *line == '\t') ++line;
    if (!*line || *line == '#' || *line == '\n' || *line == '\r') return 0;
    const int n = sscanf(line, "%15s %31s %15s %15s %15s", cmd, a, b, c, d);
    if (strcmp(cmd, "wait") == 0 && n == 2) return 0;      /* пауза — забота проигрывателя (кадры) */
    bn_ui_event e;
    memset(&e, 0, sizeof e);
    if (strcmp(cmd, "key") == 0 && n >= 2) {
        e.type = BN_UI_KEY;
        e.key = bn_ui_key_by_name(a);
        if (!e.key) return -1;
        const char *mods[3] = { b, c, d };
        for (int k = 0; k < 3 && k + 3 <= n; ++k) {
            if (strcmp(mods[k], "ctrl") == 0) e.mods |= BN_UI_CTRL;
            else if (strcmp(mods[k], "shift") == 0) e.mods |= BN_UI_SHIFT;
            else if (strcmp(mods[k], "alt") == 0) e.mods |= BN_UI_ALT;
        }
    } else if (strcmp(cmd, "ptr") == 0 && n == 3) {
        e.type = BN_UI_PTR_WORLD;
        e.x = (int32_t)strtol(a, NULL, 10);
        e.y = (int32_t)strtol(b, NULL, 10);
    } else if (strcmp(cmd, "btn") == 0 && n == 3) {
        e.type = BN_UI_BUTTON;
        e.key = (int32_t)strtol(a, NULL, 10);
        e.a = (int32_t)strtol(b, NULL, 10);
    } else if (strcmp(cmd, "view") == 0 && n == 4) {
        e.type = BN_UI_VIEW;
        e.x = (int32_t)strtol(a, NULL, 10);
        e.y = (int32_t)strtol(b, NULL, 10);
        e.a = (int32_t)strtol(c, NULL, 10);
    } else if (strcmp(cmd, "text") == 0 && n == 2) {
        e.type = BN_UI_TEXT;
        snprintf(e.text, sizeof e.text, "%.15s", a);
    } else if (strcmp(cmd, "look") == 0) {
        long v[5];
        if (sscanf(line, "%*s %ld %ld %ld %ld %ld", &v[0], &v[1], &v[2], &v[3], &v[4]) != 5) return -1;
        e.type = BN_UI_LOOK;
        e.x = (int32_t)v[0]; e.y = (int32_t)v[1]; e.z = (int32_t)v[2]; e.a = (int32_t)v[3]; e.b = (int32_t)v[4];
    } else {
        return -1;
    }
    bn_edui_event(ui, &e);
    return 0;
}

int32_t bn_edui_play(bn_edui *ui, const char *text, size_t len)
{
    int32_t bad = 0;
    char line[256];
    size_t i = 0;
    while (i < len) {
        size_t n = 0;
        while (i < len && text[i] != '\n') { if (n + 1 < sizeof line) line[n++] = text[i]; ++i; }
        line[n] = '\0';
        ++i;
        if (bn_edui_play_line(ui, line) != 0) ++bad;
    }
    return bad;
}

/* ---- рисование ---- */

/* Шрифт SW8 — заглавные латинские буквы, цифры и знаки: строчные выводятся заглавными. */
static void text(bn_frame8 *f, int32_t x, int32_t y, uint8_t c, const char *s)
{
    char up[192];
    size_t n = 0;
    for (; *s && n + 1 < sizeof up; ++s) up[n++] = (*s >= 'a' && *s <= 'z') ? (char)(*s - 'a' + 'A') : *s;
    up[n] = '\0';
    bn_sw8_text(f, x, y, 1, c, up);
}

static void draw_grid(bn_edui *ui, bn_frame8 *f)
{
    if (ui->grid <= 0) return;
    const int64_t px = ((int64_t)ui->grid * ui->view.scale_q16) >> 16;
    if (px < 8) return;
    int64_t x0, y0, x1, y1;
    s2w(ui, 0, 0, &x0, &y0);
    s2w(ui, f->width, f->height, &x1, &y1);
    const int64_t g = ui->grid;
    for (int64_t x = (x0 / g - 1) * g; x <= x1 + g; x += g) {
        int64_t sx, sy;
        w2s(ui, x, 0, &sx, &sy);
        for (int64_t y = 0; y < f->height; y += 2) if (sx >= 0 && sx < f->width) f->pixels[y * f->pitch + sx] = C_GRID;
    }
    for (int64_t y = (y0 / g - 1) * g; y <= y1 + g; y += g) {
        int64_t sx, sy;
        w2s(ui, 0, y, &sx, &sy);
        if (sy < 0 || sy >= f->height) continue;
        for (int64_t x = 0; x < f->width; x += 2) f->pixels[sy * f->pitch + x] = C_GRID;
    }
}

static void wall_line(bn_edui *ui, bn_frame8 *f, int32_t i, uint8_t c)
{
    const bn_wall *a = &ui->w->walls[i], *b = &ui->w->walls[a->point2];
    int64_t x0, y0, x1, y1;
    w2s(ui, a->x, a->y, &x0, &y0);
    w2s(ui, b->x, b->y, &x1, &y1);
    bn_sw8_line(f, x0, y0, x1, y1, c);
    bn_sw8_line(f, x0 + 1, y0, x1 + 1, y1, c);
}

static void draw_panel(bn_edui *ui, bn_frame8 *f)
{
    const int32_t nf = bn_edit_field_count(ui->pkind);
    const int32_t x = f->width - 190, y = 8, h = 16 + nf * 9;
    bn_sw8_fill_rect(f, x - 4, y - 4, 186, h + 8, C_PANEL);
    static const char *const kinds[BN_EK_COUNT] = { "SECTOR", "WALL", "SPRITE", "START" };
    char line[64];
    snprintf(line, sizeof line, "%s %d  (UP/DOWN, number, ENTER)", kinds[ui->pkind], (int)ui->pindex);
    text(f, x, y, C_ACCENT, line);
    for (int32_t k = 0; k < nf; ++k) {
        int32_t v = 0;
        bn_edit_get(ui->w, ui->pkind, ui->pindex, k, &v);
        if (k == ui->pfield) snprintf(line, sizeof line, "> %-13s %d  [%s_]", bn_edit_field_name(ui->pkind, k), (int)v, ui->ptext);
        else snprintf(line, sizeof line, "  %-13s %d", bn_edit_field_name(ui->pkind, k), (int)v);
        text(f, x, y + 12 + k * 9, k == ui->pfield ? C_TEXT : C_DIM, line);
    }
}

static void draw_help(bn_edui *ui, bn_frame8 *f)
{
    static const char *const k2d[] = {
        "2D MODE", "SPACE  add corner / close on first / split from corner to corner",
        "BACKSPACE ESC  undo corner / cancel", "drag corner or sprite with the left button",
        "INSERT  corner on wall    DELETE  corner, sprite    CTRL+DELETE  sector",
        "J  join two sectors       S  sprite    P  player start", "TAB/E  properties   SHIFT+TAB  sector   SHIFT+P  start   G  grid",
        "+ - wheel  zoom   arrows  pan   HOME  fit", "ENTER  3D mode   F9  play   CTRL+Z/Y  undo/redo",
        "CTRL+S  save   CTRL+E  export BNMAP   CTRL+Q  quit", NULL
    };
    static const char *const k3d[] = {
        "3D MODE", "W S A D / arrows  fly   E Q  up/down   SHIFT  fast", "PGUP PGDN  floor/ceiling height (CTRL fine)",
        "+ -  shade   , .  tile   [ ]  pan (SHIFT vertical)   ; '  repeat", "F flip   B block   M masked   P parallax sky   R sprite type",
        "/  align textures along the walls   CTRL+C/V  copy/paste look", "TAB  properties   ENTER  2D mode", NULL
    };
    const char *const *k = ui->mode == BN_UI_MODE_2D ? k2d : k3d;
    int32_t n = 0;
    while (k[n]) ++n;
    bn_sw8_fill_rect(f, 6, 6, f->width - 12, 12 + n * 10, C_PANEL);
    for (int32_t i = 0; i < n; ++i) text(f, 12, 12 + i * 10, i ? C_TEXT : C_ACCENT, k[i]);
}

void bn_edui_draw(bn_edui *ui, bn_frame8 *f, bn_sw8_renderer *r, const bn_paldata *pd)
{
    (void)pd;
    bn_world *w = ui->w;
    if (!w->derived_ok) bn_world_rebuild_derived(w);
    char line[160];
    if (ui->mode == BN_UI_MODE_3D && r && ui->cam.sector >= 0 && ui->cam.sector < w->numsectors) {
        update_aim(ui);
        bn_sw8_render_view(r, f, w, &ui->cam, NULL, NULL);
        const int32_t cx = f->width / 2, cy = f->height / 2;
        bn_sw8_line(f, cx - 6, cy, cx + 6, cy, C_TEXT);
        bn_sw8_line(f, cx, cy - 6, cx, cy + 6, C_TEXT);
        int32_t v = 0;
        switch (ui->aim) {
        case AK_WALL:
            snprintf(line, sizeof line, "WALL %d  tile %d shade %d rep %d,%d pan %d,%d tags %d,%d", (int)ui->aim_index,
                     (int)w->walls[ui->aim_index].picnum, (int)w->walls[ui->aim_index].shade, (int)w->walls[ui->aim_index].xrepeat,
                     (int)w->walls[ui->aim_index].yrepeat, (int)(w->walls[ui->aim_index].xpan >> 8), (int)(w->walls[ui->aim_index].ypan >> 8),
                     (int)w->walls[ui->aim_index].lotag, (int)w->walls[ui->aim_index].hitag);
            break;
        case AK_PLANE: {
            const int ceil = ui->aim_plane == BN_PLANE_CEIL;
            const bn_plane *p = ceil ? &w->sectors[ui->aim_index].ceiling : &w->sectors[ui->aim_index].floor;
            snprintf(line, sizeof line, "SECTOR %d %s  z %d tile %d shade %d  tags %d,%d", (int)ui->aim_index, ceil ? "CEILING" : "FLOOR",
                     (int)p->z, (int)p->picnum, (int)p->shade, (int)w->sectors[ui->aim_index].lotag, (int)w->sectors[ui->aim_index].hitag);
            break;
        }
        case AK_SPRITE:
            bn_edit_get(w, BN_EK_SPRITE, ui->aim_index, BN_EF_P_ANG, &v);
            snprintf(line, sizeof line, "SPRITE %d  tile %d shade %d ang %d tags %d,%d", (int)ui->aim_index, (int)w->sprites[ui->aim_index].picnum,
                     (int)w->sprites[ui->aim_index].shade, (int)v, (int)w->sprites[ui->aim_index].lotag, (int)w->sprites[ui->aim_index].hitag);
            break;
        default: snprintf(line, sizeof line, "-"); break;
        }
        bn_sw8_fill_rect(f, 0, f->height - 22, f->width, 22, C_PANEL);
        text(f, 6, f->height - 19, C_TEXT, line);
    } else {
        memset(f->pixels, C_BG, (size_t)f->pitch * (size_t)f->height);
        draw_grid(ui, f);
        ui->view.highlight_sector = ui->hover_sector;
        bn_sw8_map2d(f, w, &ui->view);
        if (ui->join_first >= 0 && ui->join_first < w->numsectors)
            for (int32_t i = w->sectors[ui->join_first].wallptr; i < w->sectors[ui->join_first].wallptr + w->sectors[ui->join_first].wallnum; ++i)
                wall_line(ui, f, i, C_JOIN);
        if (ui->hover == HK_WALL) wall_line(ui, f, ui->hover_index, C_ACCENT);
        int64_t sx, sy;
        if (ui->hover == HK_VERTEX) {
            w2s(ui, ui->hvx, ui->hvy, &sx, &sy);
            bn_sw8_fill_rect(f, (int32_t)sx - 3, (int32_t)sy - 3, 7, 7, C_ACCENT);
        }
        if (ui->hover == HK_SPRITE) {
            w2s(ui, w->sprites[ui->hover_index].x, w->sprites[ui->hover_index].y, &sx, &sy);
            bn_sw8_line(f, sx - 5, sy - 5, sx + 5, sy - 5, C_ACCENT); bn_sw8_line(f, sx - 5, sy + 5, sx + 5, sy + 5, C_ACCENT);
            bn_sw8_line(f, sx - 5, sy - 5, sx - 5, sy + 5, C_ACCENT); bn_sw8_line(f, sx + 5, sy - 5, sx + 5, sy + 5, C_ACCENT);
        }
        for (int32_t i = 0; i < ui->ndraw; ++i) {
            int64_t ax, ay, bx, by;
            w2s(ui, ui->draw[i].x, ui->draw[i].y, &ax, &ay);
            if (i + 1 < ui->ndraw) w2s(ui, ui->draw[i + 1].x, ui->draw[i + 1].y, &bx, &by);
            else w2s(ui, ui->cx, ui->cy, &bx, &by);
            bn_sw8_line(f, ax, ay, bx, by, C_DRAW);
            bn_sw8_fill_rect(f, (int32_t)ax - 2, (int32_t)ay - 2, 5, 5, C_DRAW);
        }
        w2s(ui, ui->cx, ui->cy, &sx, &sy);
        bn_sw8_line(f, sx - 6, sy, sx + 6, sy, C_TEXT);
        bn_sw8_line(f, sx, sy - 6, sx, sy + 6, C_TEXT);
        static const char *const hk[] = { "", "corner", "wall", "sprite", "sector" };
        char hov[32] = "";
        if (ui->hover != HK_NONE && ui->hover != HK_SECTOR) snprintf(hov, sizeof hov, "%s %d  ", hk[ui->hover], (int)ui->hover_index);
        snprintf(line, sizeof line, "2D  x %d y %d  grid %d  %ssector %d   map: %d sectors %d walls %d sprites  undo %d",
                 (int)ui->cx, (int)ui->cy, (int)ui->grid, hov, (int)ui->hover_sector,
                 (int)w->numsectors, (int)w->numwalls, (int)w->sprites_used, (int)bn_edit_undo_count(ui->ed));
        bn_sw8_fill_rect(f, 0, f->height - 22, f->width, 22, C_PANEL);
        text(f, 6, f->height - 19, C_TEXT, line);
    }
    text(f, 6, f->height - 9, ui->msg[0] == '!' ? C_ACCENT : C_DIM, ui->msg);
    if (ui->panel) draw_panel(ui, f);
    if (ui->help) draw_help(ui, f);
}
