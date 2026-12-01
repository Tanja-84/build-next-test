/*
 * mods.h — моды приложения (M6): каталог с манифестом mod.txt — сценарии Lua, пакеты тайлов
 * BNTILES, карта. Движок не пересобирается: всё читается при запуске (--mod DIR, в браузере
 * ?mod=NAME — оболочка скачивает файлы мода в виртуальную ФС) и по F5 в режиме разработки.
 *
 * mod.txt — строки «ключ значение», # — комментарий:
 *   name Strider              имя для журнала
 *   script strider.lua        сценарий (по порядку, после встроенных game/scripts)
 *   tiles strider.bntiles     пакет тайлов (по порядку, поверх встроенного набора)
 *   map strider_slice.bnmap   карта по умолчанию (если не задана --map/--testmap)
 *   voxel 15 barrel.kvx       воксельная модель тайла 15 (M9.6, ADR-0014): KVX или MagicaVoxel .vox
 * Имена файлов — внутри каталога мода (без «..» и абсолютных путей).
 */
#ifndef BN_MODS_H
#define BN_MODS_H

#include <stddef.h>
#include <stdint.h>
#include "render/sw8/sw8_tiles.h"
#include "render/sw8/sw8_vox.h"
#include "sim/bn_scripts.h"

#define BN_MOD_FILES 16

typedef struct {
    char    dir[512];
    char    name[64];
    int32_t nscripts, ntiles;
    char    scripts[BN_MOD_FILES][128];
    char    tiles[BN_MOD_FILES][128];
    char    map[128];
    int32_t nvox;                          /* M9.6: модели вокселей — тайл и файл */
    int32_t vox_tile[BN_MOD_FILES];
    char    vox_file[BN_MOD_FILES][128];
} bn_mod;

/* Прочитать DIR/mod.txt. 0 — успех. */
int  bn_mod_open(bn_mod *m, const char *dir, char *err, size_t errlen);
void bn_mod_path(const bn_mod *m, const char *file, char *out, size_t cap);
/* Набор сценариев: встроенные (или те же файлы из scripts_dir — разработка, F5) + сценарии
 * мода (m — NULL: без мода). NULL — ошибка, текст в err. */
bn_scripts *bn_mod_load_scripts(const bn_mod *m, const char *scripts_dir, char *err, size_t errlen);
/* Пакеты тайлов мода поверх набора. 0 — успех. */
int  bn_mod_load_tiles(const bn_mod *m, bn_tileset *ts, char *err, size_t errlen);
/* Модели вокселей мода — в набор и к своим тайлам (поверх встроенных). 0 — успех. */
int  bn_mod_load_voxels(const bn_mod *m, bn_voxset *vs, const bn_palette *pal, char *err, size_t errlen);

#endif /* BN_MODS_H */
