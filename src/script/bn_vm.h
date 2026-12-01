/*
 * bn_vm.h — детерминированная VM сценариев (ADR-0008): Lua 5.4 в целочисленном режиме.
 *
 * Песочница: только библиотеки base (без load, dofile, collectgarbage) и table; pairs/next —
 * только по ключам-целым, строкам и логическим; tostring без адресов; setmetatable без
 * __gc и __mode; предел инструкций на вызов и предел памяти. Числа с плавающей точкой
 * создать нельзя (правки Lua — third_party/lua-5.4.7/README.BN.md).
 *
 * Сценарии без собственного состояния: после загрузки (bn_vm_freeze) запись в глобальные
 * таблицы — ошибка, а bn_vm_check сравнивает хэш всего окружения (глобальные таблицы, их
 * метатаблицы, замыкания и их upvalue) с хэшем при заморозке. Состояние игры живёт только в
 * данных движка.
 *
 * Целочисленная математика движка — таблица `bn` (bn.div, bn.sar, bn.muldiv, bn.isqrt,
 * bn.sin, bn.cos, bn.atan2, bn.ang, …); игра добавляет туда свои функции (bn_vm_register).
 */
#ifndef BN_VM_H
#define BN_VM_H

#include <stddef.h>
#include <stdint.h>

struct lua_State;
typedef struct bn_vm bn_vm;
typedef int (*bn_vm_cfunc)(struct lua_State *L);
typedef void (*bn_vm_log_fn)(void *ud, const char *msg);

#define BN_VM_MEM_LIMIT   (64u << 20)        /* байт */
#define BN_VM_STEP_LIMIT  2000000u           /* инструкций Lua на один вызов */

bn_vm      *bn_vm_create(void);
void        bn_vm_destroy(bn_vm *vm);
struct lua_State *bn_vm_lua(bn_vm *vm);
void        bn_vm_set_log(bn_vm *vm, bn_vm_log_fn fn, void *ud);
void        bn_vm_log(bn_vm *vm, const char *msg);          /* как print из сценария */
/* Указатель хозяина VM (связка с игрой) — доступен функциям движка через bn_vm_user(L). */
void        bn_vm_set_user(bn_vm *vm, void *user);
void       *bn_vm_user(struct lua_State *L);
bn_vm      *bn_vm_of(struct lua_State *L);
/* Сохранить значение с вершины стека (снимается) как «корень» окружения: хуки и описания,
 * которые держит движок. Корни входят в хэш окружения. Возвращает ссылку > 0. */
int         bn_vm_ref(bn_vm *vm);
void        bn_vm_push_ref(bn_vm *vm, int ref);

/* Добавить функцию в таблицу `bn` (до заморозки). */
void        bn_vm_register(bn_vm *vm, const char *name, bn_vm_cfunc fn);
/* Выполнить фрагмент (текст Lua; двоичные фрагменты запрещены). 0 — успех. */
int         bn_vm_load(bn_vm *vm, const char *name, const char *src, size_t len);
/* Вызов с защитой и пределом инструкций: функция и nargs аргументов уже на стеке. 0 — успех;
 * при ошибке на стеке ничего не остаётся, текст — bn_vm_error. Вложенный вызов (функция движка,
 * вызванная из сценария, снова зовёт сценарий) идёт в счёт предела внешнего. */
int         bn_vm_call(bn_vm *vm, int nargs, int nresults);
const char *bn_vm_error(const bn_vm *vm);

/* Заморозить окружение после загрузки всех сценариев и запомнить его хэш. */
void        bn_vm_freeze(bn_vm *vm);
int         bn_vm_frozen(const bn_vm *vm);
/* Хэш окружения (только в пределах процесса: функции различаются по адресу). */
uint64_t    bn_vm_env_hash(bn_vm *vm);
/* 0 — окружение не изменилось с заморозки; −1 — сценарий сохранил состояние (ошибка). */
int         bn_vm_check(bn_vm *vm);
size_t      bn_vm_memory(const bn_vm *vm);

#endif /* BN_VM_H */
