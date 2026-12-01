/*
 * test_script.c — детерминированная VM сценариев (ADR-0008): правки Lua (без float), песочница,
 * правила pairs/tostring/setmetatable, предел инструкций, «заморозка» окружения, целочисленная
 * математика bn.*, эталонный хэш сценария (одинаков на native и wasm).
 */
#include "bn_test.h"
#include <stdio.h>
#include <string.h>
#include "script/bn_vm.h"
#include "lua.h"

/* Эталон: при намеренном изменении — отдельным коммитом с записью в DEVLOG. */
#define BN_SCRIPT_FNV UINT64_C(0xb900ffc365887d70)

static bn_vm *g_vm;

static int bn_test_near(lua_Integer v, lua_Integer want, lua_Integer tol) { return v >= want - tol && v <= want + tol; }

static int run(const char *src) { return bn_vm_load(g_vm, "test", src, strlen(src)); }

static int fails_with(const char *src, const char *needle)
{
    const int rc = run(src);
    const int ok = rc != 0 && strstr(bn_vm_error(g_vm), needle) != NULL;
    if (!ok) printf("  expected error '%s' for: %s\n  got rc=%d '%s'\n", needle, src, rc, rc ? bn_vm_error(g_vm) : "");
    return ok;
}

static lua_Integer eval_int(const char *expr)
{
    char buf[512];
    snprintf(buf, sizeof buf, "_R = %s", expr);
    if (run(buf) != 0) { printf("  error in %s: %s\n", expr, bn_vm_error(g_vm)); return -12345; }
    lua_State *L = bn_vm_lua(g_vm);
    lua_getglobal(L, "_R");
    const lua_Integer v = lua_tointeger(L, -1);
    lua_pop(L, 1);
    return v;
}

static int eval_nil(const char *expr)
{
    char buf[512];
    snprintf(buf, sizeof buf, "_R = %s", expr);
    if (run(buf) != 0) return 0;
    lua_State *L = bn_vm_lua(g_vm);
    lua_getglobal(L, "_R");
    const int isnil = lua_isnil(L, -1);
    lua_pop(L, 1);
    return isnil;
}

static void test_no_float(void)
{
    BN_CHECK(fails_with("x = 1.5", "float numerals are not allowed"));
    BN_CHECK(fails_with("x = 1e3", "float numerals are not allowed"));
    BN_CHECK(fails_with("x = 0x1p4", "float numerals are not allowed"));
    BN_CHECK(fails_with("x = 7 / 2", "operator '/' is not allowed"));
    BN_CHECK(fails_with("x = 2 ^ 3", "operator '^' is not allowed"));
    BN_CHECK(eval_nil("tonumber('1.5')"));
    BN_CHECK(eval_nil("tonumber('1e2')"));
    BN_CHECK_EQ_I64(eval_int("tonumber('42')"), 42);
    BN_CHECK_EQ_I64(eval_int("tonumber('ff', 16)"), 255);
    /* без библиотеки string нет и неявного «строка → число» в арифметике (его делают её метаметоды) */
    BN_CHECK(fails_with("x = '10' + 1", "arithmetic on a string"));
    BN_CHECK(fails_with("x = '1.5' + 1", "arithmetic"));
    BN_CHECK(fails_with("x = 99999999999999999999", "malformed number"));   /* не влезает в 64 бита → не float */
    /* целые: перенос, деление вниз, остаток */
    BN_CHECK_EQ_I64(eval_int("0x7FFFFFFFFFFFFFFF + 1 == 0x8000000000000000 and 1 or 0"), 1);
    BN_CHECK_EQ_I64(eval_int("-7 // 2"), -4);
    BN_CHECK_EQ_I64(eval_int("-7 % 2"), 1);
    BN_CHECK(fails_with("x = 1 // 0", "divide by zero"));
}

static void test_sandbox(void)
{
    static const char *const absent[] = { "math", "io", "os", "debug", "string", "load", "dofile", "loadfile",
                                          "collectgarbage", "require", "package", "utf8", "coroutine", "rawset" };
    for (size_t i = 0; i < sizeof absent / sizeof absent[0]; ++i) {
        char e[64];
        snprintf(e, sizeof e, "%s", absent[i]);
        if (!eval_nil(e)) printf("  %s is available\n", absent[i]);
        BN_CHECK(eval_nil(e));
    }
    BN_CHECK(fails_with("local t = {} t[{}] = 1 for k in pairs(t) do end", "table key"));
    BN_CHECK(fails_with("local t = {} t[print] = 1 next(t)", "function key"));
    BN_CHECK_EQ_I64(eval_int("(function() local n = 0 for k, v in pairs({1, 2, a = 3, [true] = 4}) do n = n + 1 end return n end)()"), 4);
    BN_CHECK(run("s = tostring({}) .. '|' .. tostring(print) .. '|' .. tostring(12) .. '|' .. tostring(nil)") == 0);
    lua_State *L = bn_vm_lua(g_vm);
    lua_getglobal(L, "s");
    BN_CHECK(strcmp(lua_tostring(L, -1), "table|function|12|nil") == 0);
    lua_pop(L, 1);
    BN_CHECK(fails_with("setmetatable({}, { __gc = function() end })", "__gc"));
    BN_CHECK(fails_with("setmetatable({}, { __mode = 'k' })", "__mode"));
    BN_CHECK(run("local t = setmetatable({}, { __index = function() return 7 end }) _R = t.x") == 0);
    BN_CHECK(fails_with("while true do end", "instruction limit"));
    /* table.sort детерминирован: тот же результат при любом запуске */
    BN_CHECK_EQ_I64(eval_int("(function() local t = {} for i = 1, 500 do t[i] = (i * 7919) % 1009 end "
                             "table.sort(t, function(a, b) return a > b end) return t[1] * 1000000 + t[250] * 1000 + t[500] end)()"),
                    1006 * 1000000 + 505 * 1000 + 1);   /* посчитано отдельно */
}

static void test_math(void)
{
    BN_CHECK_EQ_I64(eval_int("bn.div(-7, 2)"), -3);
    BN_CHECK_EQ_I64(eval_int("bn.mod(-7, 2)"), -1);
    BN_CHECK_EQ_I64(eval_int("bn.sar(-8, 1)"), -4);
    BN_CHECK_EQ_I64(eval_int("bn.sar(-7, 1)"), -4);
    BN_CHECK_EQ_I64(eval_int("(-8 >> 1) > 0 and 1 or 0"), 1);      /* в Lua >> логический — поэтому bn.sar */
    BN_CHECK_EQ_I64(eval_int("bn.muldiv(0x100000000, 0x100000000, 0x10000)"), (lua_Integer)1 << 48);
    BN_CHECK_EQ_I64(eval_int("bn.isqrt(1000000)"), 1000);
    BN_CHECK_EQ_I64(eval_int("bn.sin(0x40000000)"), (lua_Integer)1 << 30);
    BN_CHECK(bn_test_near(eval_int("bn.atan2(0, -5)"), 0x80000000, 16));    /* CORDIC: ±несколько BAM */
    BN_CHECK_EQ_I64(eval_int("bn.ang(0xFFFFFFFF + 2)"), 1);
    BN_CHECK_EQ_I64(eval_int("bn.i32(0x80000000)"), -2147483648LL);
    BN_CHECK_EQ_I64(eval_int("bn.build(512)"), 0x40000000);
    BN_CHECK_EQ_I64(eval_int("bn.clamp(500, 0, 100) + bn.abs(-3) + bn.min(2, 9) + bn.max(2, 9)"), 100 + 3 + 2 + 9);
    BN_CHECK(fails_with("x = bn.div(1, 0)", "division by zero"));
}

static void test_freeze(void)
{
    bn_vm *vm = bn_vm_create();
    BN_CHECK(vm != NULL);
    static const char defs[] =
        "CONFIG = { speed = 10, names = { 'a', 'b' } }\n"
        "local hits = 0\n"
        "function stateless(x) local t = { x } return t[1] * CONFIG.speed end\n"
        "function cheat(x) CONFIG.speed = CONFIG.speed + x return CONFIG.speed end\n"
        "function hidden() hits = hits + 1 return hits end\n"
        "function newglobal() leak = 1 end\n";
    BN_CHECK(bn_vm_load(vm, "defs", defs, sizeof defs - 1) == 0);
    bn_vm_freeze(vm);
    lua_State *L = bn_vm_lua(vm);
    BN_CHECK_EQ_I64(bn_vm_check(vm), 0);
    lua_getglobal(L, "stateless"); lua_pushinteger(L, 4);
    BN_CHECK(bn_vm_call(vm, 1, 1) == 0);
    BN_CHECK_EQ_I64(lua_tointeger(L, -1), 40);
    lua_pop(L, 1);
    BN_CHECK_EQ_I64(bn_vm_check(vm), 0);                        /* временные таблицы — не состояние */
    lua_getglobal(L, "newglobal");
    BN_CHECK(bn_vm_call(vm, 0, 0) != 0);
    BN_CHECK(strstr(bn_vm_error(vm), "after load") != NULL);
    lua_getglobal(L, "hidden");
    BN_CHECK(bn_vm_call(vm, 0, 1) == 0);
    lua_pop(L, 1);
    BN_CHECK_EQ_I64(bn_vm_check(vm), -1);                       /* состояние в замыкании замечено */
    bn_vm_destroy(vm);

    vm = bn_vm_create();
    BN_CHECK(bn_vm_load(vm, "defs", defs, sizeof defs - 1) == 0);
    bn_vm_freeze(vm);
    L = bn_vm_lua(vm);
    lua_getglobal(L, "cheat"); lua_pushinteger(L, 1);
    BN_CHECK(bn_vm_call(vm, 1, 1) == 0);
    lua_pop(L, 1);
    BN_CHECK_EQ_I64(bn_vm_check(vm), -1);                       /* изменение глобальной таблицы замечено */
    BN_CHECK(bn_vm_load(vm, "more", "x = 1", 5) != 0);         /* после заморозки — только новая VM */
    bn_vm_destroy(vm);
}

/* Эталон: строковые ключи (порядок обхода зависит от зерна хэша), сортировка, математика. */
static void test_golden(void)
{
    static const char src[] =
        "local h = 1469598103934665603\n"
        "local function mix(v) h = ((h ~ v) * 1099511628211) end\n"
        "local t = {}\n"
        "for i = 1, 300 do t['key' .. i] = i * 31 end\n"
        "for k, v in pairs(t) do mix(#k) mix(v) end\n"
        "local a = {}\n"
        "for i = 1, 400 do a[i] = bn.muldiv(i * 104729, 7, 13) % 977 end\n"
        "table.sort(a)\n"
        "for i = 1, #a, 7 do mix(a[i]) end\n"
        "for i = 0, 63 do local ang = i * 0x4000000 mix(bn.sin(ang)) mix(bn.atan2(bn.sin(ang), bn.cos(ang))) end\n"
        "mix(bn.isqrt(123456789123)) mix(bn.sar(-123456789, 7)) mix(-123456789 // 7)\n"
        "_R = h\n";
    bn_vm *vm = bn_vm_create();
    BN_CHECK(bn_vm_load(vm, "golden", src, sizeof src - 1) == 0);
    lua_State *L = bn_vm_lua(vm);
    lua_getglobal(L, "_R");
    const uint64_t h = (uint64_t)lua_tointeger(L, -1);
    lua_pop(L, 1);
    printf("script golden FNV=0x%016llx, VM memory %u KB\n", (unsigned long long)h, (unsigned)(bn_vm_memory(vm) >> 10));
    BN_CHECK_EQ_U64(h, BN_SCRIPT_FNV);
    bn_vm_destroy(vm);
}

int main(void)
{
    g_vm = bn_vm_create();
    BN_CHECK(g_vm != NULL);
    if (!g_vm) BN_TEST_MAIN_END();
    BN_RUN(test_no_float);
    BN_RUN(test_sandbox);
    BN_RUN(test_math);
    bn_vm_destroy(g_vm);
    BN_RUN(test_freeze);
    BN_RUN(test_golden);
    BN_TEST_MAIN_END();
}
