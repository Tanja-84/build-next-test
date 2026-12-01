/*
 * vm.c — детерминированная VM сценариев (см. bn_vm.h, ADR-0008).
 * Код целочисленный (проверяется sim_purity); значения в Lua — только целые.
 */
#include "bn_vm.h"
#include "core/bn_angle.h"
#include "core/bn_fixed.h"
#include "core/bn_hash.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct bn_vm {
    lua_State   *L;
    size_t       mem;
    uint32_t     steps;
    int          depth;          /* вложенность bn_vm_call: предел инструкций — на внешний вызов */
    int          frozen;
    int          nroots;         /* корни окружения (bn_vm_ref): таблица в реестре */
    void        *user;
    uint64_t     env_hash;
    bn_vm_log_fn log;
    void        *log_ud;
    char         err[384];
};

#define STEP_CHUNK 1000

static bn_vm *vm_of(lua_State *L) { return *(bn_vm **)lua_getextraspace(L); }

static const char k_roots_key = 0;   /* адрес — ключ таблицы корней в реестре */

static void *vm_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    bn_vm *vm = (bn_vm *)ud;
    if (!ptr) osize = 0;
    if (nsize == 0) { free(ptr); vm->mem -= osize; return NULL; }
    if (vm->mem - osize + nsize > BN_VM_MEM_LIMIT) return NULL;
    void *p = realloc(ptr, nsize);
    if (p) vm->mem = vm->mem - osize + nsize;
    return p;
}

static void step_hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    bn_vm *vm = vm_of(L);
    vm->steps += STEP_CHUNK;
    if (vm->steps <= BN_VM_STEP_LIMIT) return;
    luaL_where(L, 0);                        /* в хуке уровень 0 — выполняемая функция сценария */
    lua_pushfstring(L, "instruction limit exceeded (%d per call, ADR-0008)", (int)BN_VM_STEP_LIMIT);
    lua_concat(L, 2);
    lua_error(L);
}

/* ---- песочница: замены функций base ---- */

static int is_det_key(int t) { return t == LUA_TNUMBER || t == LUA_TSTRING || t == LUA_TBOOLEAN; }

/* next по таблице без метаметодов; ключи — только целые, строки, логические */
static int sb_next(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 2);
    if (lua_next(L, 1)) {
        if (!is_det_key(lua_type(L, -2)))
            return luaL_error(L, "pairs/next over a table with a %s key: iteration order would depend on addresses (ADR-0008)",
                              luaL_typename(L, -2));
        return 2;
    }
    lua_pushnil(L);
    return 1;
}

static int sb_pairs(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_pushcfunction(L, sb_next);
    lua_pushvalue(L, 1);
    lua_pushnil(L);
    return 3;
}

static int sb_tostring(lua_State *L)
{
    luaL_checkany(L, 1);
    switch (lua_type(L, 1)) {
    case LUA_TNIL: case LUA_TBOOLEAN: case LUA_TNUMBER: case LUA_TSTRING:
        luaL_tolstring(L, 1, NULL);
        return 1;
    default:
        lua_pushstring(L, luaL_typename(L, 1));   /* без адреса */
        return 1;
    }
}

static int sb_setmetatable(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        static const char *const banned[] = { "__gc", "__mode", "__close" };
        for (size_t i = 0; i < sizeof banned / sizeof banned[0]; ++i) {
            const int t = lua_getfield(L, 2, banned[i]);
            lua_pop(L, 1);
            if (t != LUA_TNIL) return luaL_error(L, "metamethod %s is not allowed: garbage collection must not affect the game (ADR-0008)", banned[i]);
        }
    }
    lua_settop(L, 2);
    lua_setmetatable(L, 1);
    return 1;
}

static int sb_print(lua_State *L)
{
    bn_vm *vm = vm_of(L);
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    const int n = lua_gettop(L);
    for (int i = 1; i <= n; ++i) {
        lua_pushcfunction(L, sb_tostring);
        lua_pushvalue(L, i);
        lua_call(L, 1, 1);
        luaL_addvalue(&b);
        if (i < n) luaL_addchar(&b, ' ');
    }
    luaL_pushresult(&b);
    bn_vm_log(vm, lua_tostring(L, -1));
    return 0;
}

void bn_vm_log(bn_vm *vm, const char *msg)
{
    if (vm->log) vm->log(vm->log_ud, msg);
    else printf("[lua] %s\n", msg);
}

static int frozen_newindex(lua_State *L)
{
    return luaL_error(L, "assignment to global '%s' after load: scripts keep no state of their own (ADR-0008)",
                      lua_isstring(L, 2) ? lua_tostring(L, 2) : "?");
}

/* ---- целочисленная математика bn.* ---- */

static lua_Integer argi(lua_State *L, int i) { return luaL_checkinteger(L, i); }

static int m_div(lua_State *L)
{
    const lua_Integer a = argi(L, 1), b = argi(L, 2);
    if (b == 0) return luaL_error(L, "bn.div: division by zero");
    if (b == -1) { lua_pushinteger(L, (lua_Integer)(0u - (lua_Unsigned)a)); return 1; }
    lua_pushinteger(L, a / b);                                  /* к нулю, как в C */
    return 1;
}

static int m_mod(lua_State *L)
{
    const lua_Integer a = argi(L, 1), b = argi(L, 2);
    if (b == 0) return luaL_error(L, "bn.mod: division by zero");
    lua_pushinteger(L, b == -1 ? 0 : a % b);                    /* знак делимого, как в C */
    return 1;
}

static int m_sar(lua_State *L)
{
    const lua_Integer v = argi(L, 1), n = argi(L, 2);
    if (n <= 0) { lua_pushinteger(L, v); return 1; }
    if (n >= 63) { lua_pushinteger(L, v < 0 ? -1 : 0); return 1; }
    /* арифметический сдвиг вправо без зависимости от реализации: через деление вниз */
    const lua_Integer d = (lua_Integer)1 << n;
    lua_Integer q = v / d;
    if (v % d != 0 && v < 0) q -= 1;
    lua_pushinteger(L, q);
    return 1;
}

static int m_shl(lua_State *L)
{
    lua_pushinteger(L, (lua_Integer)((lua_Unsigned)argi(L, 1) << (argi(L, 2) & 63)));
    return 1;
}

static int m_muldiv(lua_State *L)
{
    const lua_Integer c = argi(L, 3);
    if (c == 0) return luaL_error(L, "bn.muldiv: division by zero");
    lua_pushinteger(L, (lua_Integer)bn_muldiv64((int64_t)argi(L, 1), (int64_t)argi(L, 2), (int64_t)c));
    return 1;
}

static int m_isqrt(lua_State *L)
{
    const lua_Integer v = argi(L, 1);
    lua_pushinteger(L, v <= 0 ? 0 : (lua_Integer)bn_isqrt64((uint64_t)v));
    return 1;
}

static int m_sin(lua_State *L) { lua_pushinteger(L, bn_sin_lerp((bn_angle)argi(L, 1))); return 1; }
static int m_cos(lua_State *L) { lua_pushinteger(L, bn_cos_lerp((bn_angle)argi(L, 1))); return 1; }
static int m_atan2(lua_State *L) { lua_pushinteger(L, (lua_Integer)bn_atan2((int64_t)argi(L, 1), (int64_t)argi(L, 2))); return 1; }
static int m_ang(lua_State *L) { lua_pushinteger(L, (lua_Integer)(uint32_t)argi(L, 1)); return 1; }
static int m_angdiff(lua_State *L) { lua_pushinteger(L, bn_angle_diff((bn_angle)argi(L, 1), (bn_angle)argi(L, 2))); return 1; }
static int m_i32(lua_State *L) { lua_pushinteger(L, (lua_Integer)(int32_t)(uint32_t)argi(L, 1)); return 1; }
static int m_build(lua_State *L) { lua_pushinteger(L, (lua_Integer)bn_angle_from_build((int32_t)argi(L, 1))); return 1; }

static int m_clamp(lua_State *L)
{
    lua_Integer v = argi(L, 1);
    const lua_Integer lo = argi(L, 2), hi = argi(L, 3);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    lua_pushinteger(L, v);
    return 1;
}

static int m_abs(lua_State *L)
{
    const lua_Integer v = argi(L, 1);
    lua_pushinteger(L, v < 0 ? (lua_Integer)(0u - (lua_Unsigned)v) : v);
    return 1;
}

static int m_min(lua_State *L) { const lua_Integer a = argi(L, 1), b = argi(L, 2); lua_pushinteger(L, a < b ? a : b); return 1; }
static int m_max(lua_State *L) { const lua_Integer a = argi(L, 1), b = argi(L, 2); lua_pushinteger(L, a > b ? a : b); return 1; }

static const luaL_Reg k_math[] = {
    { "div", m_div }, { "mod", m_mod }, { "sar", m_sar }, { "shl", m_shl }, { "muldiv", m_muldiv },
    { "isqrt", m_isqrt }, { "sin", m_sin }, { "cos", m_cos }, { "atan2", m_atan2 }, { "ang", m_ang },
    { "angdiff", m_angdiff }, { "i32", m_i32 }, { "build", m_build }, { "clamp", m_clamp },
    { "abs", m_abs }, { "min", m_min }, { "max", m_max }, { NULL, NULL }
};

/* ---- жизненный цикл ---- */

bn_vm *bn_vm_create(void)
{
    bn_vm *vm = (bn_vm *)calloc(1, sizeof *vm);
    if (!vm) return NULL;
    vm->L = lua_newstate(vm_alloc, vm);
    if (!vm->L) { free(vm); return NULL; }
    lua_State *L = vm->L;
    *(bn_vm **)lua_getextraspace(L) = vm;
    luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(L, 1);
    /* убрать опасное и недетерминированное */
    static const char *const removed[] = { "dofile", "loadfile", "load", "collectgarbage", "warn", "rawset", "xpcall" };
    for (size_t i = 0; i < sizeof removed / sizeof removed[0]; ++i) { lua_pushnil(L); lua_setglobal(L, removed[i]); }
    lua_pushcfunction(L, sb_next);        lua_setglobal(L, "next");
    lua_pushcfunction(L, sb_pairs);       lua_setglobal(L, "pairs");
    lua_pushcfunction(L, sb_tostring);    lua_setglobal(L, "tostring");
    lua_pushcfunction(L, sb_setmetatable); lua_setglobal(L, "setmetatable");
    lua_pushcfunction(L, sb_print);       lua_setglobal(L, "print");
    luaL_newlib(L, k_math);
    lua_setglobal(L, "bn");
    lua_newtable(L);
    lua_rawsetp(L, LUA_REGISTRYINDEX, &k_roots_key);
    lua_sethook(L, step_hook, LUA_MASKCOUNT, STEP_CHUNK);
    return vm;
}

void bn_vm_destroy(bn_vm *vm)
{
    if (!vm) return;
    lua_close(vm->L);
    free(vm);
}

lua_State *bn_vm_lua(bn_vm *vm) { return vm->L; }
void bn_vm_set_user(bn_vm *vm, void *user) { vm->user = user; }
void *bn_vm_user(struct lua_State *L) { return vm_of(L)->user; }
bn_vm *bn_vm_of(struct lua_State *L) { return vm_of(L); }

int bn_vm_ref(bn_vm *vm)
{
    lua_State *L = vm->L;
    lua_rawgetp(L, LUA_REGISTRYINDEX, &k_roots_key);
    lua_insert(L, -2);
    lua_rawseti(L, -2, ++vm->nroots);
    lua_pop(L, 1);
    return vm->nroots;
}

void bn_vm_push_ref(bn_vm *vm, int ref)
{
    lua_State *L = vm->L;
    lua_rawgetp(L, LUA_REGISTRYINDEX, &k_roots_key);
    lua_rawgeti(L, -1, ref);
    lua_remove(L, -2);
}

void bn_vm_set_log(bn_vm *vm, bn_vm_log_fn fn, void *ud)
{
    vm->log = fn;
    vm->log_ud = ud;
}

void bn_vm_register(bn_vm *vm, const char *name, bn_vm_cfunc fn)
{
    lua_State *L = vm->L;
    lua_getglobal(L, "bn");
    lua_pushcfunction(L, fn);
    lua_setfield(L, -2, name);
    lua_pop(L, 1);
}

static void set_error(bn_vm *vm)
{
    const char *m = lua_tostring(vm->L, -1);
    snprintf(vm->err, sizeof vm->err, "%s", m ? m : "(error object is not a string)");
    lua_pop(vm->L, 1);
}

int bn_vm_call(bn_vm *vm, int nargs, int nresults)
{
    if (vm->depth++ == 0) vm->steps = 0;       /* вложенный вызов (хук из службы) — в счёт внешнего */
    const int rc = lua_pcall(vm->L, nargs, nresults, 0);
    vm->depth--;
    if (rc != LUA_OK) { set_error(vm); return -1; }
    return 0;
}

int bn_vm_load(bn_vm *vm, const char *name, const char *src, size_t len)
{
    if (vm->frozen) { snprintf(vm->err, sizeof vm->err, "%s: VM is frozen, reload into a new VM", name); return -1; }
    char chunk[128];
    snprintf(chunk, sizeof chunk, "@%s", name);   /* сообщения об ошибках: «имя:строка:» */
    if (luaL_loadbufferx(vm->L, src, len, chunk, "t") != LUA_OK) { set_error(vm); return -1; }
    return bn_vm_call(vm, 0, 0);
}

const char *bn_vm_error(const bn_vm *vm) { return vm->err; }
size_t bn_vm_memory(const bn_vm *vm) { return vm->mem; }
int bn_vm_frozen(const bn_vm *vm) { return vm->frozen; }

/* ---- хэш окружения ---- */

typedef struct { int type; lua_Integer i; const char *s; size_t n; const void *p; } key_t_;

static int key_cmp(const void *a, const void *b)
{
    const key_t_ *x = (const key_t_ *)a, *y = (const key_t_ *)b;
    if (x->type != y->type) return x->type < y->type ? -1 : 1;
    switch (x->type) {
    case LUA_TNUMBER: case LUA_TBOOLEAN: return x->i < y->i ? -1 : (x->i > y->i);
    case LUA_TSTRING: {
        const size_t n = x->n < y->n ? x->n : y->n;
        const int c = memcmp(x->s, y->s, n);
        return c ? c : (x->n < y->n ? -1 : (x->n > y->n));
    }
    default: return x->p < y->p ? -1 : (x->p > y->p);
    }
}

static uint64_t hash_value(lua_State *L, int idx, uint64_t h, int depth);

/* таблица посещённых — во временной таблице на позиции vis */
static uint64_t hash_table(lua_State *L, int idx, uint64_t h, int depth)
{
    idx = lua_absindex(L, idx);
    lua_pushvalue(L, idx);
    if (lua_rawget(L, 1) != LUA_TNIL) { lua_pop(L, 1); return bn_hash_u64(h, (uint64_t)(uintptr_t)lua_topointer(L, idx)); }
    lua_pop(L, 1);
    lua_pushvalue(L, idx);
    lua_pushboolean(L, 1);
    lua_rawset(L, 1);
    /* ключи — в массив, сортировка: обход не зависит от внутреннего расположения таблицы */
    size_t n = 0, cap = 16;
    key_t_ *keys = (key_t_ *)malloc(cap * sizeof *keys);
    lua_pushnil(L);
    while (keys && lua_next(L, idx)) {
        lua_pop(L, 1);
        if (n == cap) { cap *= 2; key_t_ *nk = (key_t_ *)realloc(keys, cap * sizeof *keys); if (!nk) { free(keys); keys = NULL; break; } keys = nk; }
        key_t_ *k = &keys[n++];
        memset(k, 0, sizeof *k);
        k->type = lua_type(L, -1);
        if (k->type == LUA_TNUMBER) k->i = lua_tointeger(L, -1);
        else if (k->type == LUA_TBOOLEAN) k->i = lua_toboolean(L, -1);
        else if (k->type == LUA_TSTRING) k->s = lua_tolstring(L, -1, &k->n);
        else k->p = lua_topointer(L, -1);
    }
    if (!keys) return h;
    qsort(keys, n, sizeof *keys, key_cmp);
    h = bn_hash_u32(h, (uint32_t)n);
    for (size_t i = 0; i < n; ++i) {
        const key_t_ *k = &keys[i];
        /* ключ на стек заново (строки живы: таблица держит их) */
        switch (k->type) {
        case LUA_TNUMBER: lua_pushinteger(L, k->i); break;
        case LUA_TBOOLEAN: lua_pushboolean(L, (int)k->i); break;
        case LUA_TSTRING: lua_pushlstring(L, k->s, k->n); break;
        default: {
            /* ключ-объект: найти его снова обходом (редко) */
            lua_pushnil(L);
            while (lua_next(L, idx)) { lua_pop(L, 1); if (lua_topointer(L, -1) == k->p) break; }
            break;
        }
        }
        h = hash_value(L, -1, h, depth + 1);
        lua_pushvalue(L, -1);
        lua_rawget(L, idx);
        h = hash_value(L, -1, h, depth + 1);
        lua_pop(L, 2);
    }
    free(keys);
    if (lua_getmetatable(L, idx)) { h = hash_value(L, -1, h, depth + 1); lua_pop(L, 1); }
    return h;
}

static uint64_t hash_value(lua_State *L, int idx, uint64_t h, int depth)
{
    idx = lua_absindex(L, idx);
    const int t = lua_type(L, idx);
    h = bn_hash_u32(h, (uint32_t)t);
    if (depth > 64) return h;
    switch (t) {
    case LUA_TBOOLEAN: return bn_hash_u32(h, (uint32_t)lua_toboolean(L, idx));
    case LUA_TNUMBER: return bn_hash_u64(h, (uint64_t)lua_tointeger(L, idx));
    case LUA_TSTRING: { size_t n; const char *s = lua_tolstring(L, idx, &n); return bn_hash_bytes(h, s, n); }
    case LUA_TTABLE: return hash_table(L, idx, h, depth);
    case LUA_TFUNCTION: {
        h = bn_hash_u64(h, (uint64_t)(uintptr_t)lua_topointer(L, idx));
        for (int u = 1; u <= 255; ++u) {
            if (!lua_getupvalue(L, idx, u)) break;
            h = hash_value(L, -1, h, depth + 1);
            lua_pop(L, 1);
        }
        return h;
    }
    default: return bn_hash_u64(h, (uint64_t)(uintptr_t)lua_topointer(L, idx));
    }
}

uint64_t bn_vm_env_hash(bn_vm *vm)
{
    lua_State *L = vm->L;
    const int top = lua_gettop(L);
    lua_newtable(L);                   /* посещённые — на позиции 1 относительно нашего кадра */
    lua_insert(L, 1);
    lua_pushglobaltable(L);
    uint64_t h = hash_value(L, -1, BN_HASH_INIT, 0);
    lua_pop(L, 1);
    lua_rawgetp(L, LUA_REGISTRYINDEX, &k_roots_key);   /* описания и хуки, зарегистрированные движком */
    h = hash_value(L, -1, h, 0);
    lua_pop(L, 1);
    lua_remove(L, 1);
    lua_settop(L, top);
    return h;
}

void bn_vm_freeze(bn_vm *vm)
{
    lua_State *L = vm->L;
    lua_pushglobaltable(L);
    lua_newtable(L);
    lua_pushcfunction(L, frozen_newindex);
    lua_setfield(L, -2, "__newindex");
    lua_pushliteral(L, "frozen");                      /* getmetatable(_G) не отдаёт настоящую метатаблицу */
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
    vm->frozen = 1;
    vm->env_hash = bn_vm_env_hash(vm);
}

int bn_vm_check(bn_vm *vm)
{
    return (!vm->frozen || bn_vm_env_hash(vm) == vm->env_hash) ? 0 : -1;
}
