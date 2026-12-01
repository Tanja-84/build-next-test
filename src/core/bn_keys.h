/*
 * bn_keys.h — коды клавиш редактора (M7) и модификаторы. Общие для платформы (plat_sdl.c
 * переводит в них коды ОС и браузера) и интерфейса редактора (editor/bn_edui.h). Имена для
 * журнала действий — bn_ui_key_name().
 */
#ifndef BN_KEYS_H
#define BN_KEYS_H

enum {
    BN_K_NONE = 0,
    BN_K_A = 1, BN_K_Z = 26,                 /* A..Z — подряд */
    BN_K_0 = 27, BN_K_9 = 36,                /* 0..9 — подряд */
    BN_K_SPACE = 40, BN_K_ENTER, BN_K_ESC, BN_K_TAB, BN_K_BACKSPACE, BN_K_DELETE, BN_K_INSERT,
    BN_K_LEFT, BN_K_RIGHT, BN_K_UP, BN_K_DOWN, BN_K_PGUP, BN_K_PGDN, BN_K_HOME, BN_K_END,
    BN_K_PLUS, BN_K_MINUS, BN_K_COMMA, BN_K_PERIOD, BN_K_SLASH, BN_K_LBRACKET, BN_K_RBRACKET,
    BN_K_SEMICOLON, BN_K_QUOTE,
    BN_K_F1, BN_K_F2, BN_K_F3, BN_K_F4, BN_K_F5, BN_K_F6, BN_K_F7, BN_K_F8, BN_K_F9, BN_K_F10,
    BN_K_COUNT
};

#define BN_KM_CTRL  1u      /* на macOS — и Cmd */
#define BN_KM_SHIFT 2u
#define BN_KM_ALT   4u

#endif /* BN_KEYS_H */
