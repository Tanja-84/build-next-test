/*
 * bn_gl.h — минимальный слой OpenGL без внешних загрузчиков.
 *
 * Web (Emscripten): прямые вызовы WebGL2 через <GLES3/gl3.h>.
 * Native: OpenGL 3.3 core. Нужные типы, константы и указатели объявлены здесь,
 * функции загружаются через переданный платформой getproc (SDL_GL_GetProcAddress).
 * Системные GL-заголовки не нужны.
 *
 * Шейдеры пишутся на общем подмножестве GLSL ES 3.00 / GLSL 3.30.
 * Отличается только строка #version, её добавляет bn_gl_shader_header().
 */
#ifndef BN_GL_H
#define BN_GL_H

#include <stddef.h>
#include <stdint.h>

#if defined(__EMSCRIPTEN__)
  #include <GLES3/gl3.h>
  #define BN_GL_SHADER_HEADER "#version 300 es\n"
#else
  #define BN_GL_SHADER_HEADER "#version 330 core\n"

  #if defined(_WIN32) && !defined(_WIN64)
    #define BN_APIENTRY __stdcall
  #else
    #define BN_APIENTRY
  #endif

  typedef unsigned int   GLenum;
  typedef unsigned int   GLuint;
  typedef int            GLint;
  typedef int            GLsizei;
  typedef unsigned char  GLboolean;
  typedef unsigned int   GLbitfield;
  typedef char           GLchar;
  typedef unsigned char  GLubyte;
  typedef float          GLfloat;
  typedef ptrdiff_t      GLsizeiptr;
  typedef ptrdiff_t      GLintptr;

  #define GL_FALSE                 0
  #define GL_TRUE                  1
  #define GL_TRIANGLES             0x0004
  #define GL_UNSIGNED_BYTE         0x1401
  #define GL_TEXTURE_2D            0x0DE1
  #define GL_UNPACK_ALIGNMENT      0x0CF5
  #define GL_COLOR_BUFFER_BIT      0x00004000
  #define GL_NEAREST               0x2600
  #define GL_TEXTURE_MAG_FILTER    0x2800
  #define GL_TEXTURE_MIN_FILTER    0x2801
  #define GL_TEXTURE_WRAP_S        0x2802
  #define GL_TEXTURE_WRAP_T        0x2803
  #define GL_CLAMP_TO_EDGE         0x812F
  #define GL_TEXTURE0              0x84C0
  #define GL_TEXTURE1              0x84C1
  #define GL_RED                   0x1903
  #define GL_RGB                   0x1907
  #define GL_RGBA                  0x1908
  #define GL_PACK_ALIGNMENT        0x0D05
  #define GL_R8                    0x8229
  #define GL_RGBA8                 0x8058
  #define GL_FRAGMENT_SHADER       0x8B30
  #define GL_VERTEX_SHADER         0x8B31
  #define GL_COMPILE_STATUS        0x8B81
  #define GL_LINK_STATUS           0x8B82
  #define GL_INFO_LOG_LENGTH       0x8B84
  #define GL_VERSION               0x1F02
  #define GL_RENDERER              0x1F01
  #define GL_NO_ERROR              0
  /* M9: GPU-бэкенд «Millennium» (src/render/gl) */
  #define GL_DEPTH_BUFFER_BIT      0x00000100
  #define GL_STENCIL_BUFFER_BIT    0x00000400
  #define GL_UNSIGNED_SHORT        0x1403
  #define GL_INT                   0x1404
  #define GL_UNSIGNED_INT          0x1405
  #define GL_FLOAT                 0x1406
  #define GL_LESS                  0x0201
  #define GL_LEQUAL                0x0203
  #define GL_EQUAL                 0x0202
  #define GL_ALWAYS                0x0207
  #define GL_CULL_FACE             0x0B44
  #define GL_DEPTH_TEST            0x0B71
  #define GL_STENCIL_TEST          0x0B90
  #define GL_BLEND                 0x0BE2
  #define GL_SCISSOR_TEST          0x0C11
  #define GL_ARRAY_BUFFER          0x8892
  #define GL_ELEMENT_ARRAY_BUFFER  0x8893
  #define GL_STATIC_DRAW           0x88E4
  #define GL_DYNAMIC_DRAW          0x88E8
  #define GL_RGBA32F               0x8814
  #define GL_DEPTH_COMPONENT24     0x81A6
  #define GL_DEPTH_COMPONENT       0x1902
  #define GL_DEPTH24_STENCIL8      0x88F0
  #define GL_FRAMEBUFFER           0x8D40
  #define GL_RENDERBUFFER          0x8D41
  #define GL_COLOR_ATTACHMENT0     0x8CE0
  #define GL_DEPTH_ATTACHMENT      0x8D00
  #define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
  #define GL_FRAMEBUFFER_COMPLETE  0x8CD5
  #define GL_NONE                  0
  #define GL_COLOR                 0x1800
  #define GL_COLOR_ATTACHMENT1     0x8CE1
  #define GL_RG32UI                0x823C
  #define GL_RG_INTEGER            0x8228
  #define GL_R32UI                 0x8236
  #define GL_RED_INTEGER           0x8D94
  #define GL_RGBA32UI              0x8D70
  #define GL_RGBA_INTEGER          0x8D99
  #define GL_RGBA16F               0x881A
  #define GL_HALF_FLOAT            0x140B
  #define GL_SRC_ALPHA             0x0302
  #define GL_ONE_MINUS_SRC_ALPHA   0x0303
  #define GL_ONE                   1
  #define GL_LINEAR                0x2601

  /* X-список функций: (возвращаемый тип, имя, аргументы) */
  #define BN_GL_FUNCS(X) \
    X(void,           glViewport,          (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void,           glClearColor,        (float r, float g, float b, float a)) \
    X(void,           glClear,             (GLbitfield mask)) \
    X(GLenum,         glGetError,          (void)) \
    X(const GLubyte*, glGetString,         (GLenum name)) \
    X(void,           glPixelStorei,       (GLenum pname, GLint param)) \
    X(void,           glGenTextures,       (GLsizei n, GLuint *tex)) \
    X(void,           glDeleteTextures,    (GLsizei n, const GLuint *tex)) \
    X(void,           glBindTexture,       (GLenum target, GLuint tex)) \
    X(void,           glActiveTexture,     (GLenum unit)) \
    X(void,           glTexParameteri,     (GLenum target, GLenum pname, GLint param)) \
    X(void,           glTexImage2D,        (GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void *data)) \
    X(void,           glTexSubImage2D,     (GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *data)) \
    X(GLuint,         glCreateShader,      (GLenum type)) \
    X(void,           glShaderSource,      (GLuint sh, GLsizei count, const GLchar *const *src, const GLint *len)) \
    X(void,           glCompileShader,     (GLuint sh)) \
    X(void,           glGetShaderiv,       (GLuint sh, GLenum pname, GLint *out)) \
    X(void,           glGetShaderInfoLog,  (GLuint sh, GLsizei max, GLsizei *len, GLchar *log)) \
    X(void,           glDeleteShader,      (GLuint sh)) \
    X(GLuint,         glCreateProgram,     (void)) \
    X(void,           glAttachShader,      (GLuint prog, GLuint sh)) \
    X(void,           glLinkProgram,       (GLuint prog)) \
    X(void,           glGetProgramiv,      (GLuint prog, GLenum pname, GLint *out)) \
    X(void,           glGetProgramInfoLog, (GLuint prog, GLsizei max, GLsizei *len, GLchar *log)) \
    X(void,           glDeleteProgram,     (GLuint prog)) \
    X(void,           glUseProgram,        (GLuint prog)) \
    X(GLint,          glGetUniformLocation,(GLuint prog, const GLchar *name)) \
    X(void,           glUniform1i,         (GLint loc, GLint v)) \
    X(void,           glUniform1f,         (GLint loc, float v)) \
    X(void,           glUniform2f,         (GLint loc, float a, float b)) \
    X(void,           glUniform4f,         (GLint loc, float a, float b, float c, float d)) \
    X(void,           glGenVertexArrays,   (GLsizei n, GLuint *vao)) \
    X(void,           glDeleteVertexArrays,(GLsizei n, const GLuint *vao)) \
    X(void,           glBindVertexArray,   (GLuint vao)) \
    X(void,           glDrawArrays,        (GLenum mode, GLint first, GLsizei count)) \
    X(void,           glReadPixels,        (GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *data)) \
    X(void,           glUniform2i,         (GLint loc, GLint a, GLint b)) \
    X(void,           glUniform3f,         (GLint loc, float a, float b, float c)) \
    X(void,           glGenBuffers,        (GLsizei n, GLuint *buf)) \
    X(void,           glDeleteBuffers,     (GLsizei n, const GLuint *buf)) \
    X(void,           glBindBuffer,        (GLenum target, GLuint buf)) \
    X(void,           glBufferData,        (GLenum target, GLsizeiptr size, const void *data, GLenum usage)) \
    X(void,           glBufferSubData,     (GLenum target, GLintptr off, GLsizeiptr size, const void *data)) \
    X(void,           glVertexAttribPointer,  (GLuint idx, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr)) \
    X(void,           glVertexAttribIPointer, (GLuint idx, GLint size, GLenum type, GLsizei stride, const void *ptr)) \
    X(void,           glEnableVertexAttribArray, (GLuint idx)) \
    X(void,           glDrawElements,      (GLenum mode, GLsizei count, GLenum type, const void *indices)) \
    X(void,           glEnable,            (GLenum cap)) \
    X(void,           glDisable,           (GLenum cap)) \
    X(void,           glBlendFunc,         (GLenum sfactor, GLenum dfactor)) \
    X(void,           glDepthFunc,         (GLenum func)) \
    X(void,           glDepthMask,         (GLboolean flag)) \
    X(void,           glColorMask,         (GLboolean r, GLboolean g, GLboolean b, GLboolean a)) \
    X(void,           glScissor,           (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void,           glGenFramebuffers,   (GLsizei n, GLuint *fb)) \
    X(void,           glDeleteFramebuffers,(GLsizei n, const GLuint *fb)) \
    X(void,           glBindFramebuffer,   (GLenum target, GLuint fb)) \
    X(void,           glFramebufferTexture2D, (GLenum target, GLenum att, GLenum textarget, GLuint tex, GLint level)) \
    X(GLenum,         glCheckFramebufferStatus, (GLenum target)) \
    X(void,           glGenRenderbuffers,  (GLsizei n, GLuint *rb)) \
    X(void,           glDeleteRenderbuffers, (GLsizei n, const GLuint *rb)) \
    X(void,           glBindRenderbuffer,  (GLenum target, GLuint rb)) \
    X(void,           glRenderbufferStorage, (GLenum target, GLenum fmt, GLsizei w, GLsizei h)) \
    X(void,           glFramebufferRenderbuffer, (GLenum target, GLenum att, GLenum rbtarget, GLuint rb)) \
    X(void,           glCopyTexSubImage2D, (GLenum target, GLint level, GLint xoff, GLint yoff, GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void,           glDrawBuffers,       (GLsizei n, const GLenum *bufs)) \
    X(void,           glClearBufferuiv,    (GLenum buffer, GLint drawbuffer, const GLuint *value))

  #define BN_GL_DECLARE(ret, name, args) \
    typedef ret (BN_APIENTRY *bn_pfn_##name) args; \
    extern bn_pfn_##name bn_##name;
  BN_GL_FUNCS(BN_GL_DECLARE)
  #undef BN_GL_DECLARE

  /* Код пишет обычные имена gl*, а на native они ведут на загруженные указатели. */
  #define glViewport           bn_glViewport
  #define glClearColor         bn_glClearColor
  #define glClear              bn_glClear
  #define glGetError           bn_glGetError
  #define glGetString          bn_glGetString
  #define glPixelStorei        bn_glPixelStorei
  #define glGenTextures        bn_glGenTextures
  #define glDeleteTextures     bn_glDeleteTextures
  #define glBindTexture        bn_glBindTexture
  #define glActiveTexture      bn_glActiveTexture
  #define glTexParameteri      bn_glTexParameteri
  #define glTexImage2D         bn_glTexImage2D
  #define glTexSubImage2D      bn_glTexSubImage2D
  #define glCreateShader       bn_glCreateShader
  #define glShaderSource       bn_glShaderSource
  #define glCompileShader      bn_glCompileShader
  #define glGetShaderiv        bn_glGetShaderiv
  #define glGetShaderInfoLog   bn_glGetShaderInfoLog
  #define glDeleteShader       bn_glDeleteShader
  #define glCreateProgram      bn_glCreateProgram
  #define glAttachShader       bn_glAttachShader
  #define glLinkProgram        bn_glLinkProgram
  #define glGetProgramiv       bn_glGetProgramiv
  #define glGetProgramInfoLog  bn_glGetProgramInfoLog
  #define glDeleteProgram      bn_glDeleteProgram
  #define glUseProgram         bn_glUseProgram
  #define glGetUniformLocation bn_glGetUniformLocation
  #define glUniform1i          bn_glUniform1i
  #define glUniform1f          bn_glUniform1f
  #define glUniform2f          bn_glUniform2f
  #define glUniform4f          bn_glUniform4f
  #define glGenVertexArrays    bn_glGenVertexArrays
  #define glDeleteVertexArrays bn_glDeleteVertexArrays
  #define glBindVertexArray    bn_glBindVertexArray
  #define glDrawArrays         bn_glDrawArrays
  #define glReadPixels         bn_glReadPixels
  #define glUniform2i          bn_glUniform2i
  #define glUniform3f          bn_glUniform3f
  #define glGenBuffers         bn_glGenBuffers
  #define glDeleteBuffers      bn_glDeleteBuffers
  #define glBindBuffer         bn_glBindBuffer
  #define glBufferData         bn_glBufferData
  #define glBufferSubData      bn_glBufferSubData
  #define glVertexAttribPointer  bn_glVertexAttribPointer
  #define glVertexAttribIPointer bn_glVertexAttribIPointer
  #define glEnableVertexAttribArray bn_glEnableVertexAttribArray
  #define glDrawElements       bn_glDrawElements
  #define glEnable             bn_glEnable
  #define glDisable            bn_glDisable
  #define glBlendFunc          bn_glBlendFunc
  #define glDepthFunc          bn_glDepthFunc
  #define glDepthMask          bn_glDepthMask
  #define glColorMask          bn_glColorMask
  #define glScissor            bn_glScissor
  #define glGenFramebuffers    bn_glGenFramebuffers
  #define glDeleteFramebuffers bn_glDeleteFramebuffers
  #define glBindFramebuffer    bn_glBindFramebuffer
  #define glFramebufferTexture2D bn_glFramebufferTexture2D
  #define glCheckFramebufferStatus bn_glCheckFramebufferStatus
  #define glGenRenderbuffers   bn_glGenRenderbuffers
  #define glDeleteRenderbuffers bn_glDeleteRenderbuffers
  #define glBindRenderbuffer   bn_glBindRenderbuffer
  #define glRenderbufferStorage bn_glRenderbufferStorage
  #define glFramebufferRenderbuffer bn_glFramebufferRenderbuffer
  #define glCopyTexSubImage2D  bn_glCopyTexSubImage2D
  #define glDrawBuffers        bn_glDrawBuffers
  #define glClearBufferuiv     bn_glClearBufferuiv
#endif

typedef void *(*bn_gl_getproc_fn)(const char *name);

/* Загрузить функции GL (native). На web ничего не делает. 0 — ошибка, имя
 * отсутствующей функции пишется в *missing. */
int bn_gl_load(bn_gl_getproc_fn getproc, const char **missing);

#endif /* BN_GL_H */
