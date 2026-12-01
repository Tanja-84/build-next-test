/*
 * edmacro — журнал действий редактора, которым «робот-пользователь» (edrobot.h) собирает
 * тестовую карту в пустом мире через интерфейс редактора. Журнал проверяется сразу:
 * воспроизведение на пустой карте должно дать карту, совпадающую с образцом.
 *
 *   edmacro <testmap> <out.journal>       например: edmacro slice slice.journal
 *
 * В браузере: build_next.html?edit=new&macro=slice.journal&speed=20 (M7, приёмка).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bn_hash.h"
#include "edrobot.h"
#include "world/bn_testmaps.h"

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: edmacro <testmap> <out.journal>\n"); return 2; }
    bn_testmap_id id;
    int32_t param;
    bn_world *ref = bn_world_create(), *w = bn_world_create(), *w2 = bn_world_create();
    if (!ref || !w || !w2) { fprintf(stderr, "edmacro: out of memory\n"); return 1; }
    if (bn_testmap_parse(argv[1], &id, &param) || bn_testmap_build(ref, id, param)) { fprintf(stderr, "edmacro: unknown test map %s\n", argv[1]); return 2; }
    bn_edui *ui = bn_edui_create(w, 640, 400);
    if (!ui) return 1;
    bn_edui_record(ui, 1);
    char err[256];
    if (bn_edrobot_build(ui, ref, err, sizeof err)) { fprintf(stderr, "edmacro: %s\n", err); return 1; }
    size_t len = 0;
    const char *j = bn_edui_journal(ui, &len);
    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(j, 1, len, f) != len || fclose(f) != 0) { fprintf(stderr, "edmacro: cannot write %s\n", argv[2]); return 1; }

    bn_edui *ui2 = bn_edui_create(w2, 640, 400);
    if (!ui2) return 1;
    const int32_t bad = bn_edui_play(ui2, j, len);
    char msg[256];
    const int same = bn_edrobot_same_map(ref, w2, msg, sizeof msg);
    int32_t lines = 0;
    for (size_t i = 0; i < len; ++i) lines += j[i] == '\n';
    printf("edmacro %s: %d lines, %u bytes (FNV-1a64 0x%016llx); replay: %d sectors, %d walls, %d sprites, "
           "%d bad line(s), %u refusal(s), %s, world hash 0x%016llx\n",
           argv[1], (int)lines, (unsigned)len, (unsigned long long)bn_hash_bytes(BN_HASH_INIT, j, len), (int)w2->numsectors,
           (int)w2->numwalls, (int)w2->sprites_used, (int)bad, (unsigned)bn_edui_refusals(ui2), same ? "same map" : msg,
           (unsigned long long)bn_world_hash(BN_HASH_INIT, w2));
    const int ok = same && bad == 0 && bn_edui_refusals(ui2) == 0;
    bn_edui_destroy(ui2);
    bn_edui_destroy(ui);
    bn_world_destroy(w2);
    bn_world_destroy(w);
    bn_world_destroy(ref);
    return ok ? 0 : 1;
}
