# BnEmbedScripts.cmake — сценарии игры (game/scripts/*.lua, ADR-0008) внутри исполняемого файла.
# Байты файлов — массивами (не строками: без пределов длины литерала MSVC и без кодировки
# исходника), поэтому native и web загружают одно и то же.
#
#   bn_embed_scripts(<out_c> <file.lua>...)
# генерирует <out_c> с таблицей `bn_game_scripts[]` (bn_script_src, sim/bn_scripts.h) в порядке
# перечисления: сценарии загружаются по порядку.

set(_BN_EMBED_SCRIPTS_RUN "${CMAKE_CURRENT_LIST_DIR}/BnEmbedScriptsRun.cmake")

function(bn_embed_scripts out_c)
  set(_files ${ARGN})
  string(REPLACE ";" "|" _joined "${_files}")
  add_custom_command(
    OUTPUT "${out_c}"
    COMMAND ${CMAKE_COMMAND} "-DOUT=${out_c}" "-DFILES=${_joined}" -P "${_BN_EMBED_SCRIPTS_RUN}"
    DEPENDS ${_files} "${_BN_EMBED_SCRIPTS_RUN}"
    COMMENT "Embedding game scripts"
    VERBATIM)
endfunction()
