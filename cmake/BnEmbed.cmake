# BnEmbed.cmake — встраивание текстовых файлов (шейдеров) в исполняемый файл как C-строк.
# Шейдеры не читаются с диска во время работы, поэтому native и web ведут себя одинаково.
#
#   bn_embed_text(<out_c> <symbol> <input_file>)
# генерирует <out_c> с `const char <symbol>[] = "...";` при каждом изменении входного файла.

set(_BN_EMBED_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/BnEmbedRun.cmake")

function(bn_embed_text out_c symbol input)
  add_custom_command(
    OUTPUT "${out_c}"
    COMMAND ${CMAKE_COMMAND} -DIN=${input} -DOUT=${out_c} -DSYMBOL=${symbol} -P "${_BN_EMBED_SCRIPT}"
    DEPENDS "${input}" "${_BN_EMBED_SCRIPT}"
    COMMENT "Embedding ${symbol}"
    VERBATIM)
endfunction()
