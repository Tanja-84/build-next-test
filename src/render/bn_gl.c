#include "bn_gl.h"
#include <string.h>

#if defined(__EMSCRIPTEN__)

int bn_gl_load(bn_gl_getproc_fn getproc, const char **missing)
{
    (void)getproc;
    if (missing) *missing = 0;
    return 1;
}

#else

#define BN_GL_DEFINE(ret, name, args) bn_pfn_##name bn_##name = 0;
BN_GL_FUNCS(BN_GL_DEFINE)
#undef BN_GL_DEFINE

int bn_gl_load(bn_gl_getproc_fn getproc, const char **missing)
{
    if (missing) *missing = 0;
    /* Преобразование void* → указатель на функцию не входит в ISO C, но поддерживается
     * всеми целевыми платформами (POSIX dlsym и WGL требуют того же). memcpy избавляет
     * от предупреждения -Wpedantic. */
#define BN_GL_LOAD(ret, name, args) \
    { void *p_ = getproc(#name); \
      if (!p_) { if (missing) *missing = #name; return 0; } \
      memcpy(&bn_##name, &p_, sizeof p_); }
    BN_GL_FUNCS(BN_GL_LOAD)
#undef BN_GL_LOAD
    return 1;
}

#endif
