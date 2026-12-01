/*
 * edit_app.c — редактор карт в приложении (M7), см. edit_app.h.
 *
 * Мышь в 2D — указатель (не захватывается), левая кнопка тянет точку или спрайт, колесо —
 * масштаб. В 3D — полёт клавишами (WASD, стрелки, Q/E, Shift), обзор — движение мыши с
 * зажатой правой кнопкой. Клавиши — bn_edui (раскладка — docs/editor.md).
 */
#include "edit_app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bn_buf.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "render/present.h"
#include "world/bn_map_io.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

static struct {
    bn_edapp_cfg cfg;
    bn_world    *w;
    bn_edui     *ui;
    uint32_t     req;
    char        *macro;
    size_t       macro_len, macro_pos;
    int32_t      macro_lpf, macro_errors;
    int32_t      macro_wait;            /* «wait N»: сколько кадров ещё ждать */
} E;

bn_edui *bn_edapp_ui(void) { return E.ui; }
void bn_edapp_message(const char *msg) { if (E.ui) bn_edui_message(E.ui, msg); }
uint64_t bn_edapp_world_hash(void) { return E.w ? bn_world_hash(BN_HASH_INIT, E.w) : 0; }
int32_t bn_edapp_macro_done(void) { return E.macro == NULL; }
int32_t bn_edapp_macro_errors(void) { return E.macro_errors; }

int bn_edapp_init(const bn_edapp_cfg *cfg, bn_world *w)
{
    memset(&E, 0, sizeof E);
    E.cfg = *cfg;
    E.w = w;
    E.ui = bn_edui_create(w, cfg->frame->width, cfg->frame->height);
    return E.ui ? 0 : -1;
}

void bn_edapp_shutdown(void)
{
    bn_edui_destroy(E.ui);
    free(E.macro);
    memset(&E, 0, sizeof E);
}

int bn_edapp_macro(const char *text, size_t len, int32_t lines_per_frame)
{
    free(E.macro);
    E.macro = (char *)malloc(len + 1);
    if (!E.macro) return -1;
    memcpy(E.macro, text, len);
    E.macro[len] = '\0';
    E.macro_len = len;
    E.macro_pos = 0;
    E.macro_lpf = lines_per_frame;
    E.macro_errors = 0;
    E.macro_wait = 0;
    return 0;
}

static void macro_step(void)
{
    char line[256];
    int32_t n = 0;
    if (E.macro_wait > 0) { E.macro_wait--; return; }
    while (E.macro && (E.macro_lpf <= 0 || n < E.macro_lpf)) {
        size_t k = 0;
        while (E.macro_pos < E.macro_len && E.macro[E.macro_pos] != '\n') {
            if (k + 1 < sizeof line) line[k++] = E.macro[E.macro_pos];
            E.macro_pos++;
        }
        E.macro_pos++;
        line[k] = '\0';
        if (bn_edui_play_line(E.ui, line) != 0) E.macro_errors++;
        if (line[0] && line[0] != '#') ++n;
        /* пауза при показе по кадрам (при мгновенном воспроизведении — без пауз) */
        /* конец журнала — сразу (последней строкой может быть F9: дальше кадры уже у игры) */
        if (E.macro_pos >= E.macro_len) {
            printf("[bn] editor macro done: %d sectors, %d walls, %d sprites, %d bad line(s), %u refusal(s)\n",
                   (int)E.w->numsectors, (int)E.w->numwalls, (int)E.w->sprites_used, (int)E.macro_errors,
                   (unsigned)bn_edui_refusals(E.ui));
            free(E.macro);
            E.macro = NULL;
            break;
        }
        if (E.macro_lpf > 0 && strncmp(line, "wait ", 5) == 0) {
            E.macro_wait = (int32_t)strtol(line + 5, NULL, 10);
            if (E.macro_wait > 0) break;
        }
    }
}

/* Пиксели окна → пиксели кадра (кадр вписан в окно с полями, как в present: bn_present_fit). */
static int to_frame(int32_t px, int32_t py, int32_t win_w, int32_t win_h, int32_t *fx, int32_t *fy)
{
    int32_t r[4];
    if (px < 0 || py < 0) return 0;
    bn_present_fit(E.cfg.frame->width, E.cfg.frame->height, win_w, win_h, r);
    if (r[2] <= 0 || r[3] <= 0) return 0;
    *fx = (int32_t)(((int64_t)px - r[0]) * E.cfg.frame->width / r[2]);
    *fy = (int32_t)(((int64_t)py - r[1]) * E.cfg.frame->height / r[3]);
    return 1;
}

static void send(uint8_t type, int32_t key, uint32_t mods, int32_t x, int32_t y, int32_t a)
{
    bn_ui_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.key = key;
    e.mods = mods;
    e.x = x;
    e.y = y;
    e.a = a;
    bn_edui_event(E.ui, &e);
}

static int write_file(const char *path, const void *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    const size_t n = fwrite(data, 1, size, f);
    return fclose(f) == 0 && n == size ? 0 : -1;
}

#if defined(__EMSCRIPTEN__)
/* Скачать файл (экспорт в браузере): Blob из памяти wasm и ссылка с download. */
EM_JS(void, bn_js_download, (const char *name, const uint8_t *data, int32_t size), {
    var bytes = HEAPU8.slice(data, data + size);
    var a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
    a.download = UTF8ToString(name);
    document.body.appendChild(a);
    a.click();
    setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
    if (Module.onEditorExport) Module.onEditorExport(UTF8ToString(name), size);
})
/* Сохранить /save в IndexedDB. */
EM_JS(void, bn_js_persist, (void), {
    FS.syncfs(false, function (err) {
        if (err) console.error('[shell] IndexedDB: ' + err);
        else console.log('[bn] editor: saved to IndexedDB');
        if (Module.onEditorSaved) Module.onEditorSaved(!err);
    });
})
#endif

/* Сериализовать карту после проверки (валидатор + пересечения стен). */
static int serialize(bn_wbuf *b)
{
    char msg[160];
    const int32_t bad = bn_edit_check(E.w, msg, sizeof msg);
    if (bad) {
        char m[200];
        snprintf(m, sizeof m, "! not saved: %d problem(s): %s", (int)bad, msg);
        bn_edapp_message(m);
        return -1;
    }
    bn_wbuf_init(b);
    if (bn_bnmap_write(E.w, b) != BN_MAPIO_OK || b->failed) {
        bn_wbuf_free(b);
        bn_edapp_message("! not saved: out of memory");
        return -1;
    }
    return 0;
}

static void save(void)
{
    bn_wbuf b;
    if (serialize(&b)) return;
    char m[200];
    if (write_file(E.cfg.save_path, b.data, b.size)) {
        snprintf(m, sizeof m, "! cannot write %s", E.cfg.save_path);
    } else {
        snprintf(m, sizeof m, "saved %s (%u bytes)", E.cfg.save_path, (unsigned)b.size);
        printf("[bn] editor: %s\n", m);
#if defined(__EMSCRIPTEN__)
        bn_js_persist();
#endif
    }
    bn_edapp_message(m);
    bn_wbuf_free(&b);
}

static void export_map(void)
{
    bn_wbuf b;
    if (serialize(&b)) return;
    char m[200];
#if defined(__EMSCRIPTEN__)
    bn_js_download(E.cfg.export_name, b.data, (int32_t)b.size);
    snprintf(m, sizeof m, "exported %s (%u bytes)", E.cfg.export_name, (unsigned)b.size);
#else
    if (write_file(E.cfg.export_name, b.data, b.size)) snprintf(m, sizeof m, "! cannot write %s", E.cfg.export_name);
    else snprintf(m, sizeof m, "exported %s (%u bytes)", E.cfg.export_name, (unsigned)b.size);
#endif
    printf("[bn] editor: %s\n", m);
    bn_edapp_message(m);
    bn_wbuf_free(&b);
}

void bn_edapp_events(const bn_plat_events *ev, int32_t win_w, int32_t win_h)
{
    if (!E.ui) return;
    if (E.macro) {
        macro_step();
    } else {
        int32_t fx, fy;
        const int mode = bn_edui_mode(E.ui);
        for (int32_t i = 0; i < ev->nbuttons; ++i) {
            if (mode == BN_UI_MODE_2D && to_frame(ev->btnq[i].x, ev->btnq[i].y, win_w, win_h, &fx, &fy))
                send(BN_UI_PTR, 0, 0, fx, fy, 0);
            send(BN_UI_BUTTON, ev->btnq[i].button, 0, 0, 0, ev->btnq[i].down);
        }
        if (mode == BN_UI_MODE_2D && to_frame(ev->ptr_x, ev->ptr_y, win_w, win_h, &fx, &fy)) send(BN_UI_PTR, 0, 0, fx, fy, 0);
        if (ev->wheel) send(BN_UI_WHEEL, 0, 0, 0, 0, ev->wheel);
        if (mode == BN_UI_MODE_3D && (ev->rdrag_dx || ev->rdrag_dy)) {   /* обзор: правая кнопка */
            bn_camera c;
            bn_edui_camera(E.ui, &c);
            const int32_t ang = (bn_angle_to_build(c.ang) + ev->rdrag_dx * 2) & 2047;
            bn_ui_event e;
            memset(&e, 0, sizeof e);
            e.type = BN_UI_LOOK;
            e.x = c.x; e.y = c.y; e.z = c.z;
            e.a = ang;
            e.b = bn_clamp32(c.horiz - ev->rdrag_dy * 2, -200, 200);
            bn_edui_event(E.ui, &e);
        }
        for (int32_t i = 0; i < ev->nkeys; ++i) send(BN_UI_KEY, ev->keyq[i].key, ev->keyq[i].mods, 0, 0, 0);
    }
    const uint32_t r = bn_edui_requests(E.ui);
    if (r & BN_UI_REQ_SAVE) save();
    if (r & BN_UI_REQ_EXPORT) export_map();
    E.req |= r & (BN_UI_REQ_PLAY | BN_UI_REQ_QUIT);
}

void bn_edapp_tick(uint32_t keys)
{
    if (!E.ui || E.macro || bn_edui_mode(E.ui) != BN_UI_MODE_3D) return;
    uint32_t h = 0;
    if (keys & BN_KEY_FORWARD) h |= BN_UI_HOLD_FWD;
    if (keys & BN_KEY_BACK)    h |= BN_UI_HOLD_BACK;
    if (keys & BN_KEY_LEFT)    h |= BN_UI_HOLD_LEFT;
    if (keys & BN_KEY_RIGHT)   h |= BN_UI_HOLD_RIGHT;
    if (keys & BN_KEY_UP)      h |= BN_UI_HOLD_UP;
    if (keys & BN_KEY_DOWN)    h |= BN_UI_HOLD_DOWN;
    if (keys & BN_KEY_TURN_L)  h |= BN_UI_HOLD_TURNL;
    if (keys & BN_KEY_TURN_R)  h |= BN_UI_HOLD_TURNR;
    if (keys & BN_KEY_RUN)     h |= BN_UI_HOLD_FAST;
    if (h & ~BN_UI_HOLD_FAST) bn_edui_hold(E.ui, h);
}

void bn_edapp_render(void)
{
    if (E.ui) bn_edui_draw(E.ui, E.cfg.frame, E.cfg.renderer, E.cfg.paldata);
}

const bn_palette *bn_edapp_palette(void)
{
    return E.ui && bn_edui_mode(E.ui) == BN_UI_MODE_3D ? &E.cfg.paldata->pal : E.cfg.pal2d;
}

uint32_t bn_edapp_requests(void)
{
    const uint32_t r = E.req;
    E.req = 0;
    return r;
}
