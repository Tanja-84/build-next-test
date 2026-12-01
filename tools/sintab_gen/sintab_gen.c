/*
 * sintab_gen — генерирует src-файл с таблицей bn_sintab (ADR-0004).
 * Запускается при сборке. В web-сборке Emscripten исполняет его через node.
 *
 * Использование: sintab_gen <output.c>
 */
#include <stdio.h>
#include <stdint.h>
#include "core/bn_sintab_gen.h"
#include "core/bn_hash.h"

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: sintab_gen <output.c>\n");
        return 2;
    }
    static int32_t tab[16385];
    bn_sintab_generate(tab);

    uint64_t h = BN_HASH_INIT;
    for (int i = 0; i <= 16384; ++i) h = bn_hash_u32(h, (uint32_t)tab[i]);

    FILE *f = fopen(argv[1], "wb");
    if (!f) {
        fprintf(stderr, "sintab_gen: cannot open %s\n", argv[1]);
        return 1;
    }
    fprintf(f, "/* СГЕНЕРИРОВАНО tools/sintab_gen — не редактировать. ADR-0004.\n"
               " * sin(2*pi*i/16384) в Q30, FNV-1a64 = 0x%016llx */\n", (unsigned long long)h);
    fprintf(f, "#include <stdint.h>\n#include \"core/bn_angle.h\"\n\n");
    fprintf(f, "const int32_t bn_sintab[BN_SINTAB_SIZE + 1] = {\n");
    for (int i = 0; i <= 16384; ++i) {
        fprintf(f, "%s%ld,", (i % 8) == 0 ? "    " : " ", (long)tab[i]);
        if ((i % 8) == 7 || i == 16384) fputc('\n', f);
    }
    fprintf(f, "};\n");
    if (fclose(f) != 0) return 1;
    return 0;
}
