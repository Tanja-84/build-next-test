# BnSimPurity.cmake — проверка «чистоты» детерминированного кода (HANDBOOK §6, ADR-0002).
# Запуск: cmake -DBN_SOURCE_DIR=<корень> -P cmake/BnSimPurity.cmake
#
# В src/core, src/sim, src/world, src/script, src/audio (звук M5: эталон native = wasm), в рендере SW8 (src/render/sw8, src/render/vis:
# кадр обязан совпадать побайтно на native и wasm), в геометрии GPU-бэкенда (src/render/mesh, M9: сетка native = wasm) и в конвейере контента tools/content (запечённые спрайты — тоже) запрещены:
#   float/double, <math.h>, <time.h>, rand/srand/time/clock, вызовы SDL и Emscripten.
# Комментарии и строковые литералы перед проверкой вырезаются.

if(NOT BN_SOURCE_DIR)
  message(FATAL_ERROR "BN_SOURCE_DIR is not set")
endif()

set(_dirs src/core src/sim src/world src/script src/audio src/render/sw8 src/render/vis src/render/mesh src/editor tools/content tools/edmacro)
set(_violations "")
set(_checked 0)

foreach(_d IN LISTS _dirs)
  file(GLOB_RECURSE _files "${BN_SOURCE_DIR}/${_d}/*.c" "${BN_SOURCE_DIR}/${_d}/*.h")
  foreach(_f IN LISTS _files)
    math(EXPR _checked "${_checked} + 1")
    file(READ "${_f}" _src)
    # вырезать блочные комментарии, строковые литералы, строчные комментарии
    string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" " " _src "${_src}")
    string(REGEX REPLACE "\"([^\"\\\\\n]|\\\\.)*\"" "\"\"" _src "${_src}")
    string(REGEX REPLACE "//[^\n]*" "" _src "${_src}")
    # обрамляем пробелами: шаблоны ниже требуют не-идентификатор до и после слова,
    # а слово может стоять в самом начале или конце файла
    set(_src " ${_src} ")
    foreach(_pat
        "[^A-Za-z0-9_](float|double)[^A-Za-z0-9_]"
        "#[ \t]*include[ \t]*<(math|time|tgmath|fenv)\\.h>"
        "[^A-Za-z0-9_.>](rand|srand|time|clock|gettimeofday|clock_gettime)[ \t]*\\("
        "SDL_[A-Za-z]"
        "emscripten_")
      if(_src MATCHES "${_pat}")
        file(RELATIVE_PATH _rel "${BN_SOURCE_DIR}" "${_f}")
        list(APPEND _violations "${_rel}: ${CMAKE_MATCH_0}")
      endif()
    endforeach()
  endforeach()
endforeach()

if(_violations)
  list(JOIN _violations "\n  " _msg)
  message(FATAL_ERROR "Sim purity violations (HANDBOOK §6, ADR-0002):\n  ${_msg}")
endif()
message(STATUS "Sim purity: OK (${_checked} files in src/{core,sim,world,script,audio,render/sw8,render/vis,editor}, tools/{content,edmacro})")
