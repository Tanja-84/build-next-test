/*
 * plat_sdl.c — платформа на SDL3 (лицензия Zlib) для native и web.
 * Native: OpenGL 3.3 core. Web: OpenGL ES 3.0 = WebGL2.
 */
#include "bn_platform.h"
#include <SDL3/SDL.h>
#define SDL_MAIN_HANDLED   /* main() свой: SDL не переименовывает его */
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <string.h>
#if defined(__EMSCRIPTEN__)
#include <emscripten/html5.h>
#endif

static SDL_Window   *g_win;
static float         g_mouse_fx, g_mouse_fy;   /* дробный остаток движения мыши */
static SDL_GLContext g_gl;
static int32_t       g_headless;
static int32_t       g_editor;                  /* M7: режим редактора */
static int32_t       g_ptr_x = -1, g_ptr_y = -1;
static float         g_rdrag_fx, g_rdrag_fy;

int32_t bn_plat_is_web(void)
{
#if defined(__EMSCRIPTEN__)
    return 1;
#else
    return 0;
#endif
}

int bn_plat_init(const bn_plat_config *cfg)
{
    SDL_SetMainReady();
    g_headless = cfg->headless;
    if (g_headless) {
        if (!SDL_Init(0)) { fprintf(stderr, "[bn] SDL_Init(0): %s\n", SDL_GetError()); return 0; }
        return 1;
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "[bn] SDL_Init: %s\n", SDL_GetError());
        return 0;
    }
#if defined(__EMSCRIPTEN__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  #if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
  #endif
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);

    g_win = SDL_CreateWindow(cfg->title, cfg->width, cfg->height,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!g_win) { fprintf(stderr, "[bn] SDL_CreateWindow: %s\n", SDL_GetError()); return 0; }
    g_gl = SDL_GL_CreateContext(g_win);
    if (!g_gl) { fprintf(stderr, "[bn] SDL_GL_CreateContext: %s\n", SDL_GetError()); return 0; }
    SDL_GL_MakeCurrent(g_win, g_gl);
#if !defined(__EMSCRIPTEN__)
    /* На web темп задаёт requestAnimationFrame через emscripten_set_main_loop. */
    if (!SDL_GL_SetSwapInterval(cfg->vsync ? 1 : 0))
        fprintf(stderr, "[bn] SDL_GL_SetSwapInterval: %s\n", SDL_GetError());
#endif
    return 1;
}

void bn_plat_shutdown(void)
{
    bn_plat_audio_close();
    if (g_gl)  SDL_GL_DestroyContext(g_gl);
    if (g_win) SDL_DestroyWindow(g_win);
    g_gl = NULL;
    g_win = NULL;
    SDL_Quit();
}

uint64_t bn_plat_time_ns(void) { return SDL_GetTicksNS(); }
void     bn_plat_sleep_ms(uint32_t ms) { SDL_Delay(ms); }

/* Указатель захвачен? Native — относительный режим SDL; web — pointer lock браузера
 * (его включает оболочка по клику: requestPointerLock должен идти из обработчика клика). */
static int mouse_captured(void)
{
#if defined(__EMSCRIPTEN__)
    EmscriptenPointerlockChangeEvent pl;
    return emscripten_get_pointerlock_status(&pl) == EMSCRIPTEN_RESULT_SUCCESS && pl.isActive;
#else
    return g_win && SDL_GetWindowRelativeMouseMode(g_win);
#endif
}

static uint32_t held_keys(void)
{
    const bool *k = SDL_GetKeyboardState(NULL);
    uint32_t m = 0;
    if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP])                 m |= BN_KEY_FORWARD;
    if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN])               m |= BN_KEY_BACK;
    if (k[SDL_SCANCODE_A])                                       m |= BN_KEY_LEFT;
    if (k[SDL_SCANCODE_D])                                       m |= BN_KEY_RIGHT;
    if (k[SDL_SCANCODE_E] || k[SDL_SCANCODE_SPACE])              m |= BN_KEY_UP;
    if (k[SDL_SCANCODE_Q] || k[SDL_SCANCODE_C])                  m |= BN_KEY_DOWN;
    if (k[SDL_SCANCODE_LEFT])                                    m |= BN_KEY_TURN_L;
    if (k[SDL_SCANCODE_RIGHT])                                   m |= BN_KEY_TURN_R;
    if (k[SDL_SCANCODE_PAGEUP])                                  m |= BN_KEY_LOOK_UP;
    if (k[SDL_SCANCODE_PAGEDOWN])                                m |= BN_KEY_LOOK_DOWN;
    if (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT])        m |= BN_KEY_RUN;
    if (k[SDL_SCANCODE_HOME])                                    m |= BN_KEY_CENTER;
    if (k[SDL_SCANCODE_SPACE])                                   m |= BN_KEY_SPACE;
    if (k[SDL_SCANCODE_E])                                       m |= BN_KEY_E;
    if (k[SDL_SCANCODE_Q])                                       m |= BN_KEY_Q;
    if (k[SDL_SCANCODE_C])                                       m |= BN_KEY_C;
    if (k[SDL_SCANCODE_J])                                       m |= BN_KEY_J;
    if (k[SDL_SCANCODE_LCTRL] || k[SDL_SCANCODE_RCTRL] || k[SDL_SCANCODE_F]) m |= BN_KEY_FIRE;
    if (mouse_captured() && (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_LMASK)) m |= BN_KEY_FIRE;
    if (k[SDL_SCANCODE_1])                                       m |= BN_KEY_1;
    if (k[SDL_SCANCODE_2])                                       m |= BN_KEY_2;
    if (k[SDL_SCANCODE_3])                                       m |= BN_KEY_3;
    return m;
}

void bn_plat_set_editor(int32_t on)
{
    g_editor = on;
#if !defined(__EMSCRIPTEN__)
    if (on && g_win && mouse_captured()) SDL_SetWindowRelativeMouseMode(g_win, false);
#endif
}

/* Клавиша SDL → BN_K_* (по символу клавиши, с учётом раскладки; цифровой блок — как цифры). */
static int32_t map_key(SDL_Keycode k)
{
    if (k >= SDLK_A && k <= SDLK_Z) return BN_K_A + (int32_t)(k - SDLK_A);
    if (k >= SDLK_0 && k <= SDLK_9) return BN_K_0 + (int32_t)(k - SDLK_0);
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) return BN_K_0 + 1 + (int32_t)(k - SDLK_KP_1);
    if (k >= SDLK_F1 && k <= SDLK_F10) return BN_K_F1 + (int32_t)(k - SDLK_F1);
    switch (k) {
    case SDLK_KP_0:         return BN_K_0;
    case SDLK_SPACE:        return BN_K_SPACE;
    case SDLK_RETURN: case SDLK_KP_ENTER: return BN_K_ENTER;
    case SDLK_ESCAPE:       return BN_K_ESC;
    case SDLK_TAB:          return BN_K_TAB;
    case SDLK_BACKSPACE:    return BN_K_BACKSPACE;
    case SDLK_DELETE:       return BN_K_DELETE;
    case SDLK_INSERT:       return BN_K_INSERT;
    case SDLK_LEFT:         return BN_K_LEFT;
    case SDLK_RIGHT:        return BN_K_RIGHT;
    case SDLK_UP:           return BN_K_UP;
    case SDLK_DOWN:         return BN_K_DOWN;
    case SDLK_PAGEUP:       return BN_K_PGUP;
    case SDLK_PAGEDOWN:     return BN_K_PGDN;
    case SDLK_HOME:         return BN_K_HOME;
    case SDLK_END:          return BN_K_END;
    case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: return BN_K_PLUS;
    case SDLK_MINUS: case SDLK_KP_MINUS: return BN_K_MINUS;
    case SDLK_COMMA:        return BN_K_COMMA;
    case SDLK_PERIOD:       return BN_K_PERIOD;
    case SDLK_SLASH:        return BN_K_SLASH;
    case SDLK_LEFTBRACKET:  return BN_K_LBRACKET;
    case SDLK_RIGHTBRACKET: return BN_K_RBRACKET;
    case SDLK_SEMICOLON:    return BN_K_SEMICOLON;
    case SDLK_APOSTROPHE:   return BN_K_QUOTE;
    default:                return BN_K_NONE;
    }
}

/* Автоповтор нужен клавишам «больше / меньше», а не действиям вроде SPACE или DELETE. */
static int repeats(int32_t key)
{
    switch (key) {
    case BN_K_LEFT: case BN_K_RIGHT: case BN_K_UP: case BN_K_DOWN: case BN_K_PGUP: case BN_K_PGDN:
    case BN_K_PLUS: case BN_K_MINUS: case BN_K_LBRACKET: case BN_K_RBRACKET: case BN_K_COMMA:
    case BN_K_PERIOD: case BN_K_SEMICOLON: case BN_K_QUOTE: case BN_K_BACKSPACE:
        return 1;
    default:
        return 0;
    }
}

/* Координаты окна (логические) → пиксели drawable. */
static void to_pixels(float x, float y, int32_t *px, int32_t *py)
{
    int ww = 0, wh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(g_win, &ww, &wh);
    SDL_GetWindowSizeInPixels(g_win, &pw, &ph);
    *px = ww > 0 ? (int32_t)(x * (float)pw / (float)ww) : (int32_t)x;
    *py = wh > 0 ? (int32_t)(y * (float)ph / (float)wh) : (int32_t)y;
}

void bn_plat_poll(bn_plat_events *ev)
{
    memset(ev, 0, sizeof *ev);
    if (g_headless) return;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT:
            ev->quit = 1;
            break;
        case SDL_EVENT_KEY_DOWN: {
            const int32_t key = map_key(e.key.key);
            if (key && ev->nkeys < BN_PLAT_MAX_KEYQ && (!e.key.repeat || repeats(key))) {
                uint32_t m = 0;
                if (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) m |= BN_KM_CTRL;
                if (e.key.mod & SDL_KMOD_SHIFT) m |= BN_KM_SHIFT;
                if (e.key.mod & SDL_KMOD_ALT) m |= BN_KM_ALT;
                ev->keyq[ev->nkeys].key = key;
                ev->keyq[ev->nkeys].mods = m;
                ev->nkeys++;
            }
            if (e.key.repeat) break;
            if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))
                ev->toggle_fullscreen = 1;
            if (g_editor) break;            /* остальное в редакторе — его клавиши */
            /* Esc на web принадлежит браузеру (выход из fullscreen/pointer lock), поэтому
             * на native Esc сначала отпускает захваченную мышь и только потом выходит. */
            if (e.key.key == SDLK_ESCAPE && !bn_plat_is_web()) {
                if (mouse_captured()) SDL_SetWindowRelativeMouseMode(g_win, false);
                else ev->quit = 1;
            }
            if (e.key.key == SDLK_F2) ev->toggle_scanlines = 1;
            if (e.key.key == SDLK_F3) ev->toggle_view = 1;
            if (e.key.key == SDLK_F5) ev->reload = 1;
            if (e.key.key == SDLK_T) ev->toggle_tilt = 1;
            if (e.key.key == SDLK_N) ev->toggle_noclip = 1;
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            const int down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
#if !defined(__EMSCRIPTEN__)
            if (down && !g_editor && e.button.button == SDL_BUTTON_LEFT && g_win && !mouse_captured())
                SDL_SetWindowRelativeMouseMode(g_win, true);
#endif
            const int32_t b = e.button.button == SDL_BUTTON_LEFT ? 1 : e.button.button == SDL_BUTTON_RIGHT ? 2 : 0;
            if (b && ev->nbuttons < BN_PLAT_MAX_BTNQ) {
                int32_t px, py;
                to_pixels(e.button.x, e.button.y, &px, &py);
                ev->btnq[ev->nbuttons].button = b;
                ev->btnq[ev->nbuttons].down = down;
                ev->btnq[ev->nbuttons].x = px;
                ev->btnq[ev->nbuttons].y = py;
                ev->nbuttons++;
                g_ptr_x = px;
                g_ptr_y = py;
            }
            break;
        }
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            g_ptr_x = g_ptr_y = -1;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            ev->wheel += e.wheel.y > 0 ? 1 : (e.wheel.y < 0 ? -1 : 0);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (mouse_captured()) {
                g_mouse_fx += e.motion.xrel;
                g_mouse_fy += e.motion.yrel;
            } else {
                to_pixels(e.motion.x, e.motion.y, &g_ptr_x, &g_ptr_y);
                if (e.motion.state & SDL_BUTTON_RMASK) {
                    g_rdrag_fx += e.motion.xrel;
                    g_rdrag_fy += e.motion.yrel;
                }
            }
            break;
        default:
            break;
        }
    }
    ev->keys = held_keys();
    ev->ptr_x = g_ptr_x;
    ev->ptr_y = g_ptr_y;
    ev->rdrag_dx = (int32_t)g_rdrag_fx;
    ev->rdrag_dy = (int32_t)g_rdrag_fy;
    g_rdrag_fx -= (float)ev->rdrag_dx;
    g_rdrag_fy -= (float)ev->rdrag_dy;
    ev->mouse_captured = mouse_captured();
    ev->mouse_dx = (int32_t)g_mouse_fx;
    ev->mouse_dy = (int32_t)g_mouse_fy;
    g_mouse_fx -= (float)ev->mouse_dx;
    g_mouse_fy -= (float)ev->mouse_dy;
}

void bn_plat_drawable_size(int32_t *w, int32_t *h)
{
    int iw = 0, ih = 0;
    if (g_win) SDL_GetWindowSizeInPixels(g_win, &iw, &ih);
    *w = iw;
    *h = ih;
}

void bn_plat_swap(void)
{
    if (g_win) SDL_GL_SwapWindow(g_win);
}

void bn_plat_set_fullscreen(int32_t on)
{
    if (!g_win) return;
    SDL_SetWindowFullscreen(g_win, on ? true : false);
}

void *bn_plat_gl_getproc(const char *name)
{
    SDL_FunctionPointer fp = SDL_GL_GetProcAddress(name);
    void *p;
    memcpy(&p, &fp, sizeof p);   /* function pointer → void*: см. bn_gl.c */
    return p;
}

/* ---- звук ---- */

static SDL_AudioStream *g_audio;

int bn_plat_audio_open(int32_t rate)
{
    if (g_headless || g_audio) return g_audio != NULL;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { fprintf(stderr, "[bn] audio: %s\n", SDL_GetError()); return 0; }
    SDL_AudioSpec spec;
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = rate;
    g_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!g_audio) { fprintf(stderr, "[bn] audio: %s\n", SDL_GetError()); return 0; }
    SDL_ResumeAudioStreamDevice(g_audio);
    return 1;
}

void bn_plat_audio_close(void)
{
    if (g_audio) SDL_DestroyAudioStream(g_audio);
    g_audio = NULL;
}

int32_t bn_plat_audio_queued(void)
{
    return g_audio ? SDL_GetAudioStreamQueued(g_audio) / 4 : 0;
}

void bn_plat_audio_put(const int16_t *frames, int32_t n)
{
    if (g_audio && n > 0) SDL_PutAudioStreamData(g_audio, frames, n * 4);
}
