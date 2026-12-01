/*
 * mods.c — моды приложения (см. mods.h).
 */
#include "mods.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *read_all(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 1 << 16, n = 0;
    uint8_t *buf = (uint8_t *)malloc(cap + 1);
    while (buf) {
        n += fread(buf + n, 1, cap - n, f);
        if (n < cap) break;
        cap *= 2;
        uint8_t *nb = (uint8_t *)realloc(buf, cap + 1);
        if (!nb) { free(buf); buf = NULL; }
        else buf = nb;
    }
    fclose(f);
    if (buf) { buf[n] = 0; *size = n; }
    return buf;
}

static int safe_name(const char *s)
{
    return s[0] && s[0] != '/' && s[0] != '\\' && !strstr(s, "..") && !strchr(s, ':');
}

void bn_mod_path(const bn_mod *m, const char *file, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", m->dir, file);
}

int bn_mod_open(bn_mod *m, const char *dir, char *err, size_t errlen)
{
    memset(m, 0, sizeof *m);
    snprintf(m->dir, sizeof m->dir, "%s", dir);
    size_t n = strlen(m->dir);
    while (n > 1 && (m->dir[n - 1] == '/' || m->dir[n - 1] == '\\')) m->dir[--n] = '\0';
    char path[640];
    bn_mod_path(m, "mod.txt", path, sizeof path);
    size_t size = 0;
    char *text = (char *)read_all(path, &size);
    if (!text) { snprintf(err, errlen, "%s: cannot read", path); return -1; }
    int rc = 0, line = 0;
    for (char *p = text; *p && !rc;) {
        char *e = strchr(p, '\n');
        if (e) *e = '\0';
        ++line;
        char *hash = strchr(p, '#');
        if (hash) *hash = '\0';
        char key[32] = "", val[128] = "", val2[128] = "";
        const int got = sscanf(p, "%31s %127s %127s", key, val, val2);
        p = e ? e + 1 : p + strlen(p);
        if (got <= 0) continue;
        if (got < 2) { snprintf(err, errlen, "%s:%d: expected 'key value'", path, line); rc = -1; break; }
        if (strcmp(key, "name") == 0) { snprintf(m->name, sizeof m->name, "%.63s", val); continue; }
        if (strcmp(key, "voxel") == 0) {                 /* M9.6: voxel ТАЙЛ ФАЙЛ */
            char *end = NULL;
            const long t = strtol(val, &end, 10);
            if (got < 3 || !end || *end || t < 0 || t >= BN_VOX_TILES || !safe_name(val2) || m->nvox >= BN_MOD_FILES) {
                snprintf(err, errlen, "%s:%d: expected 'voxel TILE FILE' (tile 0..%d, file inside the mod)", path, line,
                         BN_VOX_TILES - 1);
                rc = -1;
                break;
            }
            m->vox_tile[m->nvox] = (int32_t)t;
            snprintf(m->vox_file[m->nvox++], 128, "%s", val2);
            continue;
        }
        if (!safe_name(val)) { snprintf(err, errlen, "%s:%d: '%s' must be a file inside the mod", path, line, val); rc = -1; break; }
        if (strcmp(key, "script") == 0 && m->nscripts < BN_MOD_FILES) snprintf(m->scripts[m->nscripts++], 128, "%s", val);
        else if (strcmp(key, "tiles") == 0 && m->ntiles < BN_MOD_FILES) snprintf(m->tiles[m->ntiles++], 128, "%s", val);
        else if (strcmp(key, "map") == 0) snprintf(m->map, sizeof m->map, "%s", val);
        else { snprintf(err, errlen, "%s:%d: unknown key '%s' (or too many files)", path, line, key); rc = -1; }
    }
    free(text);
    if (!rc && !m->name[0]) {
        const char *s = strrchr(m->dir, '/');
        snprintf(m->name, sizeof m->name, "%.63s", s ? s + 1 : m->dir);
    }
    return rc;
}

bn_scripts *bn_mod_load_scripts(const bn_mod *m, const char *scripts_dir, char *err, size_t errlen)
{
    int32_t nb = 0;
    const bn_script_src *builtin = bn_scripts_builtin_sources(&nb);
    bn_script_src src[2 * BN_MOD_FILES];
    char *bufs[2 * BN_MOD_FILES];
    int32_t n = 0, nbufs = 0, ok = 1;
    for (int32_t i = 0; i < nb && n < BN_MOD_FILES; ++i) {
        src[n] = builtin[i];
        if (scripts_dir) {                          /* разработка: те же файлы с диска */
            char path[640];
            size_t size = 0;
            snprintf(path, sizeof path, "%s/%s", scripts_dir, builtin[i].name);
            char *t = (char *)read_all(path, &size);
            if (!t) { snprintf(err, errlen, "%s: cannot read", path); ok = 0; break; }
            bufs[nbufs++] = t;
            src[n].src = t;
            src[n].len = size;
        }
        ++n;
    }
    for (int32_t i = 0; ok && m && i < m->nscripts; ++i) {
        char path[640];
        size_t size = 0;
        bn_mod_path(m, m->scripts[i], path, sizeof path);
        char *t = (char *)read_all(path, &size);
        if (!t) { snprintf(err, errlen, "%s: cannot read", path); ok = 0; break; }
        bufs[nbufs++] = t;
        src[n].name = m->scripts[i];
        src[n].src = t;
        src[n].len = size;
        ++n;
    }
    bn_scripts *sc = ok ? bn_scripts_load(src, n, err, errlen) : NULL;
    for (int32_t i = 0; i < nbufs; ++i) free(bufs[i]);
    return sc;
}

int bn_mod_load_tiles(const bn_mod *m, bn_tileset *ts, char *err, size_t errlen)
{
    for (int32_t i = 0; m && i < m->ntiles; ++i) {
        char path[640], e[256];
        size_t size = 0;
        bn_mod_path(m, m->tiles[i], path, sizeof path);
        uint8_t *d = read_all(path, &size);
        if (!d) { snprintf(err, errlen, "%s: cannot read", path); return -1; }
        const int rc = bn_tileset_load_pack(ts, d, size, e, sizeof e);
        free(d);
        if (rc) { snprintf(err, errlen, "%s: %s", path, e); return -1; }
    }
    return 0;
}

int bn_mod_load_voxels(const bn_mod *m, bn_voxset *vs, const bn_palette *pal, char *err, size_t errlen)
{
    for (int32_t i = 0; m && i < m->nvox; ++i) {
        char path[640], e[256];
        size_t size = 0;
        bn_mod_path(m, m->vox_file[i], path, sizeof path);
        uint8_t *d = read_all(path, &size);
        if (!d) { snprintf(err, errlen, "%s: cannot read", path); return -1; }
        bn_voxmodel vm;
        const int rc = bn_vox_read(d, size, pal, &vm, e, sizeof e);
        free(d);
        if (rc) { snprintf(err, errlen, "%s: %s", path, e); return -1; }
        const int32_t k = bn_voxset_add(vs, &vm);
        if (k < 0 || bn_voxset_bind(vs, m->vox_tile[i], k)) {
            bn_voxmodel_free(&vm);
            snprintf(err, errlen, "%s: too many voxel models", path);
            return -1;
        }
    }
    return 0;
}
