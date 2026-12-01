#include "present.h"
#include "render/vis/bn_camera.h"
#include "bn_gl.h"
#include <stdio.h>
#include <stdlib.h>

extern const char bn_shader_present_vert[];
extern const char bn_shader_present_frag[];

struct bn_present {
    GLuint  prog, vao, tex_index, tex_palette;
    GLint   u_index, u_palette, u_src, u_dst, u_scan, u_base, u_over, u_base_rgb, u_flash;
    int32_t w, h;
    int32_t scan_percent;
};

static GLuint compile(GLenum type, const char *body)
{
    const GLchar *src[2] = { BN_GL_SHADER_HEADER, body };
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 2, src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetShaderInfoLog(sh, (GLsizei)sizeof log, &n, log);
        fprintf(stderr, "[bn] shader compile failed (%s):\n%.*s\n",
                type == GL_VERTEX_SHADER ? "vert" : "frag", (int)n, log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

void bn_present_fit(int32_t frame_w, int32_t frame_h, int32_t win_w, int32_t win_h, int32_t out[4])
{
    /* ADR-0012: классический кадр — 4:3, широкий — W:H (квадратный пиксель) */
    int64_t aw = 4, ah = 3;
    if (bn_frame_wide(frame_w, frame_h)) { aw = frame_w; ah = frame_h; }
    int32_t w = win_w, h = win_h;
    if ((int64_t)w * ah > (int64_t)h * aw) w = (int32_t)((int64_t)h * aw / ah);
    else                                   h = (int32_t)((int64_t)w * ah / aw);
    out[0] = (win_w - w) / 2;
    out[1] = (win_h - h) / 2;
    out[2] = w;
    out[3] = h;
}

bn_present *bn_present_create(int32_t w, int32_t h)
{
    bn_present *p = (bn_present *)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->w = w;
    p->h = h;

    GLuint vs = compile(GL_VERTEX_SHADER, bn_shader_present_vert);
    GLuint fs = compile(GL_FRAGMENT_SHADER, bn_shader_present_frag);
    if (!vs || !fs) { free(p); return NULL; }
    p->prog = glCreateProgram();
    glAttachShader(p->prog, vs);
    glAttachShader(p->prog, fs);
    glLinkProgram(p->prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetProgramInfoLog(p->prog, (GLsizei)sizeof log, &n, log);
        fprintf(stderr, "[bn] program link failed:\n%.*s\n", (int)n, log);
        glDeleteProgram(p->prog);
        free(p);
        return NULL;
    }
    p->u_index   = glGetUniformLocation(p->prog, "u_index");
    p->u_palette = glGetUniformLocation(p->prog, "u_palette");
    p->u_src     = glGetUniformLocation(p->prog, "u_src");
    p->u_dst     = glGetUniformLocation(p->prog, "u_dst");
    p->u_scan    = glGetUniformLocation(p->prog, "u_scan");
    p->u_base    = glGetUniformLocation(p->prog, "u_base");
    p->u_over    = glGetUniformLocation(p->prog, "u_over");
    p->u_base_rgb = glGetUniformLocation(p->prog, "u_base_rgb");
    p->u_flash   = glGetUniformLocation(p->prog, "u_flash");

    /* core profile требует VAO даже для отрисовки без атрибутов */
    glGenVertexArrays(1, &p->vao);

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    glGenTextures(1, &p->tex_index);
    glBindTexture(GL_TEXTURE_2D, p->tex_index);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);

    glGenTextures(1, &p->tex_palette);
    glBindTexture(GL_TEXTURE_2D, p->tex_palette);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) fprintf(stderr, "[bn] GL error after present init: 0x%04x\n", (unsigned)err);
    return p;
}

void bn_present_destroy(bn_present *p)
{
    if (!p) return;
    glDeleteTextures(1, &p->tex_index);
    glDeleteTextures(1, &p->tex_palette);
    glDeleteVertexArrays(1, &p->vao);
    glDeleteProgram(p->prog);
    free(p);
}

void bn_present_set_palette(bn_present *p, const bn_palette *pal)
{
    uint8_t rgba[256 * 4];
    for (int i = 0; i < 256; ++i) {
        rgba[i * 4 + 0] = pal->rgb[i][0];
        rgba[i * 4 + 1] = pal->rgb[i][1];
        rgba[i * 4 + 2] = pal->rgb[i][2];
        rgba[i * 4 + 3] = 255;
    }
    glBindTexture(GL_TEXTURE_2D, p->tex_palette);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void bn_present_set_scanlines(bn_present *p, int32_t percent)
{
    p->scan_percent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
}

static void present_draw(bn_present *p, const bn_frame8 *f, uint32_t base_tex, int base_rgb, const float flash[4],
                         int32_t win_w, int32_t win_h)
{
    glBindTexture(GL_TEXTURE_2D, p->tex_index);
    /* строки кадра — без выравнивания (426 не кратно 4; GPU-бэкенд ставит своё выравнивание) */
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (f->pitch == f->width) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f->width, f->height, GL_RED, GL_UNSIGNED_BYTE, f->pixels);
    } else {
        for (int32_t y = 0; y < f->height; ++y)
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, f->width, 1, GL_RED, GL_UNSIGNED_BYTE, f->pixels + y * f->pitch);
    }

    int32_t dst[4];
    bn_present_fit(p->w, p->h, win_w, win_h, dst);

    glViewport(0, 0, win_w, win_h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glUseProgram(p->prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, p->tex_index);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, p->tex_palette);
    glActiveTexture(GL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, base_tex ? (GLuint)base_tex : p->tex_index);
    glUniform1i(p->u_index, 0);
    glUniform1i(p->u_palette, 1);
    glUniform1i(p->u_base, 2);
    glUniform1i(p->u_over, base_tex ? 1 : 0);
    glUniform1i(p->u_base_rgb, base_rgb);
    glUniform4f(p->u_flash, flash ? flash[0] : 0.0f, flash ? flash[1] : 0.0f, flash ? flash[2] : 0.0f, flash ? flash[3] : 0.0f);
    glUniform2f(p->u_src, (float)f->width, (float)f->height);
    glUniform4f(p->u_dst, (float)dst[0], (float)dst[1], (float)dst[2], (float)dst[3]);
    glUniform1f(p->u_scan, (float)p->scan_percent / 100.0f);
    glBindVertexArray(p->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
}

void bn_present_frame(bn_present *p, const bn_frame8 *f, int32_t win_w, int32_t win_h)
{
    present_draw(p, f, 0, 0, NULL, win_w, win_h);
}

void bn_present_frame_over(bn_present *p, uint32_t base_tex, const bn_frame8 *overlay, int32_t win_w, int32_t win_h)
{
    present_draw(p, overlay, base_tex, 0, NULL, win_w, win_h);
}

void bn_present_frame_over_rgb(bn_present *p, uint32_t rgb_tex, const float flash[4], const bn_frame8 *overlay,
                               int32_t win_w, int32_t win_h)
{
    present_draw(p, overlay, rgb_tex, 1, flash, win_w, win_h);
}
