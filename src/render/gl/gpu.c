/*
 * gpu.c — GPU-бэкенд «Millennium», режим палитры (M9.2–M9.3, ADR-0010), см. bn_gpu.h.
 *
 * Данные:
 *   - атлас тайлов R8 (столбец тайла — X атласа) и таблица тайлов (x, y, wlog, hlog);
 *   - palookup R8 256 × (32·перекрасок) — те же таблицы, что у SW8;
 *   - сетка карты из bn_mapmesh: вершины полов и потолков (точка стены × 2 плоскости), части
 *     стен (4 вершины: начало и конец, верх и низ); перестраиваются, только когда изменилось XY;
 *   - таблицы плоскостей (8 texel) и частей стен (4 texel) RGBA32F — каждый кадр: свет,
 *     высоты дверей и лифтов, панорамирование меняются по тикам; в GPU уходят только строки,
 *     которые изменились;
 *   - спрайты (M9.3) — четырёхугольники, которые CPU строит каждый кадр по формулам SW8
 *     (sw8_masks.c), и их таблица (4 texel на спрайт).
 * Кадр: свой кадровый буфер (R8 + глубина и стенсил) размером с кадр SW8.
 *
 * M9.4 (ADR-0011): видимость — от SW8. Каждый кадр SW8 проходит карту в режиме «только
 * видимость» и даёт владельцев пикселей (вид, сектор) отрезками колонок и список видов: основной,
 * зеркала, стены-порталы, плоскости-порталы (TROR, вода) — с камерами, спрайтами и решётками
 * каждого. Отрезки разворачиваются в карту владельцев (R32UI) на GPU (owner.vert).
 * GPU рисует виды от листьев к корню (поддерево вида — раньше него). Для вида: окна его детей
 * (поверхность окна — в буфер поверхностей и глубины, вода — ещё и полупрозрачно поверх),
 * полы, потолки и стены в пикселях вида, непрозрачные решётки, непрозрачные спрайты, затем
 * полупрозрачные спрайты и решётки по одному, сзади вперёд: перед каждым кадр копируется в
 * текстуру — шейдеру нужен индекс под пикселем для таблицы transluc. Кадр остаётся текстурой
 * (bn_gpu_color_texture → present) или читается обратно в bn_frame8.
 */
#include "bn_gpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "render/bn_gl.h"
#include "render/mesh/bn_mesh.h"
#include "render/sw8/sw8_render.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "world/bn_geom.h"

extern const char bn_shader_world_vert[];
extern const char bn_shader_world_frag[];
extern const char bn_shader_owner_vert[];
extern const char bn_shader_owner_frag[];
extern const char bn_shader_post_vert[];
extern const char bn_shader_post_frag[];
extern const char bn_shader_bloom_frag[];
extern const char bn_shader_shadow_frag[];

#define TEXW          4096         /* ширина таблиц данных (texel) */
#define PLANE_TEXELS  8
#define PART_TEXELS   5
#define SPRITE_TEXELS 6            /* M9.6: texel 4–5 — привязка модели вокселей */
#define GPU_NEAR      0.25f        /* как BN_VIS_NEAR у SW8 */
#define GPU_FAR       1048576.0f   /* глубина пишется линейно: f / FAR */

typedef struct { float x, y; int32_t plane; } pvert;
typedef struct { float x, y, ox, oy; int32_t part, corner; } wvert;
typedef struct { float x, y, z, u, v; int32_t id; } svert;
/* полупрозрачный предмет: спрайт (номер квадрата) или решётка (номер части стены), ключ — глубина */
typedef struct { float f; int32_t kind, index; } titem;    /* kind: 0 — спрайт, 1 — решётка, 2 — воксели спрайта */
/* спрайт кадра до построения: группа (1 — непрозрачные, 2 — полупрозрачные; оба — сзади вперёд,
 * видимость — правило SW8 в шейдере), глубина центра, номер в мире */
typedef struct { float f; int32_t grp, j; } sref;
/* непрозрачный предмет вида по порядку SW8: подряд идущие квадраты спрайтов [first, first + count)
 * (kind 0) или модель вокселей спрайта first (kind 1, M9.6) */
typedef struct { int32_t kind, first, count; } oitem;
/* вид кадра у GPU: квадраты спрайтов (сначала непрозрачные), непрозрачные предметы по порядку,
 * полупрозрачные предметы, решётки */
typedef struct { int32_t q0, nq, oi0, noi, ti0, nti, om0, nom; } gview;

/* Таблица данных RGBA32F и её копия на CPU: в GPU уходят только изменившиеся строки. */
typedef struct { GLuint tex; int32_t rows; float *shadow; size_t shadow_cap; } table;

struct bn_gpu {
    const bn_tileset *ts;
    const bn_paldata *pd;
    GLuint prog;
    GLint  u_planes, u_parts, u_atlas, u_tiles, u_lookup, u_mode, u_cam, u_dir, u_proj, u_size, u_turns;
    GLint  u_sprites, u_trans, u_dst, u_id, u_pass;
    GLint  u_own, u_test, u_vrange, u_flip, u_only, u_water, u_clip, u_clip_cam;
    table  t_planes, t_parts, t_sprites;
    GLuint tex_atlas, tex_tiles, tex_lookup, tex_trans, tex_dst, tex_id;
    float *tile_info;             /* тайл → (x, y, wlog, hlog) в атласе — для обновления одного тайла */
    GLuint vao_p, vao_w, vao_s, vbo_p, vbo_w, vbo_s, ibo_p, ibo_w, ibo_s;
    /* M9.6 (ADR-0014): сетки моделей вокселей (все модели набора в одном буфере) */
    GLuint vao_v, vbo_v, ibo_v;
    GLint  u_vox_reset;
    const bn_voxset *vox_set;
    uint32_t vox_gen;
    int32_t  vox_ready;
    int32_t  vox_first[BN_VOX_MAXMODELS], vox_count[BN_VOX_MAXMODELS];   /* индексы модели в ibo_v */
    float    vox_lt[BN_VOX_MAXMODELS][8];  /* свет модели (как tile_fb): число, r, g, b, доля высоты; −1 — не считан */
    oitem   *oi;
    size_t   oi_cap;
    int32_t np_idx, nw_idx;
    svert  *sv;                   /* спрайты кадра: сначала непрозрачные, потом полупрозрачные */
    size_t  sv_cap;
    float  *sbuf;
    size_t  sbuf_cap;
    titem  *ti;
    size_t  ti_cap;
    sref   *sr;
    size_t  sr_cap;
    uint32_t *six;
    size_t  six_cap;
    GLuint fbo, fbo_s, tex_color, rb_depth;   /* fbo — мир (кадр + поверхности), fbo_s — спрайты (кадр) */
    int32_t fw, fh;
    bn_mapmesh mesh;
    int32_t have_mesh;
    uint64_t parts_hash;
    bn_wall_part *parts;          /* части стен текущего кадра */
    int32_t nparts;
    size_t  parts_cap;
    float  *pbuf, *wbuf;          /* таблицы плоскостей и частей */
    size_t  pbuf_cap, wbuf_cap;
    uint8_t *rb;
    size_t   rb_cap;
    int32_t  tiles_dirty;
    /* M9.4: оракул видимости SW8 и виды кадра */
    bn_sw8_renderer   *oracle;
    bn_sw8_visibility *vis;
    GLuint    prog_own, vao_e, fbo_o;
    GLint     uo_runs, uo_size;
    GLuint    tex_own;            /* карта владельцев (R32UI) — разворачивается из отрезков */
    GLuint    tex_runs;           /* отрезки владельцев (RGBA32UI, TEXW в строке) */
    int32_t   runs_rows;
    /* M9.5 true color: кадр HDR (RGBA16F, иначе RGBA8) → тон → tex_out (RGBA8 sRGB) */
    int32_t   tc, tc_exact;           /* режим, который просили */
    int32_t   fbo_tc;                 /* режим, под который собраны вложения кадра */
    GLenum    hdr_fmt;
    GLuint    prog_post, fbo_out, tex_out, tex_palrgb, tex_inv;
    GLint     up_hdr, up_exact, up_inv, up_palrgb, u_tc, u_tc_exact, u_emissive, u_palrgb;
    /* M9.5 свет (ADR-0013): источники — спрайты с fullbright-пикселями, списки по секторам */
    float    *tile_fb;                /* тайл → 8 float: число fullbright-пикселей (−1 — не считан), r, g, b
                                         * (линейные средние), средняя строка (доля высоты: 0 — верх) */
    size_t    tile_fb_cap;
    int32_t   tile_fb_dirty;
    table     t_lights, t_seclist, t_lidx;
    float    *lbuf, *slbuf, *libuf;
    size_t    lbuf_cap, slbuf_cap, libuf_cap;
    int32_t  *lpair, *lqueue, *lseen, *lcount;
    size_t    lpair_cap, lqueue_cap, lseen_cap, lcount_cap;
    int32_t   lgen, nlights, lights_on;
    GLint     u_lights, u_seclist, u_lidx, u_lights_on;
    /* M9.5 свечение: яркое → половинный размер → размытие X, Y → в тон */
    GLuint    prog_bloom, tex_bl[2], fbo_bl[2];
    int32_t   bw, bh, bloom_on;
    GLint     ub_src, ub_step, ub_texel, ub_threshold, up_bloom, up_bloom_k, up_size;
    /* M9.5 часть 2: атлас теней (кубические карты глубины ближайших источников) и туман */
    GLuint    prog_shadow, tex_shadow, fbo_shadow;
    GLint     us_planes, us_parts, us_mode, us_pass, us_cam, us_dir, us_proj, us_size, us_flip, us_only, us_clip_cam, us_face, us_light;
    GLint     u_face, u_shadow, u_fog_on;
    int32_t   shadows_on, fog_on, nshadow;
    float     fog[BN_PAL_MAXREMAPS][3];   /* цвет тумана по перекраске пола (линейный), 0 — нет тумана */
    int32_t  *wall_part0;         /* стена → её первая часть (−1 — нет) */
    size_t    wall_part0_cap;
    int32_t  *sec_idx0, *sec_nidx;/* сектор → индексы его полов и потолков в ibo_p */
    size_t    sec_cap;
    gview    *gv;
    size_t    gv_cap;
    int32_t  *omask;              /* непрозрачные решётки видов (номера частей) */
    size_t    omask_cap;
};

/* ---- шейдеры ---- */

static GLuint compile(GLenum type, const char *body)
{
    const GLchar *src[2] = { BN_GL_SHADER_HEADER, body };
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 2, src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        GLsizei n = 0;
        glGetShaderInfoLog(sh, (GLsizei)sizeof log, &n, log);
        fprintf(stderr, "[bn] gpu: shader compile failed (%s):\n%.*s\n", type == GL_VERTEX_SHADER ? "vert" : "frag", (int)n, log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint link_program(const char *vsrc, const char *fsrc)
{
    GLuint vs = compile(GL_VERTEX_SHADER, vsrc), fs = compile(GL_FRAGMENT_SHADER, fsrc);
    if (!vs || !fs) { if (vs) glDeleteShader(vs); if (fs) glDeleteShader(fs); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        GLsizei n = 0;
        glGetProgramInfoLog(p, (GLsizei)sizeof log, &n, log);
        fprintf(stderr, "[bn] gpu: program link failed:\n%.*s\n", (int)n, log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

/* sRGB → линейный, приближение c²·(0,2c + 0,8) */
static float srgb_lin(uint8_t v) { const float c = (float)v / 255.0f; return c * c * (0.2f * c + 0.8f); }

static GLuint new_texture(void)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

/* ---- рост буферов ---- */

static size_t grow_size(size_t cap, size_t need)
{
    size_t c = cap ? cap : 1024;
    while (c < need) c *= 2;
    return c;
}

#define BN_DEFINE_GROW(name, T)                                       \
    static int name(T **p, size_t *cap, size_t need)                  \
    {                                                                 \
        if (need <= *cap) return 0;                                   \
        const size_t c = grow_size(*cap, need);                       \
        T *q = (T *)realloc(*p, c * sizeof(T));                       \
        if (!q) return -1;                                            \
        *p = q;                                                       \
        *cap = c;                                                     \
        return 0;                                                     \
    }
BN_DEFINE_GROW(grow_f, float)
BN_DEFINE_GROW(grow_u8, uint8_t)
BN_DEFINE_GROW(grow_u32, uint32_t)
BN_DEFINE_GROW(grow_parts, bn_wall_part)
BN_DEFINE_GROW(grow_sv, svert)
BN_DEFINE_GROW(grow_ti, titem)
BN_DEFINE_GROW(grow_sr, sref)
BN_DEFINE_GROW(grow_i32, int32_t)
BN_DEFINE_GROW(grow_gv, gview)
BN_DEFINE_GROW(grow_oi, oitem)
#undef BN_DEFINE_GROW

/* ---- атлас тайлов ---- */

/* Тайл в атлас: столбец тайла — X атласа (данные тайла — по столбцам). */
static void put_tile(bn_gpu *g, int32_t pic)
{
    const bn_tile *t = &g->ts->tiles[pic];
    if (!t->data) return;
    const float *e = g->tile_info + 4 * pic;
    const int32_t tw = 1 << t->wlog, th = 1 << t->hlog;
    uint8_t *buf = (uint8_t *)malloc((size_t)tw * (size_t)th);
    if (!buf) return;
    for (int32_t u = 0; u < tw; ++u)
        for (int32_t v = 0; v < th; ++v) buf[(size_t)v * (size_t)tw + (size_t)u] = t->data[((size_t)u << t->hlog) + (size_t)v];
    glBindTexture(GL_TEXTURE_2D, g->tex_atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, (GLint)e[0], (GLint)e[1], tw, th, GL_RED, GL_UNSIGNED_BYTE, buf);
    free(buf);
}

static void upload_tiles(bn_gpu *g)
{
    const bn_tileset *ts = g->ts;
    const int32_t n = ts->count;
    int32_t *order = (int32_t *)malloc((size_t)(n ? n : 1) * sizeof(int32_t));
    if (!g->tile_info) g->tile_info = (float *)malloc((size_t)TEXW * 4 * sizeof(float));
    if (!order || !g->tile_info) { free(order); return; }
    float *info = g->tile_info;
    memset(info, 0, (size_t)TEXW * 4 * sizeof(float));
    /* полки: тайлы по убыванию высоты, затем по номеру — раскладка одинакова везде */
    int32_t m = 0;
    for (int32_t i = 0; i < n; ++i) if (ts->tiles[i].data) order[m++] = i;
    for (int32_t i = 1; i < m; ++i) {
        const int32_t t = order[i];
        int32_t j = i - 1;
        while (j >= 0 && (ts->tiles[order[j]].hlog < ts->tiles[t].hlog ||
                          (ts->tiles[order[j]].hlog == ts->tiles[t].hlog && order[j] > t))) { order[j + 1] = order[j]; --j; }
        order[j + 1] = t;
    }
    int32_t aw = 2048, ah = 0;
    for (int pass = 0; pass < 2; ++pass) {
        int32_t x = 0, y = 0, shelf = 0;
        for (int32_t k = 0; k < m; ++k) {
            const bn_tile *t = &ts->tiles[order[k]];
            const int32_t tw = 1 << t->wlog, th = 1 << t->hlog;
            if (x + tw > aw) { x = 0; y += shelf; shelf = 0; }
            float *e = info + 4 * order[k];
            e[0] = (float)x; e[1] = (float)y; e[2] = (float)t->wlog; e[3] = (float)t->hlog;
            x += tw;
            if (th > shelf) shelf = th;
        }
        ah = y + shelf;
        if (ah <= 4096 || aw == 4096) break;
        aw = 4096;                                    /* не влезло в 2048×4096 — шире */
    }
    if (ah < 1) ah = 1;
    glBindTexture(GL_TEXTURE_2D, g->tex_atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, aw, ah, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
    for (int32_t k = 0; k < m; ++k) put_tile(g, order[k]);
    glBindTexture(GL_TEXTURE_2D, g->tex_tiles);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, TEXW, 1, 0, GL_RGBA, GL_FLOAT, info);
    free(order);
    g->tiles_dirty = 0;
}

void bn_gpu_tile_updated(bn_gpu *g, int32_t picnum)
{
    if (!g || g->tiles_dirty || !g->tile_info) return;
    const int32_t pic = (int32_t)((uint32_t)picnum % (uint32_t)g->ts->count);
    put_tile(g, pic);
    if (g->tile_fb && (size_t)pic * 8 < g->tile_fb_cap) g->tile_fb[8 * pic] = -1.0f;   /* свет тайла — пересчитать */
}

static void upload_lookup(bn_gpu *g)
{
    const int32_t rows = 32 * (g->pd->nremaps > 0 ? g->pd->nremaps : 1);
    glBindTexture(GL_TEXTURE_2D, g->tex_lookup);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 256, rows, 0, GL_RED, GL_UNSIGNED_BYTE, &g->pd->lookup[0][0][0]);
    glBindTexture(GL_TEXTURE_2D, g->tex_trans);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 256, 256, 0, GL_RED, GL_UNSIGNED_BYTE, &g->pd->transluc[0][0]);
}

static void bind_attr_f(GLuint idx, GLint n, size_t stride, size_t off)
{
    glEnableVertexAttribArray(idx);
    glVertexAttribPointer(idx, n, GL_FLOAT, GL_FALSE, (GLsizei)stride, (const void *)off);
}

static void bind_attr_i(GLuint idx, size_t stride, size_t off)
{
    glEnableVertexAttribArray(idx);
    glVertexAttribIPointer(idx, 1, GL_INT, (GLsizei)stride, (const void *)off);
}

bn_gpu *bn_gpu_create(const bn_tileset *ts, const bn_paldata *pd)
{
    bn_gpu *g = (bn_gpu *)calloc(1, sizeof *g);
    if (!g) return NULL;
    g->ts = ts;
    g->pd = pd;
    g->prog = link_program(bn_shader_world_vert, bn_shader_world_frag);
    if (!g->prog) { free(g); return NULL; }
    g->prog_own = link_program(bn_shader_owner_vert, bn_shader_owner_frag);
    if (!g->prog_own) { glDeleteProgram(g->prog); free(g); return NULL; }
    g->prog_post = link_program(bn_shader_post_vert, bn_shader_post_frag);
    if (!g->prog_post) { glDeleteProgram(g->prog); glDeleteProgram(g->prog_own); free(g); return NULL; }
    g->prog_bloom = link_program(bn_shader_post_vert, bn_shader_bloom_frag);
    if (!g->prog_bloom) { glDeleteProgram(g->prog); glDeleteProgram(g->prog_own); glDeleteProgram(g->prog_post); free(g); return NULL; }
    g->ub_src = glGetUniformLocation(g->prog_bloom, "u_src");
    g->ub_step = glGetUniformLocation(g->prog_bloom, "u_step");
    g->ub_texel = glGetUniformLocation(g->prog_bloom, "u_texel");
    g->ub_threshold = glGetUniformLocation(g->prog_bloom, "u_threshold");
    g->up_bloom = glGetUniformLocation(g->prog_post, "u_bloom");
    g->up_bloom_k = glGetUniformLocation(g->prog_post, "u_bloom_k");
    g->up_size = glGetUniformLocation(g->prog_post, "u_size");
    g->bloom_on = 1;
    g->prog_shadow = link_program(bn_shader_world_vert, bn_shader_shadow_frag);
    if (!g->prog_shadow) { glDeleteProgram(g->prog); glDeleteProgram(g->prog_own); glDeleteProgram(g->prog_post);
                           glDeleteProgram(g->prog_bloom); free(g); return NULL; }
    {
        const GLuint ps = g->prog_shadow;
        g->us_planes = glGetUniformLocation(ps, "u_planes"); g->us_parts = glGetUniformLocation(ps, "u_parts");
        g->us_mode = glGetUniformLocation(ps, "u_mode"); g->us_pass = glGetUniformLocation(ps, "u_pass");
        g->us_cam = glGetUniformLocation(ps, "u_cam"); g->us_dir = glGetUniformLocation(ps, "u_dir");
        g->us_proj = glGetUniformLocation(ps, "u_proj"); g->us_size = glGetUniformLocation(ps, "u_size");
        g->us_flip = glGetUniformLocation(ps, "u_flip"); g->us_only = glGetUniformLocation(ps, "u_only");
        g->us_clip_cam = glGetUniformLocation(ps, "u_clip_cam"); g->us_face = glGetUniformLocation(ps, "u_face");
        g->us_light = glGetUniformLocation(ps, "u_light");
    }
    g->u_face = glGetUniformLocation(g->prog, "u_face");
    g->u_shadow = glGetUniformLocation(g->prog, "u_shadow");
    g->u_fog_on = glGetUniformLocation(g->prog, "u_fog_on");
    g->shadows_on = 1;
    g->fog_on = 1;
    /* Туман по перекраске (M9.5): перекраска-тонировка (меняет серую рампу — тревога, кислота,
     * ночь) даёт цвет — средний цвет перекрашенной середины серой рампы относительно исходной;
     * pal 0 и перекраски-замены (синий → красный) серую рампу не трогают — тумана нет. */
    {
        float base = 0.0f;
        for (int32_t sh = 4; sh <= 12; ++sh) base += srgb_lin(pd->pal.rgb[bn_pal_index(BN_RAMP_GRAY, sh)][1]);
        for (int32_t k = 0; k < pd->nremaps && k < BN_PAL_MAXREMAPS; ++k) {
            int tint = 0;
            float sum[3] = { 0.0f, 0.0f, 0.0f };
            for (int32_t sh = 4; sh <= 12; ++sh) {
                const int32_t c = bn_pal_index(BN_RAMP_GRAY, sh), m = pd->remap[k][c];
                if (m != c) tint = 1;
                for (int ch = 0; ch < 3; ++ch) sum[ch] += srgb_lin(pd->pal.rgb[m][ch]);
            }
            for (int ch = 0; ch < 3; ++ch) g->fog[k][ch] = tint && base > 0.0f ? 0.5f * sum[ch] / base : 0.0f;
        }
    }
    g->up_hdr = glGetUniformLocation(g->prog_post, "u_hdr");
    g->up_exact = glGetUniformLocation(g->prog_post, "u_exact");
    g->up_inv = glGetUniformLocation(g->prog_post, "u_inv");
    g->up_palrgb = glGetUniformLocation(g->prog_post, "u_palrgb");
    g->u_tc = glGetUniformLocation(g->prog, "u_tc");
    g->u_tc_exact = glGetUniformLocation(g->prog, "u_tc_exact");
    g->u_emissive = glGetUniformLocation(g->prog, "u_emissive");
    g->u_palrgb = glGetUniformLocation(g->prog, "u_palrgb");
    g->u_lights = glGetUniformLocation(g->prog, "u_lights");
    g->u_seclist = glGetUniformLocation(g->prog, "u_seclist");
    g->u_lidx = glGetUniformLocation(g->prog, "u_lidx");
    g->u_lights_on = glGetUniformLocation(g->prog, "u_lights_on");
    g->lights_on = 1;
    g->tile_fb_dirty = 1;
    g->uo_runs = glGetUniformLocation(g->prog_own, "u_runs");
    g->uo_size = glGetUniformLocation(g->prog_own, "u_size");
    g->u_planes = glGetUniformLocation(g->prog, "u_planes");
    g->u_parts = glGetUniformLocation(g->prog, "u_parts");
    g->u_atlas = glGetUniformLocation(g->prog, "u_atlas");
    g->u_tiles = glGetUniformLocation(g->prog, "u_tiles");
    g->u_lookup = glGetUniformLocation(g->prog, "u_lookup");
    g->u_sprites = glGetUniformLocation(g->prog, "u_sprites");
    g->u_trans = glGetUniformLocation(g->prog, "u_trans");
    g->u_dst = glGetUniformLocation(g->prog, "u_dst");
    g->u_id = glGetUniformLocation(g->prog, "u_id");
    g->u_mode = glGetUniformLocation(g->prog, "u_mode");
    g->u_pass = glGetUniformLocation(g->prog, "u_pass");
    g->u_cam = glGetUniformLocation(g->prog, "u_cam");
    g->u_dir = glGetUniformLocation(g->prog, "u_dir");
    g->u_proj = glGetUniformLocation(g->prog, "u_proj");
    g->u_size = glGetUniformLocation(g->prog, "u_size");
    g->u_turns = glGetUniformLocation(g->prog, "u_cam_turns");
    g->u_own = glGetUniformLocation(g->prog, "u_own");
    g->u_test = glGetUniformLocation(g->prog, "u_test");
    g->u_vrange = glGetUniformLocation(g->prog, "u_vrange");
    g->u_flip = glGetUniformLocation(g->prog, "u_flip");
    g->u_only = glGetUniformLocation(g->prog, "u_only");
    g->u_water = glGetUniformLocation(g->prog, "u_water");
    g->u_clip = glGetUniformLocation(g->prog, "u_clip");
    g->u_clip_cam = glGetUniformLocation(g->prog, "u_clip_cam");
    g->oracle = bn_sw8_renderer_create(ts, pd);
    g->vis = (bn_sw8_visibility *)calloc(1, sizeof *g->vis);
    if (!g->oracle || !g->vis) {
        bn_sw8_renderer_destroy(g->oracle);
        free(g->vis);
        glDeleteProgram(g->prog);
        glDeleteProgram(g->prog_own);
        free(g);
        return NULL;
    }
    g->t_planes.tex = new_texture();
    g->t_parts.tex = new_texture();
    g->t_sprites.tex = new_texture();
    g->tex_atlas = new_texture();
    g->tex_tiles = new_texture();
    g->tex_lookup = new_texture();
    g->tex_trans = new_texture();
    g->tex_dst = new_texture();
    g->tex_id = new_texture();
    g->tex_own = new_texture();
    g->tex_runs = new_texture();
    g->tex_out = new_texture();
    g->t_lights.tex = new_texture();
    g->t_seclist.tex = new_texture();
    g->t_lidx.tex = new_texture();
    g->tex_palrgb = new_texture();
    {   /* базовая палитра для true color (M9.5): RGBA8 256×1, sRGB */
        uint8_t rgba[256 * 4];
        for (int i = 0; i < 256; ++i) {
            rgba[4 * i] = pd->pal.rgb[i][0]; rgba[4 * i + 1] = pd->pal.rgb[i][1]; rgba[4 * i + 2] = pd->pal.rgb[i][2];
            rgba[4 * i + 3] = 255;
        }
        glBindTexture(GL_TEXTURE_2D, g->tex_palrgb);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    upload_tiles(g);
    upload_lookup(g);
    GLuint vao[4], buf[6];
    glGenVertexArrays(4, vao);
    g->vao_e = vao[3];                                    /* без атрибутов: отрезки — по gl_VertexID */
    glGenBuffers(6, buf);
    g->vao_p = vao[0]; g->vao_w = vao[1]; g->vao_s = vao[2];
    g->vbo_p = buf[0]; g->vbo_w = buf[1]; g->vbo_s = buf[2]; g->ibo_p = buf[3]; g->ibo_w = buf[4]; g->ibo_s = buf[5];
    /* WebGL2: отключённый целочисленный атрибут шейдера — INVALID_OPERATION при отрисовке.
     * Атрибуты, которые режим не читает, указывают на имеющиеся данные. */
    glBindVertexArray(g->vao_p);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_p);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_p);
    bind_attr_f(0, 2, sizeof(pvert), 0);
    bind_attr_i(1, sizeof(pvert), offsetof(pvert, plane));
    bind_attr_f(2, 2, sizeof(pvert), 0);
    bind_attr_i(3, sizeof(pvert), offsetof(pvert, plane));
    glBindVertexArray(g->vao_w);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_w);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_w);
    bind_attr_f(0, 2, sizeof(wvert), 0);
    bind_attr_f(2, 2, sizeof(wvert), offsetof(wvert, ox));
    bind_attr_i(1, sizeof(wvert), offsetof(wvert, part));
    bind_attr_i(3, sizeof(wvert), offsetof(wvert, corner));
    glBindVertexArray(g->vao_s);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_s);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_s);
    bind_attr_f(0, 2, sizeof(svert), 0);
    bind_attr_f(4, 1, sizeof(svert), offsetof(svert, z));
    bind_attr_f(5, 2, sizeof(svert), offsetof(svert, u));
    bind_attr_i(1, sizeof(svert), offsetof(svert, id));
    bind_attr_f(2, 2, sizeof(svert), 0);
    bind_attr_i(3, sizeof(svert), offsetof(svert, id));
    /* M9.6: вершина модели вокселей — тот же формат: точка модели, uv угла грани, упаковка в id */
    glGenVertexArrays(1, &g->vao_v);
    glGenBuffers(1, &g->vbo_v);
    glGenBuffers(1, &g->ibo_v);
    glBindVertexArray(g->vao_v);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_v);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(svert), NULL, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_v);
    bind_attr_f(0, 2, sizeof(svert), 0);
    bind_attr_f(4, 1, sizeof(svert), offsetof(svert, z));
    bind_attr_f(5, 2, sizeof(svert), offsetof(svert, u));
    bind_attr_i(1, sizeof(svert), offsetof(svert, id));
    bind_attr_f(2, 2, sizeof(svert), 0);
    bind_attr_i(3, sizeof(svert), offsetof(svert, id));
    g->u_vox_reset = glGetUniformLocation(g->prog, "u_vox_reset");
    glBindVertexArray(0);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) fprintf(stderr, "[bn] gpu: GL error after init: 0x%04x\n", (unsigned)err);
    return g;
}

void bn_gpu_destroy(bn_gpu *g)
{
    if (!g) return;
    GLuint tex[15] = { g->t_planes.tex, g->t_parts.tex, g->t_sprites.tex, g->tex_atlas, g->tex_tiles, g->tex_lookup,
                       g->tex_trans, g->tex_dst, g->tex_color, g->tex_id, g->tex_own, g->tex_runs, g->tex_out, g->tex_palrgb,
                       g->tex_inv };
    glDeleteTextures(15, tex);
    GLuint ltex[3] = { g->t_lights.tex, g->t_seclist.tex, g->t_lidx.tex };
    glDeleteTextures(3, ltex);
    free(g->tile_fb); free(g->lbuf); free(g->slbuf); free(g->libuf); free(g->lpair); free(g->lqueue); free(g->lseen);
    free(g->lcount); free(g->t_lights.shadow); free(g->t_seclist.shadow); free(g->t_lidx.shadow);
    GLuint buf[6] = { g->vbo_p, g->vbo_w, g->vbo_s, g->ibo_p, g->ibo_w, g->ibo_s };
    glDeleteBuffers(6, buf);
    GLuint vao[4] = { g->vao_p, g->vao_w, g->vao_s, g->vao_e };
    glDeleteVertexArrays(4, vao);
    if (g->fbo) glDeleteFramebuffers(1, &g->fbo);
    if (g->fbo_o) glDeleteFramebuffers(1, &g->fbo_o);
    if (g->fbo_out) glDeleteFramebuffers(1, &g->fbo_out);
    glDeleteProgram(g->prog_own);
    glDeleteProgram(g->prog_post);
    glDeleteProgram(g->prog_bloom);
    glDeleteProgram(g->prog_shadow);
    glDeleteVertexArrays(1, &g->vao_v);
    glDeleteBuffers(1, &g->vbo_v);
    glDeleteBuffers(1, &g->ibo_v);
    free(g->oi);
    if (g->tex_shadow) glDeleteTextures(1, &g->tex_shadow);
    if (g->fbo_shadow) glDeleteFramebuffers(1, &g->fbo_shadow);
    if (g->tex_bl[0]) glDeleteTextures(2, g->tex_bl);
    if (g->fbo_bl[0]) glDeleteFramebuffers(2, g->fbo_bl);
    if (g->fbo_s) glDeleteFramebuffers(1, &g->fbo_s);
    if (g->rb_depth) glDeleteRenderbuffers(1, &g->rb_depth);
    glDeleteProgram(g->prog);
    bn_mapmesh_free(&g->mesh);
    free(g->parts); free(g->pbuf); free(g->wbuf); free(g->rb); free(g->tile_info);
    free(g->sv); free(g->sbuf); free(g->ti); free(g->six); free(g->sr);
    free(g->t_planes.shadow); free(g->t_parts.shadow); free(g->t_sprites.shadow);
    bn_sw8_renderer_destroy(g->oracle);
    if (g->vis) bn_sw8_visibility_free(g->vis);
    free(g->vis); free(g->wall_part0); free(g->sec_idx0); free(g->sec_nidx); free(g->gv); free(g->omask);
    free(g);
}

void bn_gpu_tiles_changed(bn_gpu *g) { if (g) { g->tiles_dirty = 1; g->tile_fb_dirty = 1; } }

void bn_gpu_set_lights(bn_gpu *g, int on) { if (g) g->lights_on = on ? 1 : 0; }
void bn_gpu_set_bloom(bn_gpu *g, int on) { if (g) g->bloom_on = on ? 1 : 0; }
void bn_gpu_set_shadows(bn_gpu *g, int on) { if (g) g->shadows_on = on ? 1 : 0; }
void bn_gpu_set_fog(bn_gpu *g, int on) { if (g) g->fog_on = on ? 1 : 0; }
int32_t bn_gpu_shadow_count(const bn_gpu *g) { return g ? g->nshadow : 0; }

/* ---- сетка ---- */

/* Вершины и индексы полов и потолков: вершина 2i + пол — точка стены i. */
static int upload_planes_mesh(bn_gpu *g, const bn_world *w)
{
    const bn_mapmesh *m = &g->mesh;
    pvert *v = (pvert *)malloc((size_t)(w->numwalls ? w->numwalls : 1) * 2 * sizeof(pvert));
    uint32_t *ix = (uint32_t *)malloc((size_t)(m->ntri_total ? m->ntri_total : 1) * 6 * sizeof(uint32_t));
    if (!v || !ix) { free(v); free(ix); return -1; }
    for (int32_t s = 0; s < w->numsectors; ++s) {
        const bn_sector *sec = &w->sectors[s];
        for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i)
            for (int fl = 0; fl < 2; ++fl) {
                pvert *p = &v[2 * i + fl];
                p->x = (float)w->walls[i].x;
                p->y = (float)w->walls[i].y;
                p->plane = 2 * s + fl;
            }
    }
    if (g->sec_cap < (size_t)w->numsectors + 1) {
        const size_t c = grow_size(g->sec_cap, (size_t)w->numsectors + 1);
        int32_t *a = (int32_t *)realloc(g->sec_idx0, c * sizeof(int32_t)), *b = a ? (int32_t *)realloc(g->sec_nidx, c * sizeof(int32_t)) : NULL;
        if (a) g->sec_idx0 = a;
        if (b) g->sec_nidx = b;
        if (!a || !b) { free(v); free(ix); return -1; }
        g->sec_cap = c;
    }
    int32_t n = 0;
    for (int32_t s = 0; s < w->numsectors; ++s) {
        g->sec_idx0[s] = n;
        g->sec_nidx[s] = 6 * m->sec_ntri[s];
        const int32_t *t = m->tri + 3 * (size_t)m->sec_tri0[s];
        for (int32_t k = 0; k < 3 * m->sec_ntri[s]; k += 3)
            for (int fl = 0; fl < 2; ++fl) {
                ix[n++] = (uint32_t)(2 * t[k] + fl);
                ix[n++] = (uint32_t)(2 * t[k + 1] + fl);
                ix[n++] = (uint32_t)(2 * t[k + 2] + fl);
            }
    }
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_p);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)w->numwalls * 2 * sizeof(pvert)), v, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_p);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)n * sizeof(uint32_t)), ix, GL_DYNAMIC_DRAW);
    g->np_idx = n;
    free(v);
    free(ix);
    return 0;
}

/* Части стен: 4 вершины (0 — начало верх, 1 — конец верх, 2 — начало низ, 3 — конец низ). */
static int upload_walls_mesh(bn_gpu *g, const bn_world *w)
{
    const int32_t np = g->nparts;
    wvert *v = (wvert *)malloc((size_t)(np ? np : 1) * 4 * sizeof(wvert));
    uint32_t *ix = (uint32_t *)malloc((size_t)(np ? np : 1) * 6 * sizeof(uint32_t));
    if (!v || !ix) { free(v); free(ix); return -1; }
    for (int32_t k = 0; k < np; ++k) {
        const bn_wall *a = &w->walls[g->parts[k].wall], *b = &w->walls[a->point2];
        for (int c = 0; c < 4; ++c) {
            wvert *p = &v[4 * k + c];
            const bn_wall *own = (c & 1) ? b : a, *oth = (c & 1) ? a : b;
            p->x = (float)own->x; p->y = (float)own->y;
            p->ox = (float)oth->x; p->oy = (float)oth->y;
            p->part = k;
            p->corner = c;
        }
        uint32_t *q = ix + 6 * k, b0 = (uint32_t)(4 * k);
        q[0] = b0; q[1] = b0 + 1; q[2] = b0 + 2;
        q[3] = b0 + 2; q[4] = b0 + 1; q[5] = b0 + 3;
    }
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_w);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)np * 4 * sizeof(wvert)), v, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_w);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)np * 6 * sizeof(uint32_t)), ix, GL_DYNAMIC_DRAW);
    g->nw_idx = 6 * np;
    free(v);
    free(ix);
    return 0;
}

/* Части стен этого кадра; изменились (редактор, другая карта) — перезалить. */
static int update_parts(bn_gpu *g, const bn_world *w, int force)
{
    if (grow_parts(&g->parts, &g->parts_cap, (size_t)w->numwalls * 3 + 1)) return -1;
    if (grow_i32(&g->wall_part0, &g->wall_part0_cap, (size_t)w->numwalls + 1)) return -1;
    g->nparts = 0;
    uint64_t h = bn_hash_u64(BN_HASH_INIT, (uint64_t)(uint32_t)w->numwalls);
    for (int32_t i = 0; i < w->numwalls; ++i) {
        const int32_t n = bn_wall_parts(w, i, g->parts + g->nparts);
        g->wall_part0[i] = n > 0 ? g->nparts : -1;
        for (int32_t k = 0; k < n; ++k) {
            const bn_wall_part *p = &g->parts[g->nparts + k];
            h = bn_hash_u64(h, ((uint64_t)(uint32_t)p->wall << 8) ^ ((uint64_t)p->kind << 1) ^ p->sky);
            h = bn_hash_u64(h, ((uint64_t)(uint32_t)p->top << 32) ^ (uint32_t)p->bot);
        }
        g->nparts += n;
    }
    if (force || h != g->parts_hash) {
        g->parts_hash = h;
        return upload_walls_mesh(g, w);
    }
    return 0;
}

/* ---- таблицы ---- */

static int32_t vis_factor(uint8_t visibility)
{
    int32_t v = visibility;
    if (v >= 240) v -= 256;
    return v + 16;
}

/* Залить таблицу: новый размер — целиком, иначе только строки, которые отличаются от копии. */
static int upload_table(table *t, const float *data, int32_t texels)
{
    const int32_t rows = texels > 0 ? (texels + TEXW - 1) / TEXW : 1;
    const size_t row_f = (size_t)TEXW * 4;
    glBindTexture(GL_TEXTURE_2D, t->tex);
    if (rows > t->rows) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, TEXW, rows, 0, GL_RGBA, GL_FLOAT, data);
        t->rows = rows;
        if (grow_f(&t->shadow, &t->shadow_cap, (size_t)rows * row_f)) return -1;
        memcpy(t->shadow, data, (size_t)rows * row_f * sizeof(float));
        return 0;
    }
    int32_t y = 0;
    while (y < rows) {
        if (!memcmp(t->shadow + (size_t)y * row_f, data + (size_t)y * row_f, row_f * sizeof(float))) { ++y; continue; }
        int32_t e = y + 1;
        while (e < rows && memcmp(t->shadow + (size_t)e * row_f, data + (size_t)e * row_f, row_f * sizeof(float))) ++e;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, TEXW, e - y, GL_RGBA, GL_FLOAT, data + (size_t)y * row_f);
        memcpy(t->shadow + (size_t)y * row_f, data + (size_t)y * row_f, (size_t)(e - y) * row_f * sizeof(float));
        y = e;
    }
    return 0;
}

static int32_t pic_index(const bn_gpu *g, int32_t picnum) { return (int32_t)((uint32_t)picnum % (uint32_t)g->ts->count); }
static int32_t pal_index(const bn_gpu *g, int32_t pal) { return (int32_t)((uint32_t)pal % (uint32_t)(g->pd->nremaps > 0 ? g->pd->nremaps : 1)); }

static float *table_buf(float **buf, size_t *cap, int32_t texels)
{
    const size_t need = (size_t)((texels + TEXW - 1) / TEXW + 1) * TEXW * 4;
    if (grow_f(buf, cap, need)) return NULL;
    memset(*buf, 0, need * sizeof(float));
    return *buf;
}

static int fill_planes(bn_gpu *g, const bn_world *w)
{
    const int32_t texels = 2 * w->numsectors * PLANE_TEXELS;
    if (!table_buf(&g->pbuf, &g->pbuf_cap, texels)) return -1;
    for (int32_t s = 0; s < w->numsectors; ++s) {
        const bn_sector *sec = &w->sectors[s];
        const bn_wall *w0 = &w->walls[sec->wallptr], *w1 = &w->walls[w0->point2];
        const int64_t dx = (int64_t)w1->x - w0->x, dy = (int64_t)w1->y - w0->y;
        const float len = (float)bn_isqrt64((uint64_t)(dx * dx + dy * dy));
        for (int fl = 0; fl < 2; ++fl) {
            const bn_plane *pl = fl ? &sec->floor : &sec->ceiling;
            bn_plane_eq e;
            bn_plane_eq_of(w, s, fl, &e);
            float *t = g->pbuf + (size_t)(2 * s + fl) * PLANE_TEXELS * 4;
            t[0] = (float)e.a_q16 / 65536.0f; t[1] = (float)e.b_q16 / 65536.0f; t[2] = (float)e.z0;
            t[4] = (float)e.x0; t[5] = (float)e.y0;
            t[8] = (float)pic_index(g, pl->picnum); t[9] = (float)pl->shade; t[10] = (float)pal_index(g, pl->pal); t[11] = (float)pl->stat;
            t[12] = (float)pl->xpan; t[13] = (float)pl->ypan; t[14] = (float)vis_factor(sec->visibility);
            t[15] = pl->portal >= 0 && pl->portal < w->numportals ? 1.0f : 0.0f;   /* окно TROR — M9.4 */
            if (len > 0.0f) { t[16] = (float)dx / len; t[17] = (float)dy / len; }
            t[18] = 1.0f;
            {   /* M9.5: цвет тумана сектора — по перекраске пола (texel 5) */
                const int32_t fp = pal_index(g, sec->floor.pal);
                t[20] = g->fog[fp][0]; t[21] = g->fog[fp][1]; t[22] = g->fog[fp][2];
            }
            if ((pl->stat & BN_PLANE_SLOPED) && pl->heinum != 0) {
                const int64_t hn = pl->heinum;
                t[18] = (float)bn_isqrt64((uint64_t)(4096 * 4096 + hn * hn)) / 4096.0f;
            }
        }
    }
    return upload_table(&g->t_planes, g->pbuf, texels);
}

static int fill_parts(bn_gpu *g, const bn_world *w)
{
    const int32_t texels = g->nparts * PART_TEXELS;
    if (!table_buf(&g->wbuf, &g->wbuf_cap, texels)) return -1;
    for (int32_t k = 0; k < g->nparts; ++k) {
        const bn_wall_part *p = &g->parts[k];
        const bn_wall *wl = &w->walls[p->wall];
        const bn_sector *sec = &w->sectors[p->sector];
        const int32_t ns = wl->nextsector;
        const bn_sector *nsec = ns >= 0 && ns < w->numsectors ? &w->sectors[ns] : NULL;
        const int align = (wl->cstat & BN_WALL_ALIGN_BOTTOM) != 0;
        /* как draw_wall и draw_maskwall в SW8: источник свойств, тайл и высота привязки */
        const bn_wall *src = wl;
        int32_t zalign;
        if (p->kind == BN_WP_LOWER) {
            if ((wl->cstat & BN_WALL_BOTTOM_SWAP) && wl->nextwall >= 0) src = &w->walls[wl->nextwall];
            zalign = (src->cstat & BN_WALL_ALIGN_BOTTOM) ? sec->ceiling.z : nsec->floor.z;
        } else if (p->kind == BN_WP_MASK) {
            zalign = align ? bn_min32(sec->floor.z, nsec->floor.z) : bn_max32(sec->ceiling.z, nsec->ceiling.z);
        } else if (nsec) {
            zalign = align ? sec->ceiling.z : nsec->ceiling.z;
        } else {
            zalign = align ? sec->floor.z : sec->ceiling.z;
        }
        float *t = g->wbuf + (size_t)k * PART_TEXELS * 4;
        t[0] = (float)p->top; t[1] = (float)p->bot; t[2] = (float)p->sector; t[3] = (float)p->kind;
        t[4] = (float)pic_index(g, p->picnum); t[5] = (float)src->shade; t[6] = (float)pal_index(g, src->pal); t[7] = (float)src->cstat;
        t[8] = (float)wl->xrepeat; t[9] = (float)src->yrepeat; t[10] = (float)src->xpan; t[11] = (float)src->ypan;
        t[12] = (float)zalign; t[13] = (float)vis_factor(sec->visibility);
        t[14] = p->sky ? 1.0f : 0.0f;
        t[15] = (float)(p->kind == BN_WP_LOWER ? 2 * p->sector + 1 : 2 * p->sector);
        const bn_wall *b = &w->walls[wl->point2];                /* концы стены — для правила спрайтов SW8 */
        t[16] = (float)wl->x; t[17] = (float)wl->y; t[18] = (float)b->x; t[19] = (float)b->y;
    }
    return upload_table(&g->t_parts, g->wbuf, texels);
}

/* ---- спрайты (как sw8_masks.c) ---- */

typedef struct {
    float cx, cy, cz;            /* камера */
    float co, si;                /* cos, sin угла взгляда */
} camf;

static void sprite_z(const bn_sprite *sp, const bn_tile *t, int64_t *zt, int64_t *zb)
{
    const int64_t th = (int64_t)1 << t->hlog;
    int64_t z = sp->z - ((int64_t)(t->yoff + sp->yoffset) * sp->yrepeat * 4);
    if (sp->cstat & BN_SPR_CENTER) z += (th * sp->yrepeat) << 1;
    *zb = z;
    *zt = z - ((th * sp->yrepeat) << 2);
}

/* M9.6 (ADR-0014): сетки моделей набора вокселей — заново, если набор сменился или изменился. */
static int ensure_vox(bn_gpu *g)
{
    const bn_voxset *vs = g->ts->vox;
    if (!vs) { g->vox_ready = 0; g->vox_set = NULL; return 0; }
    if (g->vox_ready && g->vox_set == vs && g->vox_gen == vs->gen) return 0;
    bn_voxmesh mesh;
    memset(&mesh, 0, sizeof mesh);
    svert *vb = NULL;
    uint32_t *ib = NULL;
    size_t nv = 0, ni = 0, vcap = 0, icap = 0;
    int rc = 0;
    for (int32_t k = 0; k < vs->count && k < BN_VOX_MAXMODELS && !rc; ++k) {
        g->vox_first[k] = (int32_t)ni;
        g->vox_count[k] = 0;
        g->vox_lt[k][0] = -1.0f;
        if (bn_voxmesh_build(&mesh, &vs->models[k])) { rc = -1; break; }
        if (grow_sv(&vb, &vcap, nv + (size_t)mesh.n * 4) || grow_u32(&ib, &icap, ni + (size_t)mesh.n * 6)) { rc = -1; break; }
        for (int32_t i = 0; i < mesh.n; ++i) {
            const bn_vox_quad *q = &mesh.q[i];
            int32_t a, sg, u, v;
            bn_vox_face_axes(q->face, &a, &sg, &u, &v);
            const int32_t packed = (int32_t)q->color | ((int32_t)q->face << 8) | ((int32_t)q->ao << 11);
            for (int32_t c = 0; c < 4; ++c) {
                float p[3];
                p[a] = (float)q->n;
                p[u] = (float)((c & 1) ? q->u1 : q->u0);
                p[v] = (float)((c & 2) ? q->v1 : q->v0);
                svert *o = &vb[nv + (size_t)c];
                o->x = p[0]; o->y = p[1]; o->z = p[2];
                o->u = (float)(c & 1); o->v = (float)((c >> 1) & 1);
                o->id = packed;
            }
            const uint32_t b0 = (uint32_t)nv;
            uint32_t *t = ib + ni;
            t[0] = b0; t[1] = b0 + 1; t[2] = b0 + 2; t[3] = b0 + 2; t[4] = b0 + 1; t[5] = b0 + 3;
            nv += 4;
            ni += 6;
        }
        g->vox_count[k] = (int32_t)ni - g->vox_first[k];
    }
    if (!rc) {
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, g->vbo_v);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((nv ? nv : 1) * sizeof(svert)), vb, GL_STATIC_DRAW);
        glBindVertexArray(g->vao_v);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_v);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((ni ? ni : 1) * sizeof(uint32_t)), ib, GL_STATIC_DRAW);
        glBindVertexArray(0);
        g->vox_set = vs;
        g->vox_gen = vs->gen;
        g->vox_ready = 1;
    }
    bn_voxmesh_free(&mesh);
    free(vb);
    free(ib);
    return rc;
}

static svert *quad(bn_gpu *g, int32_t id)
{
    const size_t n = (size_t)id * 4;
    if (grow_sv(&g->sv, &g->sv_cap, n + 4)) return NULL;
    svert *q = g->sv + n;
    for (int k = 0; k < 4; ++k) q[k].id = id;
    return q;
}

static void sv_set(svert *v, float x, float y, float z, float u, float tv)
{
    v->x = x; v->y = y; v->z = z; v->u = u; v->v = tv;
}

/* Спрайт → квадрат (4 вершины: верх-лево, верх-право, низ-лево, низ-право) и строка таблицы.
 * 0 — не рисуется. *f — глубина центра (порядок полупрозрачных). */
static int build_sprite(bn_gpu *g, const bn_world *w, const bn_camera *cam, const camf *c, int32_t j, int32_t id,
                        float *depth)
{
    const bn_sprite *sp = &w->sprites[j];
    const bn_sector *sec = &w->sectors[sp->sectnum];
    int32_t type = sp->cstat & BN_SPR_TYPE_MASK;
    int32_t pic = sp->picnum;
    const int32_t vmi = type == BN_SPR_TYPE_VOXEL && g->vox_ready ? bn_voxset_index(g->ts->vox, sp->picnum) : -1;
    if (type == BN_SPR_TYPE_VOXEL && (vmi < 0 || g->vox_count[vmi] <= 0)) type = BN_SPR_TYPE_FACE;   /* без модели — «лицо» */
    const bn_tile *t = bn_tileset_get(g->ts, pic);
    int flipx = (sp->cstat & BN_SPR_XFLIP) != 0;
    const int flipy = (sp->cstat & BN_SPR_YFLIP) != 0;
    const float dx = (float)sp->x - c->cx, dy = (float)sp->y - c->cy;
    const float f = dx * c->co + dy * c->si, r = dy * c->co - dx * c->si;
    *depth = f;
    float *row = g->sbuf + (size_t)id * SPRITE_TEXELS * 4;
    if (type == BN_SPR_TYPE_VOXEL) {
        /* M9.6 (ADR-0014): привязка модели — шейдер ставит вершины модели в мир (world.vert, режим 3) */
        const bn_voxmodel *m = &g->ts->vox->models[vmi];
        svert *q = quad(g, id);                              /* квадрат не рисуется: место в порядке видов */
        if (!q) return 0;
        for (int k = 0; k < 4; ++k) sv_set(&q[k], (float)sp->x, (float)sp->y, (float)sp->z, 0.0f, 0.0f);
        float zb = (float)sp->z;
        if (sp->cstat & BN_SPR_CENTER) zb += (float)m->sz * (float)sp->yrepeat * 2.0f;
        row[8] = (sec->ceiling.stat & BN_PLANE_PARALLAX) ? -1.0e9f : (float)bn_plane_z_at(w, sp->sectnum, &sec->ceiling, sp->x, sp->y);
        row[9] = (sec->floor.stat & BN_PLANE_PARALLAX) ? 1.0e9f : (float)bn_plane_z_at(w, sp->sectnum, &sec->floor, sp->x, sp->y);
        row[16] = zb;
        row[17] = (float)sp->xrepeat / 4.0f;
        row[18] = (float)sp->yrepeat * 4.0f;
        row[19] = (float)vmi;
        row[20] = (float)bn_cos_lerp(sp->ang) / 1073741824.0f;
        row[21] = (float)bn_sin_lerp(sp->ang) / 1073741824.0f;
        row[22] = (float)m->pivx_q8 / 256.0f;
        row[23] = (float)m->pivy_q8 / 256.0f;
    } else if (type == BN_SPR_TYPE_FACE) {
        if (t->flags & (BN_TILE_ROT5 | BN_TILE_ROT8)) {
            /* кадр по углу «спрайт → камера» относительно направления спрайта: 0 — анфас */
            const bn_angle view = bn_atan2((int64_t)cam->y - sp->y, (int64_t)cam->x - sp->x);
            int fl = 0;
            const int32_t k = (t->flags & BN_TILE_ROT8) ? bn_tile_rot_frame8(view, sp->ang) : bn_tile_rot_frame(view, sp->ang, &fl);
            flipx ^= fl;
            pic = sp->picnum + k;
            t = bn_tileset_get(g->ts, pic);
        }
        if (f < 1.0f) return 0;                              /* ближе 1 единицы — не рисуется */
        const float tw = (float)(1 << t->wlog), th = (float)(1 << t->hlog);
        const float width = tw * (float)sp->xrepeat / 4.0f;
        int32_t xoff = t->xoff + sp->xoffset;
        if (flipx) xoff = -xoff;
        const float left = r - width / 2.0f + (float)xoff * (float)sp->xrepeat / 4.0f, right = left + width;
        int64_t zt, zb;
        sprite_z(sp, t, &zt, &zb);
        svert *q = quad(g, id);
        if (!q) return 0;
        /* точки на глубине f: камера + f·вперёд + r·вправо (вправо = (−sin, cos)) */
        const float bx = c->cx + f * c->co, by = c->cy + f * c->si;
        const float lx = bx - left * c->si, ly = by + left * c->co, rx = bx - right * c->si, ry = by + right * c->co;
        const float ul = flipx ? tw : 0.0f, ur = flipx ? 0.0f : tw, vt = flipy ? th : 0.0f, vb = flipy ? 0.0f : th;
        sv_set(&q[0], lx, ly, (float)zt, ul, vt);
        sv_set(&q[1], rx, ry, (float)zt, ur, vt);
        sv_set(&q[2], lx, ly, (float)zb, ul, vb);
        sv_set(&q[3], rx, ry, (float)zb, ur, vb);
        row[8] = (sec->ceiling.stat & BN_PLANE_PARALLAX) ? -1.0e9f : (float)bn_plane_z_at(w, sp->sectnum, &sec->ceiling, sp->x, sp->y);
        row[9] = (sec->floor.stat & BN_PLANE_PARALLAX) ? 1.0e9f : (float)bn_plane_z_at(w, sp->sectnum, &sec->floor, sp->x, sp->y);
        row[10] = (float)sp->x; row[11] = (float)sp->y;
        row[6] = f;
    } else if (type == BN_SPR_TYPE_WALL) {
        const float tw = (float)(1 << t->wlog), th = (float)(1 << t->hlog);
        const float ca = (float)bn_cos_lerp(sp->ang) / 1073741824.0f, sa = (float)bn_sin_lerp(sp->ang) / 1073741824.0f;
        int32_t xoff = t->xoff + sp->xoffset;
        if (flipx) xoff = -xoff;
        const float k = tw / 2.0f + (float)xoff, rep = (float)sp->xrepeat / 4.0f;
        /* отрезок вдоль (sin a, −cos a), лицо смотрит в сторону ang; длина tw·xrepeat/4 */
        const float p1x = (float)sp->x - sa * rep * k, p1y = (float)sp->y + ca * rep * k;
        const float p2x = p1x + sa * rep * tw, p2y = p1y - ca * rep * tw;
        const float facing = (c->cx - (float)sp->x) * ca + (c->cy - (float)sp->y) * sa;
        if (facing == 0.0f) return 0;
        if (facing < 0.0f && (sp->cstat & BN_SPR_ONESIDED)) return 0;
        int64_t zt, zb;
        sprite_z(sp, t, &zt, &zb);
        svert *q = quad(g, id);
        if (!q) return 0;
        const float u1 = flipx ? tw : 0.0f, u2 = flipx ? 0.0f : tw, vt = flipy ? th : 0.0f, vb = flipy ? 0.0f : th;
        sv_set(&q[0], p1x, p1y, (float)zt, u1, vt);
        sv_set(&q[1], p2x, p2y, (float)zt, u2, vt);
        sv_set(&q[2], p1x, p1y, (float)zb, u1, vb);
        sv_set(&q[3], p2x, p2y, (float)zb, u2, vb);
    } else if (type == BN_SPR_TYPE_FLOOR) {
        const float tw = (float)(1 << t->wlog), th = (float)(1 << t->hlog);
        const float dz = (float)sp->z - c->cz;
        if (dz == 0.0f) return 0;
        if ((sp->cstat & BN_SPR_ONESIDED) && dz < 0.0f) return 0;     /* односторонний — только сверху */
        const float ca = (float)bn_cos_lerp(sp->ang) / 1073741824.0f, sa = (float)bn_sin_lerp(sp->ang) / 1073741824.0f;
        const float hw = tw * (float)sp->xrepeat / 8.0f, hh = th * (float)sp->yrepeat / 8.0f;
        /* оси тайла: U (вправо по картинке) = (−sin a, cos a), V (вниз) = (−cos a, −sin a) */
        const float ux = -sa * hw, uy = ca * hw, vx = -ca * hh, vy = -sa * hh;
        svert *q = quad(g, id);
        if (!q) return 0;
        const float su[4] = { -1, 1, -1, 1 }, svv[4] = { -1, -1, 1, 1 };
        for (int i = 0; i < 4; ++i) {
            float u = su[i] < 0 ? 0.0f : tw, v = svv[i] < 0 ? 0.0f : th;
            if (flipx) u = tw - u;
            if (flipy) v = th - v;
            sv_set(&q[i], (float)sp->x + su[i] * ux + svv[i] * vx, (float)sp->y + su[i] * uy + svv[i] * vy, (float)sp->z, u, v);
        }
    } else {
        return 0;
    }
    row[0] = (float)pic_index(g, pic); row[1] = (float)sp->shade; row[2] = (float)pal_index(g, sp->pal);
    row[3] = (float)vis_factor(sec->visibility);
    row[4] = (float)(type >> 4);
    row[5] = !(sp->cstat & BN_SPR_TRANS) ? 0.0f : ((sp->cstat & BN_SPR_TRANS_REV) ? 2.0f : 1.0f);
    row[6] = f;                                              /* глубина центра — правило SW8 */
    row[7] = (float)sp->sectnum;
    row[10] = (float)sp->x; row[11] = (float)sp->y;
    return type == BN_SPR_TYPE_VOXEL ? 2 : 1;
}

static int cmp_titem(const void *pa, const void *pb)
{
    const titem *a = (const titem *)pa, *b = (const titem *)pb;
    if (a->f != b->f) return a->f > b->f ? -1 : 1;          /* дальние первыми */
    if (a->kind != b->kind) return a->kind - b->kind;
    return (a->index > b->index) - (a->index < b->index);
}

/* Группы по порядку; лица и полупрозрачные — сзади вперёд, при равной глубине — по номеру
 * (как cmp_vspr в SW8): порядок полный, одинаков везде. */
static int cmp_sref(const void *pa, const void *pb)
{
    const sref *a = (const sref *)pa, *b = (const sref *)pb;
    if (a->grp != b->grp) return a->grp - b->grp;
    if (a->grp > 0 && a->f != b->f) return a->f > b->f ? -1 : 1;
    return (a->j > b->j) - (a->j < b->j);
}

/* Решётка стены (часть BN_WP_MASK) или −1. */
static int32_t mask_part(const bn_gpu *g, int32_t wall)
{
    if (wall < 0 || (size_t)wall >= g->wall_part0_cap) return -1;
    for (int32_t k = g->wall_part0[wall]; k >= 0 && k < g->nparts && g->parts[k].wall == wall; ++k)
        if (g->parts[k].kind == BN_WP_MASK) return k;
    return -1;
}

/* Спрайты и решётки всех видов кадра (списки — от SW8, ADR-0011). Квадраты спрайтов подряд по
 * видам: у вида сначала непрозрачные, потом полупрозрачные (их порядок — в g->ti вместе с
 * полупрозрачными решётками вида); непрозрачные решётки вида — в g->omask. */
static int build_sprites(bn_gpu *g, const bn_world *w, int32_t W, int32_t H, int32_t *nq)
{
    const bn_sw8_visibility *vs = g->vis;
    if (grow_gv(&g->gv, &g->gv_cap, (size_t)vs->nviews + 1)) return -1;
    if (!table_buf(&g->sbuf, &g->sbuf_cap, (vs->nsprites + 1) * SPRITE_TEXELS)) return -1;
    if (grow_ti(&g->ti, &g->ti_cap, (size_t)vs->nsprites + (size_t)vs->nmasks + 1)) return -1;
    if (grow_i32(&g->omask, &g->omask_cap, (size_t)vs->nmasks + 1)) return -1;
    if (grow_sr(&g->sr, &g->sr_cap, (size_t)vs->nsprites + 1)) return -1;
    if (grow_oi(&g->oi, &g->oi_cap, (size_t)vs->nsprites + 1)) return -1;
    int32_t id = 0, t = 0, om = 0, oi = 0;
    for (int32_t v = 0; v < vs->nviews; ++v) {
        const bn_sw8_viewinfo *vi = &vs->views[v];
        gview *gw = &g->gv[v];
        bn_view view;
        bn_view_setup(&view, &vi->cam, W, H);
        camf c = { (float)vi->cam.x, (float)vi->cam.y, (float)vi->cam.z, (float)view.cos_q30 / 1073741824.0f,
                   (float)view.sin_q30 / 1073741824.0f };
        int32_t cnt = 0;
        for (int32_t k = vi->spr0; k < vi->spr0 + vi->nspr; ++k) {
            const int32_t j = vs->sprites[k];
            if (!bn_sprite_is_used(w, j)) continue;
            const bn_sprite *sp = &w->sprites[j];
            if ((sp->cstat & BN_SPR_INVISIBLE) || sp->xrepeat == 0 || sp->yrepeat == 0) continue;
            if (sp->sectnum < 0 || sp->sectnum >= w->numsectors) continue;
            sref *r = &g->sr[cnt++];
            r->j = j;
            r->f = ((float)sp->x - c.cx) * c.co + ((float)sp->y - c.cy) * c.si;
            r->grp = (sp->cstat & BN_SPR_TRANS) ? 2 : 1;
        }
        qsort(g->sr, (size_t)cnt, sizeof(sref), cmp_sref);
        gw->q0 = id;
        gw->nq = 0;
        gw->oi0 = oi;
        gw->ti0 = t;
        for (int32_t k = 0; k < cnt; ++k) {
            float f = 0.0f;
            const int rc = build_sprite(g, w, &vi->cam, &c, g->sr[k].j, id, &f);
            if (!rc) continue;
            if (g->sr[k].grp < 2) {
                gw->nq++;
                /* непрозрачные по порядку: квадраты подряд — одним вызовом, модель — своими */
                if (rc == 2) { g->oi[oi].kind = 1; g->oi[oi].first = id; g->oi[oi].count = 1; ++oi; }
                else if (oi > gw->oi0 && g->oi[oi - 1].kind == 0 && g->oi[oi - 1].first + g->oi[oi - 1].count == id) g->oi[oi - 1].count++;
                else { g->oi[oi].kind = 0; g->oi[oi].first = id; g->oi[oi].count = 1; ++oi; }
            } else { g->ti[t].f = f; g->ti[t].kind = rc == 2 ? 2 : 0; g->ti[t].index = id; ++t; }
            ++id;
        }
        gw->noi = oi - gw->oi0;
        /* решётки вида: полупрозрачные — по одной (глубина — середина стены), остальные — сразу */
        gw->om0 = om;
        for (int32_t k = vi->mask0; k < vi->mask0 + vi->nmask; ++k) {
            const int32_t part = mask_part(g, vs->masks[k]);
            if (part < 0) continue;
            const bn_wall *a = &w->walls[g->parts[part].wall], *b = &w->walls[a->point2];
            if (!(a->cstat & BN_WALL_TRANS)) { g->omask[om++] = part; continue; }
            const float mx = ((float)a->x + (float)b->x) / 2.0f - c.cx, my = ((float)a->y + (float)b->y) / 2.0f - c.cy;
            g->ti[t].f = mx * c.co + my * c.si;
            g->ti[t].kind = 1;
            g->ti[t].index = part;
            ++t;
        }
        gw->nom = om - gw->om0;
        gw->nti = t - gw->ti0;
        qsort(g->ti + gw->ti0, (size_t)gw->nti, sizeof(titem), cmp_titem);
    }
    *nq = id;
    if (grow_sv(&g->sv, &g->sv_cap, (size_t)id * 4 + 4)) return -1;
    if (grow_u32(&g->six, &g->six_cap, (size_t)id * 6 + 6)) return -1;
    for (int32_t k = 0; k < id; ++k) {
        uint32_t *q = g->six + 6 * k, b0 = (uint32_t)(4 * k);
        q[0] = b0; q[1] = b0 + 1; q[2] = b0 + 2;
        q[3] = b0 + 2; q[4] = b0 + 1; q[5] = b0 + 3;
    }
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_s);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)(id ? id : 1) * 4 * sizeof(svert)), g->sv, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->ibo_s);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)(id ? id : 1) * 6 * sizeof(uint32_t)), g->six, GL_DYNAMIC_DRAW);
    return upload_table(&g->t_sprites, g->sbuf, (id + 1) * SPRITE_TEXELS);
}

/* ---- свет (M9.5, ADR-0013) ---- */

#define MAX_LIGHTS        256
#define LIGHT_TEXELS      3
#define SHADOW_FACE       256       /* грань куба теней, пиксели */
#define SHADOW_SLOTS      4         /* источников с тенью: блоки 3×2 граней, атлас — 2×2 блока */
#define LIGHT_SECTORS     64        /* секторов на источник (обход по проёмам) */
#define SECTOR_LIGHTS     16        /* источников на сектор */

/* Fullbright-пиксели тайла (240–254): сколько и их средний цвет (линейный). */
static const float *tile_light(bn_gpu *g, int32_t pic)
{
    const int32_t n = g->ts->count;
    if (g->tile_fb_dirty || !g->tile_fb) {
        if (grow_f(&g->tile_fb, &g->tile_fb_cap, (size_t)n * 8 + 8)) return NULL;
        for (int32_t i = 0; i < n; ++i) g->tile_fb[8 * i] = -1.0f;
        g->tile_fb_dirty = 0;
    }
    float *e = g->tile_fb + 8 * (size_t)pic;
    if (e[0] >= 0.0f) return e;
    const bn_tile *t = &g->ts->tiles[pic];
    double r = 0.0, gg = 0.0, b = 0.0, row = 0.0;
    int32_t cnt = 0;
    if (t->data) {
        const size_t np = (size_t)1 << (t->wlog + t->hlog);
        const size_t vmask = ((size_t)1 << t->hlog) - 1;
        for (size_t k = 0; k < np; ++k) {
            const uint8_t c = t->data[k];
            if (c < BN_PAL_FULLBRIGHT || c == BN_PAL_TRANSPARENT) continue;
            row += (double)(k & vmask) + 0.5;
            r += (double)srgb_lin(g->pd->pal.rgb[c][0]);
            gg += (double)srgb_lin(g->pd->pal.rgb[c][1]);
            b += (double)srgb_lin(g->pd->pal.rgb[c][2]);
            cnt++;
        }
    }
    e[0] = (float)cnt;
    e[1] = cnt ? (float)(r / cnt) : 0.0f; e[2] = cnt ? (float)(gg / cnt) : 0.0f; e[3] = cnt ? (float)(b / cnt) : 0.0f;
    e[4] = cnt ? (float)(row / cnt / (double)((size_t)1 << t->hlog)) : 0.5f;
    return e;
}

/* M9.6: свет модели вокселей (ADR-0013 для вокселей): открытые грани fullbright-вокселей — их число
 * (половина: видна примерно половина), средний цвет, средняя высота (доля от верха). */
static const float *vox_light(bn_gpu *g, int32_t mi)
{
    float *e = g->vox_lt[mi];
    if (e[0] >= 0.0f) return e;
    const bn_voxmodel *m = &g->ts->vox->models[mi];
    double r = 0.0, gg = 0.0, b = 0.0, row = 0.0;
    int32_t cnt = 0;
    for (int32_t x = 0; x < m->sx; ++x)
        for (int32_t y = 0; y < m->sy; ++y)
            for (int32_t z = 0; z < m->sz; ++z) {
                const uint8_t c = bn_vox_get(m, x, y, z);
                if (c < BN_PAL_FULLBRIGHT || c == BN_VOX_EMPTY) continue;
                int32_t open = 0;
                for (int32_t f = 0; f < 6; ++f) open += bn_vox_face_open(m, x, y, z, f);
                if (!open) continue;
                r += (double)srgb_lin(g->pd->pal.rgb[c][0]) * open;
                gg += (double)srgb_lin(g->pd->pal.rgb[c][1]) * open;
                b += (double)srgb_lin(g->pd->pal.rgb[c][2]) * open;
                row += ((double)(m->sz - 1 - z) + 0.5) * open;
                cnt += open;
            }
    e[0] = (float)cnt / 2.0f;
    e[1] = cnt ? (float)(r / cnt) : 0.0f; e[2] = cnt ? (float)(gg / cnt) : 0.0f; e[3] = cnt ? (float)(b / cnt) : 0.0f;
    e[4] = cnt ? (float)(row / cnt / (double)m->sz) : 0.5f;
    return e;
}

/* Свет спрайта: модели вокселей (тип 3 с моделью) или тайла. */
static const float *sprite_light(bn_gpu *g, const bn_sprite *sp)
{
    if ((sp->cstat & BN_SPR_TYPE_MASK) == BN_SPR_TYPE_VOXEL && g->vox_ready) {
        const int32_t mi = bn_voxset_index(g->ts->vox, sp->picnum);
        if (mi >= 0) return vox_light(g, mi);
    }
    return tile_light(g, pic_index(g, sp->picnum));
}

typedef struct { float d; int32_t j; } lref;

static int cmp_lref(const void *pa, const void *pb)
{
    const lref *a = (const lref *)pa, *b = (const lref *)pb;
    if (a->d != b->d) return a->d < b->d ? -1 : 1;
    return (a->j > b->j) - (a->j < b->j);
}

/* Источники кадра и списки по секторам: источник попадает в сектор, если до него можно дойти
 * от сектора источника через проёмы (двусторонние стены), пока сектор ближе радиуса. */
static int build_lights(bn_gpu *g, const bn_world *w, const bn_camera *cam)
{
    const int32_t ns = w->numsectors;
    static lref refs[BN_MAXSPRITES];
    int32_t nref = 0;
    for (int32_t j = 0; j < BN_MAXSPRITES && g->lights_on; ++j) {
        if (!bn_sprite_is_used(w, j)) continue;
        const bn_sprite *sp = &w->sprites[j];
        if ((sp->cstat & BN_SPR_INVISIBLE) || sp->xrepeat == 0 || sp->yrepeat == 0) continue;
        if (sp->sectnum < 0 || sp->sectnum >= ns) continue;
        const float *e = sprite_light(g, sp);
        if (!e || e[0] < 1.0f) continue;
        const float dx = (float)sp->x - (float)cam->x, dy = (float)sp->y - (float)cam->y;
        refs[nref].d = dx * dx + dy * dy;
        refs[nref].j = j;
        nref++;
    }
    qsort(refs, (size_t)nref, sizeof refs[0], cmp_lref);
    if (nref > MAX_LIGHTS) nref = MAX_LIGHTS;
    g->nlights = nref;
    if (!table_buf(&g->lbuf, &g->lbuf_cap, (nref + 1) * LIGHT_TEXELS)) return -1;
    if (grow_i32(&g->lpair, &g->lpair_cap, (size_t)(nref + 1) * LIGHT_SECTORS * 2)) return -1;
    if (grow_i32(&g->lqueue, &g->lqueue_cap, (size_t)ns + 1) || grow_i32(&g->lseen, &g->lseen_cap, (size_t)ns + 1) ||
        grow_i32(&g->lcount, &g->lcount_cap, (size_t)ns + 1)) return -1;
    if (g->lseen_cap < (size_t)ns + 1) return -1;
    int32_t npair = 0;
    for (int32_t k = 0; k < nref; ++k) {
        const bn_sprite *sp = &w->sprites[refs[k].j];
        const int32_t pic = pic_index(g, sp->picnum);
        const bn_tile *t = bn_tileset_get(g->ts, pic);
        const float *e = sprite_light(g, sp);
        int64_t zt, zb;
        sprite_z(sp, t, &zt, &zb);
        if ((sp->cstat & BN_SPR_TYPE_MASK) == BN_SPR_TYPE_VOXEL && g->vox_ready && bn_voxset_index(g->ts->vox, sp->picnum) >= 0) {
            const bn_voxmodel *m = bn_voxset_model(g->ts->vox, sp->picnum);   /* модель: низ — z спрайта */
            zb = sp->z + ((sp->cstat & BN_SPR_CENTER) ? ((int64_t)m->sz * sp->yrepeat * 4) / 2 : 0);
            zt = zb - (int64_t)m->sz * sp->yrepeat * 4;
        }
        const int floor_spr = (sp->cstat & BN_SPR_TYPE_MASK) == BN_SPR_TYPE_FLOOR;
        /* источник — в «центре тяжести» светящихся пикселей по высоте (лампа фонаря, а не середина столба) */
        const float vf = (sp->cstat & BN_SPR_YFLIP) ? 1.0f - e[4] : e[4];
        const float z = floor_spr ? ((float)sp->z - 256.0f) : (float)zt + (float)(zb - zt) * vf;
        /* радиус — от числа светящихся пикселей и размера спрайта; цвет — их средний, ярче к 1 */
        float rad = 1024.0f * sqrtf(e[0] / 40.0f) * (float)sp->xrepeat / 64.0f;
        if (rad < 512.0f) rad = 512.0f;
        if (rad > 3072.0f) rad = 3072.0f;
        float m = e[1] > e[2] ? e[1] : e[2];
        if (e[3] > m) m = e[3];
        const float k_i = m > 0.0f ? 1.4f / m : 0.0f;
        float *row = g->lbuf + (size_t)k * LIGHT_TEXELS * 4;
        row[0] = (float)sp->x; row[1] = (float)sp->y; row[2] = z / 16.0f; row[3] = rad;
        row[4] = e[1] * k_i; row[5] = e[2] * k_i; row[6] = e[3] * k_i; row[7] = (float)sp->sectnum;
        row[8] = g->shadows_on && k < SHADOW_SLOTS ? (float)k : -1.0f;   /* ближайшие к камере — с тенью */
        /* обход по проёмам */
        g->lgen++;
        int32_t qh = 0, qt = 0, nsec = 0;
        g->lqueue[qt++] = sp->sectnum;
        g->lseen[sp->sectnum] = g->lgen;
        while (qh < qt && nsec < LIGHT_SECTORS) {
            const int32_t s = g->lqueue[qh++];
            g->lpair[2 * npair] = s; g->lpair[2 * npair + 1] = k; npair++; nsec++;
            const bn_sector *sec = &w->sectors[s];
            for (int32_t i = sec->wallptr; i < sec->wallptr + sec->wallnum; ++i) {
                const int32_t nx = w->walls[i].nextsector;
                if (nx < 0 || nx >= ns || g->lseen[nx] == g->lgen) continue;
                const bn_bbox *bb = &w->sect_bbox[nx];
                const float cx = (float)sp->x < (float)bb->x0 ? (float)bb->x0 : ((float)sp->x > (float)bb->x1 ? (float)bb->x1 : (float)sp->x);
                const float cy = (float)sp->y < (float)bb->y0 ? (float)bb->y0 : ((float)sp->y > (float)bb->y1 ? (float)bb->y1 : (float)sp->y);
                const float ddx = cx - (float)sp->x, ddy = cy - (float)sp->y;
                if (ddx * ddx + ddy * ddy >= rad * rad) continue;
                g->lseen[nx] = g->lgen;
                if (qt < ns) g->lqueue[qt++] = nx;
            }
        }
    }
    /* списки по секторам: источники в порядке близости к камере, не больше SECTOR_LIGHTS */
    memset(g->lcount, 0, (size_t)ns * sizeof(int32_t));
    for (int32_t i = 0; i < npair; ++i) if (g->lcount[g->lpair[2 * i]] < SECTOR_LIGHTS) g->lcount[g->lpair[2 * i]]++;
    if (!table_buf(&g->slbuf, &g->slbuf_cap, ns + 1)) return -1;
    int32_t off = 0;
    for (int32_t s = 0; s < ns; ++s) {
        g->slbuf[4 * (size_t)s] = (float)off;
        g->slbuf[4 * (size_t)s + 1] = 0.0f;
        off += g->lcount[s];
    }
    if (!table_buf(&g->libuf, &g->libuf_cap, off + 1)) return -1;
    for (int32_t i = 0; i < npair; ++i) {
        const int32_t s = g->lpair[2 * i];
        float *sl = g->slbuf + 4 * (size_t)s;
        if ((int32_t)sl[1] >= g->lcount[s]) continue;
        g->libuf[4 * (size_t)((int32_t)sl[0] + (int32_t)sl[1])] = (float)g->lpair[2 * i + 1];
        sl[1] += 1.0f;
    }
    if (upload_table(&g->t_lights, g->lbuf, (nref + 1) * LIGHT_TEXELS)) return -1;
    if (upload_table(&g->t_seclist, g->slbuf, ns + 1)) return -1;
    return upload_table(&g->t_lidx, g->libuf, off + 1);
}

int32_t bn_gpu_light_count(const bn_gpu *g) { return g ? g->nlights : 0; }

/* M9.6 (ADR-0014): модель вокселей спрайта id. Под пикселями модели (после правила видимости SW8)
 * глубина сбрасывается, затем грани рисуются с проверкой глубины — модель перекрывает сама себя,
 * а среди спрайтов остаётся в порядке SW8. trans — полупрозрачная: сначала глубина, потом цвет
 * только ближних граней (GL_EQUAL). После вызова: запись глубины и цвета включена, проверка LESS. */
static void draw_vox(bn_gpu *g, int32_t id, int trans, bn_gpu_stats *st)
{
    const int32_t mi = (int32_t)g->sbuf[(size_t)id * SPRITE_TEXELS * 4 + 19];
    if (mi < 0 || mi >= BN_VOX_MAXMODELS || g->vox_count[mi] <= 0) return;
    const GLsizei n = g->vox_count[mi];
    const void *off = (const void *)((size_t)g->vox_first[mi] * sizeof(uint32_t));
    glUniform1i(g->u_mode, 3);
    glUniform1i(g->u_only, id);
    glBindVertexArray(g->vao_v);
    glDepthMask(GL_TRUE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glUniform1i(g->u_vox_reset, 1);
    glDepthFunc(GL_ALWAYS);
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_INT, off);
    glUniform1i(g->u_vox_reset, 0);
    glDepthFunc(GL_LESS);
    if (trans) {
        glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_INT, off);
        glDepthFunc(GL_EQUAL);
        st->draws++;
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_INT, off);
    glDepthFunc(GL_LESS);
    st->draws += 2;
    st->triangles += 2 * n / 3;
}

/* Атлас теней: у каждого из первых SHADOW_SLOTS источников — 6 граней куба 256×256 с расстоянием
 * до ближайшей стены или плоскости (÷ радиус). Та же сетка и тот же вершинный шейдер, что у кадра
 * (Z — из таблицы плоскостей), проекция — грань куба (u_face). Спрайты и решётки тени не бросают. */
static int render_shadows(bn_gpu *g, bn_gpu_stats *st)
{
    const int32_t aw = 2 * 3 * SHADOW_FACE, ah = 2 * 2 * SHADOW_FACE;
    if (!g->tex_shadow) {
        g->tex_shadow = new_texture();
        glBindTexture(GL_TEXTURE_2D, g->tex_shadow);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, aw, ah, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
        glGenFramebuffers(1, &g->fbo_shadow);
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_shadow);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g->tex_shadow, 0);
        const GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fprintf(stderr, "[bn] gpu: shadow atlas framebuffer incomplete, shadows off\n");
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            g->shadows_on = 0;
            return 0;
        }
    }
    const int32_t n = g->nlights < SHADOW_SLOTS ? g->nlights : SHADOW_SLOTS;
    g->nshadow = n;
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_shadow);
    glViewport(0, 0, aw, ah);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glUseProgram(g->prog_shadow);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g->t_planes.tex);
    glUniform1i(g->us_planes, 0);
    glActiveTexture(GL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, g->t_parts.tex);
    glUniform1i(g->us_parts, 1);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(g->us_pass, 0);
    glUniform1i(g->us_only, -1);
    glUniform1f(g->us_flip, 1.0f);
    glUniform1f(g->us_clip_cam, 0.0f);
    glUniform2f(g->us_dir, 1.0f, 0.0f);
    glUniform4f(g->us_proj, 1.0f, 1.0f, 0.0f, 0.0f);
    glUniform4f(g->us_size, 1.0f, 1.0f, 1.0f, 2.0f);
    for (int32_t k = 0; k < n; ++k) {
        const float *row = g->lbuf + (size_t)k * LIGHT_TEXELS * 4;
        glUniform4f(g->us_light, row[0], row[1], row[2], row[3]);
        glUniform3f(g->us_cam, row[0], row[1], row[2] * 16.0f);   /* отбор граней — со стороны источника */
        for (int32_t face = 0; face < 6; ++face) {
            glViewport((k & 1) * 3 * SHADOW_FACE + (face % 3) * SHADOW_FACE, (k >> 1) * 2 * SHADOW_FACE + (face / 3) * SHADOW_FACE,
                       SHADOW_FACE, SHADOW_FACE);
            glUniform1i(g->us_face, face);
            glUniform1i(g->us_mode, 0);
            glBindVertexArray(g->vao_p);
            if (g->np_idx > 0) { glDrawElements(GL_TRIANGLES, g->np_idx, GL_UNSIGNED_INT, (const void *)0); st->draws++; }
            glUniform1i(g->us_mode, 1);
            glBindVertexArray(g->vao_w);
            if (g->nw_idx > 0) { glDrawElements(GL_TRIANGLES, g->nw_idx, GL_UNSIGNED_INT, (const void *)0); st->draws++; }
        }
    }
    glBindVertexArray(0);
    return 0;
}

/* ---- кадр ---- */

static int ensure_fbo(bn_gpu *g, int32_t w, int32_t h)
{
    if (g->fbo && g->fw == w && g->fh == h && g->fbo_tc == g->tc) return 0;
    if (!g->fbo) glGenFramebuffers(1, &g->fbo);
    if (!g->fbo_s) glGenFramebuffers(1, &g->fbo_s);
    if (!g->tex_color) g->tex_color = new_texture();
    if (!g->rb_depth) glGenRenderbuffers(1, &g->rb_depth);
    /* кадр: палитра — индексы R8; true color (M9.5) — линейный цвет RGBA16F (нет — RGBA8) */
    glBindTexture(GL_TEXTURE_2D, g->tex_color);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (!g->tc) glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
    else {
        g->hdr_fmt = GL_RGBA16F;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_s);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex_color, 0);
        if (glGetError() != GL_NO_ERROR || glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            g->hdr_fmt = GL_RGBA8;                                  /* без цвета float — без запаса HDR */
            glBindTexture(GL_TEXTURE_2D, g->tex_color);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            fprintf(stderr, "[bn] gpu: RGBA16F is not renderable, true color without HDR\n");
        }
        glBindTexture(GL_TEXTURE_2D, g->tex_out);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        /* свечение: два кадра половинного размера (тот же формат, что HDR), фильтр LINEAR */
        g->bw = (w + 1) / 2;
        g->bh = (h + 1) / 2;
        if (!g->tex_bl[0]) { g->tex_bl[0] = new_texture(); g->tex_bl[1] = new_texture(); glGenFramebuffers(2, g->fbo_bl); }
        for (int k = 0; k < 2; ++k) {
            glBindTexture(GL_TEXTURE_2D, g->tex_bl[k]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            if (g->hdr_fmt == GL_RGBA16F) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, g->bw, g->bh, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
            else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g->bw, g->bh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_bl[k]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex_bl[k], 0);
        }
        /* кадр HDR читается и LINEAR (уменьшение для свечения) */
        glBindTexture(GL_TEXTURE_2D, g->tex_color);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (!g->fbo_out) glGenFramebuffers(1, &g->fbo_out);
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_out);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex_out, 0);
    }
    glBindTexture(GL_TEXTURE_2D, g->tex_dst);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
    glBindTexture(GL_TEXTURE_2D, g->tex_id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32UI, w, h, 0, GL_RG_INTEGER, GL_UNSIGNED_INT, NULL);
    glBindTexture(GL_TEXTURE_2D, g->tex_own);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32UI, w, h, 0, GL_RG_INTEGER, GL_UNSIGNED_INT, NULL);
    glBindRenderbuffer(GL_RENDERBUFFER, g->rb_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    /* мир: кадр (0) и поверхность в пикселе (1); спрайты: тот же кадр и глубина, без поверхностей —
     * шейдер спрайта читает их текстурой (запись и чтение одной текстуры — «петля», WebGL2 запрещает) */
    GLenum st = GL_FRAMEBUFFER_COMPLETE;
    for (int k = 0; k < 2; ++k) {
        glBindFramebuffer(GL_FRAMEBUFFER, k ? g->fbo_s : g->fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex_color, 0);
        if (!k) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, g->tex_id, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g->rb_depth);
        const GLenum bufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
        glDrawBuffers(k ? 1 : 2, bufs);
        const GLenum s1 = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (s1 != GL_FRAMEBUFFER_COMPLETE) st = s1;
    }
    /* карта владельцев: отрезки SW8 → R32UI */
    if (!g->fbo_o) glGenFramebuffers(1, &g->fbo_o);
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_o);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex_own, 0);
    {
        const GLenum s1 = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (s1 != GL_FRAMEBUFFER_COMPLETE) st = s1;
    }
    if (g->tc) {
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_out);
        const GLenum s1 = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (s1 != GL_FRAMEBUFFER_COMPLETE) st = s1;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "[bn] gpu: framebuffer incomplete: 0x%04x\n", (unsigned)st);
        return -1;
    }
    g->fw = w;
    g->fh = h;
    g->fbo_tc = g->tc;
    return 0;
}

int bn_gpu_render(bn_gpu *g, const bn_world *w, const bn_camera *cam, int32_t W, int32_t H, bn_gpu_stats *stats)
{
    bn_gpu_stats st;
    memset(&st, 0, sizeof st);
    if (stats) *stats = st;
    if (!g || !w || w->numsectors <= 0 || W <= 0 || H <= 0) return -1;
    if (ensure_fbo(g, W, H)) return -1;
    if (g->tiles_dirty) upload_tiles(g);

    /* сетка: перестроить изменённые секторы (сдвиг точек, другая карта) */
    int32_t rebuilt;
    if (!g->have_mesh) {
        if (bn_mapmesh_build(&g->mesh, w)) return -1;
        rebuilt = w->numsectors;
        g->have_mesh = 1;
    } else {
        rebuilt = bn_mapmesh_update(&g->mesh, w);
        if (rebuilt < 0) return -1;
    }
    if (update_parts(g, w, rebuilt > 0)) return -1;
    if (rebuilt > 0 && upload_planes_mesh(g, w)) return -1;
    st.rebuilt = rebuilt;
    if (fill_planes(g, w) || fill_parts(g, w)) return -1;

    /* оракул видимости (ADR-0011): владельцы пикселей отрезками и виды кадра; отрезки — в
     * текстуру, GPU разворачивает их в карту владельцев */
    bn_sw8_render_visibility(g->oracle, g->vis, NULL, W, H, w, cam, NULL);
    const int32_t nruns = g->vis->nruns, full = nruns / TEXW, rest = nruns % TEXW;
    const int32_t rows = full + (rest ? 1 : 0);
    glBindTexture(GL_TEXTURE_2D, g->tex_runs);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (rows > g->runs_rows) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, TEXW, rows, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, NULL);
        g->runs_rows = rows;
    }
    if (full > 0) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, TEXW, full, GL_RGBA_INTEGER, GL_UNSIGNED_INT, g->vis->runs);
    if (rest > 0)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, full, rest, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT,
                        g->vis->runs + (size_t)full * TEXW * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_o);
    glViewport(0, 0, W, H);
    glDisable(GL_DEPTH_TEST);
    {
        const GLuint none[4] = { 0, 0, 0, 0 };
        glClearBufferuiv(GL_COLOR, 0, none);
    }
    if (nruns > 0) {
        glUseProgram(g->prog_own);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(g->uo_runs, 0);
        glUniform2f(g->uo_size, (float)W, (float)H);
        glBindVertexArray(g->vao_e);
        glDrawArrays(GL_TRIANGLES, 0, 6 * nruns);
        st.draws++;
        st.triangles += 2 * nruns;
    }
    int32_t nq = 0;
    if (ensure_vox(g)) return -1;
    if (build_sprites(g, w, W, H, &nq)) return -1;
    g->nlights = 0;
    g->nshadow = 0;
    if (g->tc && !g->tc_exact && build_lights(g, w, cam)) return -1;
    if (g->tc && !g->tc_exact && g->shadows_on && g->nlights > 0 && render_shadows(g, &st)) return -1;

    /* кадр, глубина и поверхности в пикселе (целочисленный буфер чистится отдельно) */
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
    glViewport(0, 0, W, H);
    const GLenum only0[2] = { GL_COLOR_ATTACHMENT0, GL_NONE }, both[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
    const GLenum only1[2] = { GL_NONE, GL_COLOR_ATTACHMENT1 };
    glDrawBuffers(2, only0);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glDrawBuffers(2, both);
    const GLuint zero[4] = { 0, 0, 0, 0 };
    glClearBufferuiv(GL_COLOR, 1, zero);
    glUseProgram(g->prog);
    /* 14 — атлас теней (пока его нет — любая текстура: без теней он не читается) */
    const GLuint tex[15] = { g->t_planes.tex, g->t_parts.tex, g->tex_atlas, g->tex_tiles, g->tex_lookup, g->t_sprites.tex,
                             g->tex_trans, g->tex_dst, 0, g->tex_own, g->tex_palrgb, g->t_lights.tex, g->t_seclist.tex,
                             g->t_lidx.tex, g->tex_shadow ? g->tex_shadow : g->tex_palrgb };
    const GLint loc[15] = { g->u_planes, g->u_parts, g->u_atlas, g->u_tiles, g->u_lookup, g->u_sprites, g->u_trans, g->u_dst,
                            g->u_id, g->u_own, g->u_palrgb, g->u_lights, g->u_seclist, g->u_lidx, g->u_shadow };
    for (int i = 0; i < 15; ++i) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        glBindTexture(GL_TEXTURE_2D, tex[i]);              /* 8 (поверхности) — пока пусто: он пишется */
        glUniform1i(loc[i], i);
    }
    glUniform4f(g->u_size, (float)W, (float)H, GPU_NEAR, GPU_FAR);
    glUniform1i(g->u_tc, g->tc ? 1 : 0);
    glUniform1i(g->u_tc_exact, g->tc_exact ? 1 : 0);
    glUniform1f(g->u_emissive, g->tc_exact ? 1.0f : 2.0f);
    glUniform1i(g->u_lights_on, g->tc && !g->tc_exact && g->nlights > 0 ? 1 : 0);
    glUniform1i(g->u_fog_on, g->tc && !g->tc_exact && g->fog_on ? 1 : 0);
    glUniform1i(g->u_face, -1);                         /* обычный вид, не грань куба теней */
    /* true color: полупрозрачность — смешиванием GL (альфа ⅓ или ⅔ от шейдера), без копий кадра */
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    const bn_sw8_visibility *vs = g->vis;
    /* виды от листьев к корню: в порядке SW8 родитель раньше детей, поэтому — с конца */
    for (int32_t v = vs->nviews - 1; v >= 0; --v) {
        const bn_sw8_viewinfo *vi = &vs->views[v];
        const gview *gw = &g->gv[v];
        bn_view view;
        bn_view_setup(&view, &vi->cam, W, H);
        glUniform3f(g->u_cam, (float)vi->cam.x, (float)vi->cam.y, (float)vi->cam.z);
        glUniform2f(g->u_dir, (float)view.cos_q30 / 1073741824.0f, (float)view.sin_q30 / 1073741824.0f);
        glUniform4f(g->u_proj, (float)view.focal, (float)view.focal_y_q16 / 65536.0f, (float)view.cx, (float)view.horizon);
        glUniform1f(g->u_turns, (float)((double)vi->cam.ang / 4294967296.0));
        glUniform1f(g->u_flip, vi->mirrored ? -1.0f : 1.0f);
        float clip_cam = 0.0f;
        if (vi->clip_on) {
            const int64_t c = ((int64_t)vi->clip_bx - vi->clip_ax) * ((int64_t)vi->cam.y - vi->clip_ay) -
                              ((int64_t)vi->clip_by - vi->clip_ay) * ((int64_t)vi->cam.x - vi->clip_ax);
            clip_cam = c > 0 ? 1.0f : -1.0f;              /* как bn_vis_set_clip_line */
        }
        glUniform4f(g->u_clip, (float)vi->clip_ax, (float)vi->clip_ay, (float)vi->clip_bx, (float)vi->clip_by);
        glUniform1f(g->u_clip_cam, clip_cam);
        glUniform1i(g->u_pass, 0);
        glUniform1i(g->u_water, 0);

        /* 1. окна детей: поверхность окна камерой этого вида — в буфер поверхностей и глубины
         *    (по ней спрайты и решётки вида решают, что перед окном), вода — ещё и поверх вида */
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
        glActiveTexture(GL_TEXTURE0 + 8);
        glBindTexture(GL_TEXTURE_2D, 0);
        glUniform1i(g->u_test, 2);
        glDepthFunc(GL_ALWAYS);
        for (int32_t c = v + 1; c <= vi->end; c = vs->views[c].end + 1) {
            const bn_sw8_viewinfo *ci = &vs->views[c];
            glUniform2i(g->u_vrange, c, ci->end);
            if (ci->water) {
                if (g->tc) glEnable(GL_BLEND);
                else {
                    glActiveTexture(GL_TEXTURE0 + 7);
                    glBindTexture(GL_TEXTURE_2D, g->tex_dst);
                    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, W, H);
                }
                glDrawBuffers(2, both);
            } else {
                glDrawBuffers(2, only1);
            }
            glUniform1i(g->u_water, ci->water ? 1 : 0);
            if (ci->kind == BN_SW8_VK_PLANE) {
                if (ci->sector < 0 || ci->sector >= w->numsectors || (size_t)ci->sector >= g->sec_cap) continue;
                glUniform1i(g->u_mode, 0);
                glUniform1i(g->u_only, 2 * ci->sector + (ci->floor ? 1 : 0));
                glBindVertexArray(g->vao_p);
                if (g->sec_nidx[ci->sector] > 0) {
                    glDrawElements(GL_TRIANGLES, g->sec_nidx[ci->sector], GL_UNSIGNED_INT,
                                   (const void *)(size_t)((size_t)g->sec_idx0[ci->sector] * sizeof(uint32_t)));
                    st.draws++;
                    st.triangles += g->sec_nidx[ci->sector] / 3;
                }
            } else {
                const int32_t part = ci->wall >= 0 && ci->wall < w->numwalls ? g->wall_part0[ci->wall] : -1;
                if (part < 0) continue;
                glUniform1i(g->u_mode, 1);
                glUniform1i(g->u_only, part);
                glBindVertexArray(g->vao_w);
                glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, (const void *)(size_t)(6 * (size_t)part * sizeof(uint32_t)));
                st.draws++;
                st.triangles += 2;
            }
        }
        glUniform1i(g->u_water, 0);
        glDisable(GL_BLEND);
        glDrawBuffers(2, both);
        glDepthFunc(GL_LESS);

        /* 2. мир вида: полы, потолки, стены — в пикселях вида; непрозрачные решётки вида */
        glUniform1i(g->u_test, 1);
        glUniform2i(g->u_vrange, v, vi->end);
        glUniform1i(g->u_only, -1);
        glUniform1i(g->u_mode, 0);
        glBindVertexArray(g->vao_p);
        if (g->np_idx > 0) { glDrawElements(GL_TRIANGLES, g->np_idx, GL_UNSIGNED_INT, (const void *)0); st.draws++; st.triangles += g->np_idx / 3; }
        glUniform1i(g->u_mode, 1);
        glBindVertexArray(g->vao_w);
        if (g->nw_idx > 0) { glDrawElements(GL_TRIANGLES, g->nw_idx, GL_UNSIGNED_INT, (const void *)0); st.draws++; st.triangles += g->nw_idx / 3; }
        for (int32_t k = gw->om0; k < gw->om0 + gw->nom; ++k) {
            glUniform1i(g->u_only, g->omask[k]);
            glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, (const void *)(size_t)(6 * (size_t)g->omask[k] * sizeof(uint32_t)));
            st.draws++;
            st.triangles += 2;
        }

        /* 3. непрозрачные спрайты вида: свой кадровый буфер (тот же кадр и глубина), поверхности —
         *    текстурой; сзади вперёд, видимость — правило SW8 в шейдере */
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_s);
        glActiveTexture(GL_TEXTURE0 + 8);
        glBindTexture(GL_TEXTURE_2D, g->tex_id);
        for (int32_t i = gw->oi0; i < gw->oi0 + gw->noi; ++i) {
            const oitem *it = &g->oi[i];
            if (it->kind == 1) { draw_vox(g, it->first, 0, &st); continue; }      /* M9.6: модель вокселей */
            glUniform1i(g->u_mode, 2);
            glUniform1i(g->u_only, -1);
            glBindVertexArray(g->vao_s);
            glDepthFunc(GL_ALWAYS);
            glDrawElements(GL_TRIANGLES, 6 * it->count, GL_UNSIGNED_INT, (const void *)(size_t)(6 * (size_t)it->first * sizeof(uint32_t)));
            glDepthFunc(GL_LESS);
            st.draws++;
            st.triangles += 2 * it->count;
        }

        /* 4. полупрозрачное — по одному сзади вперёд; под пикселем — копия кадра до предмета */
        if (gw->nti > 0) {
            glDepthMask(GL_FALSE);
            glUniform1i(g->u_pass, 1);
            if (g->tc) glEnable(GL_BLEND);
            for (int32_t i = gw->ti0; i < gw->ti0 + gw->nti; ++i) {
                if (!g->tc) {
                    glActiveTexture(GL_TEXTURE0 + 7);
                    glBindTexture(GL_TEXTURE_2D, g->tex_dst);
                    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, W, H);
                }
                const titem *it = &g->ti[i];
                if (it->kind == 2) {                                 /* M9.6: полупрозрачная модель вокселей */
                    draw_vox(g, it->index, 1, &st);
                    glDepthMask(GL_FALSE);
                    continue;
                }
                glUniform1i(g->u_mode, it->kind == 1 ? 1 : 2);
                glUniform1i(g->u_only, it->kind == 1 ? it->index : -1);
                glBindVertexArray(it->kind == 1 ? g->vao_w : g->vao_s);
                glDepthFunc(it->kind == 0 ? GL_ALWAYS : GL_LESS);   /* спрайт — правило SW8, решётка — глубина */
                glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, (const void *)(size_t)(6 * (size_t)it->index * sizeof(uint32_t)));
                st.draws++;
                st.triangles += 2;
            }
            glDisable(GL_BLEND);
            glDepthFunc(GL_LESS);
            glUniform1i(g->u_pass, 0);
            glDepthMask(GL_TRUE);
            st.translucent += gw->nti;
        }
    }
    st.sprites = nq;
    st.views = vs->nviews;
    glDisable(GL_DEPTH_TEST);
    if (g->tc && g->tc_exact && !g->tex_inv) {
        /* точный режим (сверка с SW8): ячейка 5 бит на канал → ближайший цвет палитры среди
         * не-fullbright — так же, как таблица transluc (sw8_pal.c, make_transluc) */
        uint8_t *inv = (uint8_t *)malloc(32 * 32 * 32);
        if (inv) {
            for (int32_t b = 0; b < 32; ++b)                /* строка b, столбец r·32 + g */
                for (int32_t r = 0; r < 32; ++r)
                    for (int32_t gg = 0; gg < 32; ++gg)
                        inv[b * 1024 + r * 32 + gg] = bn_pal_nearest(&g->pd->pal, (r << 3) + 4, (gg << 3) + 4, (b << 3) + 4,
                                                                      BN_PAL_FULLBRIGHT);
            g->tex_inv = new_texture();
            glBindTexture(GL_TEXTURE_2D, g->tex_inv);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 1024, 32, 0, GL_RED, GL_UNSIGNED_BYTE, inv);   /* x = r·32 + g, y = b */
            free(inv);
        }
    }
    const int bloom = g->tc && !g->tc_exact && g->bloom_on && g->tex_bl[0];
    if (bloom) {
        /* M9.5 свечение: яркое (выше 1) → половинный размер → размытие по X → по Y */
        glUseProgram(g->prog_bloom);
        glBindVertexArray(g->vao_e);
        glUniform1i(g->ub_src, 0);
        glUniform1f(g->ub_threshold, 1.0f);
        glActiveTexture(GL_TEXTURE0);
        glViewport(0, 0, g->bw, g->bh);
        for (int pass = 0; pass < 3; ++pass) {
            glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_bl[pass == 1 ? 1 : 0]);
            glBindTexture(GL_TEXTURE_2D, pass == 0 ? g->tex_color : g->tex_bl[pass == 1 ? 0 : 1]);
            if (pass == 0) glUniform2f(g->ub_texel, 1.0f / (float)W, 1.0f / (float)H);
            else glUniform2f(g->ub_texel, 1.0f / (float)g->bw, 1.0f / (float)g->bh);
            glUniform1i(g->ub_step, pass);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            st.draws++;
        }
    }
    if (g->tc) {
        /* M9.5: HDR (+ свечение) → тон → sRGB (tex_out) */
        glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_out);
        glViewport(0, 0, W, H);
        glUseProgram(g->prog_post);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g->tex_color);
        glUniform1i(g->up_hdr, 0);
        glUniform1i(g->up_exact, g->tc_exact ? 1 : 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, g->tex_inv);
        glUniform1i(g->up_inv, 1);
        glActiveTexture(GL_TEXTURE0 + 2);
        glBindTexture(GL_TEXTURE_2D, g->tex_palrgb);
        glUniform1i(g->up_palrgb, 2);
        glActiveTexture(GL_TEXTURE0 + 3);
        glBindTexture(GL_TEXTURE_2D, bloom ? g->tex_bl[0] : g->tex_palrgb);
        glUniform1i(g->up_bloom, 3);
        glUniform1f(g->up_bloom_k, bloom ? 0.8f : 0.0f);
        glUniform2f(g->up_size, (float)W, (float)H);
        glActiveTexture(GL_TEXTURE0);
        glBindVertexArray(g->vao_e);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        st.draws++;
    }
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    if (stats) *stats = st;
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "[bn] gpu: GL error 0x%04x\n", (unsigned)err);
        return -1;
    }
    return 0;
}

int32_t bn_gpu_owner_mismatch(bn_gpu *g)
{
    if (!g || !g->fbo_o || g->vis->width != g->fw || g->vis->height != g->fh) return -1;
    const int32_t W = g->fw, H = g->fh;
    uint32_t *cpu = (uint32_t *)malloc((size_t)W * (size_t)H * sizeof(uint32_t));
    uint32_t *gpu = (uint32_t *)malloc((size_t)W * (size_t)H * 4 * sizeof(uint32_t));
    if (!cpu || !gpu) { free(cpu); free(gpu); return -1; }
    bn_sw8_visibility_owner_map(g->vis, cpu);
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_o);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, gpu);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    int32_t bad = 0;
    for (int32_t y = 0; y < H; ++y)                       /* строки GL — снизу вверх */
        for (int32_t x = 0; x < W; ++x)
            bad += gpu[4 * ((size_t)(H - 1 - y) * (size_t)W + (size_t)x)] != cpu[(size_t)y * (size_t)W + (size_t)x];
    free(cpu);
    free(gpu);
    return glGetError() == GL_NO_ERROR ? bad : -1;
}

uint32_t bn_gpu_color_texture(const bn_gpu *g) { return g ? (uint32_t)(g->tc ? g->tex_out : g->tex_color) : 0u; }

void bn_gpu_set_truecolor(bn_gpu *g, int on, int exact)
{
    if (!g) return;
    g->tc = on ? 1 : 0;
    g->tc_exact = exact ? 1 : 0;
}

int bn_gpu_color_is_rgb(const bn_gpu *g) { return g && g->tc; }

int bn_gpu_read_rgb(bn_gpu *g, uint8_t *rgb)
{
    if (!g || !g->tc || !g->fbo_out) return -1;
    const int32_t W = g->fw, H = g->fh;
    if (grow_u8(&g->rb, &g->rb_cap, (size_t)W * (size_t)H * 4)) return -1;
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo_out);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, g->rb);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (int32_t y = 0; y < H; ++y)                         /* строки GL — снизу вверх */
        for (int32_t x = 0; x < W; ++x) {
            const uint8_t *s = g->rb + 4 * ((size_t)(H - 1 - y) * (size_t)W + (size_t)x);
            uint8_t *d = rgb + 3 * ((size_t)y * (size_t)W + (size_t)x);
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
    return glGetError() == GL_NO_ERROR ? 0 : -1;
}

int bn_gpu_read(bn_gpu *g, bn_frame8 *f)
{
    if (!g || !g->fbo || f->width != g->fw || f->height != g->fh) return -1;
    const int32_t W = f->width, H = f->height;
    const size_t need = (size_t)W * (size_t)H * 4;
    if (grow_u8(&g->rb, &g->rb_cap, need)) return -1;
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, g->rb);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    /* строки GL — снизу вверх */
    for (int32_t y = 0; y < H; ++y) {
        const uint8_t *src = g->rb + (size_t)(H - 1 - y) * (size_t)W * 4;
        uint8_t *dst = f->pixels + (size_t)y * (size_t)f->pitch;
        for (int32_t x = 0; x < W; ++x) dst[x] = src[4 * x];
    }
    return glGetError() == GL_NO_ERROR ? 0 : -1;
}

int bn_gpu_render_view(bn_gpu *g, bn_frame8 *f, const bn_world *w, const bn_camera *cam, bn_gpu_stats *stats)
{
    if (!f || bn_gpu_render(g, w, cam, f->width, f->height, stats)) return -1;
    return bn_gpu_read(g, f);
}
