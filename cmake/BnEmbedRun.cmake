# BnEmbedRun.cmake — скрипт для bn_embed_text (cmake -P). Параметры: IN, OUT, SYMBOL.
# Текст встраивается массивом байтов с нулём в конце: строковый литерал длиннее 4095 знаков
# ISO C не гарантирует (-Woverlength-strings), а шейдеры M9 длиннее. Каждый байт — символьная
# константа '\xNN': так байты UTF-8 (комментарии по-русски) больше 127 не дают предупреждений ни
# в gcc/clang (-Woverflow), ни в MSVC (C4310). Строка массива — строка исходника.
file(READ "${IN}" _hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "'\\\\x\\1'," _bytes "${_hex}")
string(REPLACE "'\\x0a'," "'\\x0a',\n    " _bytes "${_bytes}")
get_filename_component(_name "${IN}" NAME)
file(WRITE "${OUT}"
  "/* СГЕНЕРИРОВАНО cmake/BnEmbedRun.cmake из ${_name} — не редактировать. */\n"
  "const char ${SYMBOL}[] = {\n    ${_bytes}'\\0'\n};\n")
