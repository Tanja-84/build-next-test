# Build-Next — корневой CMake. Одна сборка для native (gcc/clang/MSVC) и web (emcmake).
# Быстрый старт — HANDBOOK §8 или:
#   cmake --workflow --preset native     # configure + build + test (native debug)
#   cmake --workflow --preset web        # то же для WebAssembly (нужен EMSDK)
cmake_minimum_required(VERSION 3.25)
project(BuildNext VERSION 0.1.0 DESCRIPTION "Build-class retro engine" LANGUAGES C)

# Стандарт C11 без GNU-расширений задаётся на НАШИ цели в bn_apply_flags (cmake/BnCompilerFlags.cmake),
# а не глобально: зависимости (SDL3 под Emscripten использует EM_ASM) собираются со своими настройками.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(BnCompilerFlags)
include(BnEmbed)
include(BnEmbedScripts)

option(BN_BUILD_APP   "Build the SDL3 application (SDL3 берётся из системы или FetchContent)" ON)
option(BN_BUILD_TESTS "Build unit tests" ON)

set(BN_GEN_DIR "${CMAKE_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${BN_GEN_DIR}")

# ---------------------------------------------------------------------------
# Генератор таблицы синусов (ADR-0004): собирается и запускается при сборке.
# В web-сборке он компилируется в JS и исполняется через node (эмулятор Emscripten).
# ---------------------------------------------------------------------------
add_executable(bn_sintab_gen tools/sintab_gen/sintab_gen.c src/core/bn_sintab_gen.c src/core/bn_hash.c)
target_include_directories(bn_sintab_gen PRIVATE src)
bn_apply_flags(bn_sintab_gen)
if(EMSCRIPTEN)
  target_link_options(bn_sintab_gen PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1)
endif()
add_custom_command(
  OUTPUT "${BN_GEN_DIR}/bn_sintab_data.c"
  COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:bn_sintab_gen> "${BN_GEN_DIR}/bn_sintab_data.c"
  DEPENDS bn_sintab_gen
  COMMENT "Generating sine table (ADR-0004)"
  VERBATIM)

# ---------------------------------------------------------------------------
# Детерминированное ядро и симуляция: без float, без системных вызовов (HANDBOOK §6).
# ---------------------------------------------------------------------------
add_library(bn_core STATIC
  src/core/bn_atan.c
  src/core/bn_buf.c
  src/core/bn_clock.c
  src/core/bn_hash.c
  src/core/bn_interp.c
  src/core/bn_rng.c
  src/core/bn_sintab_gen.c
  "${BN_GEN_DIR}/bn_sintab_data.c")
target_include_directories(bn_core PUBLIC src)
bn_apply_flags(bn_core)
bn_apply_sanitizers(bn_core)

# Lua 5.4.7 (MIT; ADR-0008): детерминированный целочисленный режим, правки помечены BN-PATCH —
# third_party/lua-5.4.7/README.BN.md. Сторонний код: без наших строгих флагов (bn_apply_flags).
file(GLOB BN_LUA_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua-5.4.7/src/*.c)
add_library(bn_lua STATIC ${BN_LUA_SOURCES})
target_include_directories(bn_lua PUBLIC third_party/lua-5.4.7/src)
set_target_properties(bn_lua PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
if(UNIX AND NOT EMSCRIPTEN)
  target_link_libraries(bn_lua PUBLIC m)
endif()

# Сценарии (M6): детерминированная VM поверх Lua. Код проверяется sim_purity.
add_library(bn_script STATIC src/script/vm.c)
target_link_libraries(bn_script PUBLIC bn_lua bn_core)
bn_apply_flags(bn_script)

# Редактор карт (M7): операции над миром с инвариантами, отмена; интерфейс — editor/edui.
# Целочисленный (проверяется sim_purity): одни и те же действия дают одну и ту же карту на native и wasm.
add_library(bn_editor STATIC src/editor/edit.c)
target_link_libraries(bn_editor PUBLIC bn_world bn_core)
bn_apply_flags(bn_editor)
bn_apply_sanitizers(bn_editor)

# Звук (M5): микшер, синтез звуков и музыки. Целочисленный (проверяется sim_purity), без SDL.
add_library(bn_audio STATIC src/audio/sfx.c src/audio/mixer.c)
target_link_libraries(bn_audio PUBLIC bn_core)
bn_apply_flags(bn_audio)

# Сценарии игры (M6, ADR-0008): по порядку — оружие и патроны, предметы, враги.
set(BN_GAME_SCRIPTS
  ${CMAKE_CURRENT_SOURCE_DIR}/game/scripts/weapons.lua
  ${CMAKE_CURRENT_SOURCE_DIR}/game/scripts/items.lua
  ${CMAKE_CURRENT_SOURCE_DIR}/game/scripts/enemies.lua)
bn_embed_scripts("${BN_GEN_DIR}/bn_game_scripts.c" ${BN_GAME_SCRIPTS})

add_library(bn_sim STATIC src/sim/bn_sim.c src/sim/bn_player.c src/sim/bn_demo.c
            src/sim/game.c src/sim/effects.c src/sim/actors.c src/sim/weapons.c src/sim/bn_walk.c
            src/sim/scripts.c "${BN_GEN_DIR}/bn_game_scripts.c")
target_link_libraries(bn_sim PUBLIC bn_world bn_script bn_core)
bn_apply_flags(bn_sim)
bn_apply_sanitizers(bn_sim)

# Мир и карты (M1): структуры, списки спрайтов, геометрия, BNMAP, MAP v7, валидатор.
add_library(bn_world STATIC
  src/world/world.c
  src/world/geom.c
  src/world/map_builder.c
  src/world/testmaps.c
  src/world/testmap_zoo.c
  src/world/testmap_slice.c
  src/world/testmap_portals.c
  src/world/map_validate.c
  src/world/map_bnmap.c
  src/world/map_v7.c
  src/world/clip.c
  src/world/ray.c
  src/world/portal.c)
target_link_libraries(bn_world PUBLIC bn_core)
bn_apply_flags(bn_world)
bn_apply_sanitizers(bn_world)

# Фронтенд видимости (M2): общий для SW8 и будущего GPU-бэкенда (spec v2 §4.1).
add_library(bn_vis STATIC
  src/render/vis/vis.c)
target_link_libraries(bn_vis PUBLIC bn_world bn_core)
bn_apply_flags(bn_vis)
bn_apply_sanitizers(bn_vis)

# M9 (ADR-0010): геометрия GPU-бэкенда на CPU — триангуляция секторов, таблица плоскостей, части
# стен. Целочисленная (проверяется sim_purity): сетка одинакова на native и wasm.
add_library(bn_mesh STATIC
  src/render/mesh/tri.c
  src/render/mesh/mesh.c
  src/render/mesh/vox_mesh.c)
target_link_libraries(bn_mesh PUBLIC bn_sw8 bn_world bn_core)
bn_apply_flags(bn_mesh)
bn_apply_sanitizers(bn_mesh)

# Программный рендер SW8: только CPU, тестируется побайтно (ADR-0005).
add_library(bn_sw8 STATIC
  src/render/palette.c
  src/render/sw8/sw8_testcard.c
  src/render/sw8/sw8_map2d.c
  src/render/sw8/sw8_pal.c
  src/render/sw8/sw8_tiles.c
  src/render/sw8/sw8_tiles_m5.c
  src/render/sw8/sw8_tilepack.c
  src/render/sw8/sw8_render.c
  src/render/sw8/sw8_masks.c
  src/render/sw8/sw8_vox.c
  src/render/sw8/sw8_voxgen.c
  src/render/sw8/sw8_voxdraw.c
  src/render/sw8/sw8_hud.c)
target_link_libraries(bn_sw8 PUBLIC bn_vis bn_world bn_core)
bn_apply_flags(bn_sw8)
bn_apply_sanitizers(bn_sw8)

# Интерфейс редактора (M7): 2D/3D, ввод, оверлеи, панель свойств, журнал. Без SDL, целочисленный.
add_library(bn_edui STATIC src/editor/edui.c)
target_link_libraries(bn_edui PUBLIC bn_editor bn_sw8 bn_vis bn_world bn_core)
bn_apply_flags(bn_edui)
bn_apply_sanitizers(bn_edui)

# Приёмка M7: «робот-пользователь» собирает тестовую карту через интерфейс редактора, edmacro
# пишет его журнал действий (slice.journal рядом с build_next — для ?edit=new&macro=slice.journal).
add_library(bn_edrobot STATIC tools/edmacro/edrobot.c)
target_include_directories(bn_edrobot PUBLIC tools/edmacro)
target_link_libraries(bn_edrobot PUBLIC bn_edui)
bn_apply_flags(bn_edrobot)
bn_apply_sanitizers(bn_edrobot)
add_executable(edmacro tools/edmacro/edmacro.c)
target_link_libraries(edmacro PRIVATE bn_edrobot)
bn_apply_flags(edmacro)
bn_apply_sanitizers(edmacro)
if(EMSCRIPTEN)
  target_link_options(edmacro PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB)
elseif(NOT MSVC)
  target_link_libraries(edmacro PRIVATE m)
endif()
add_custom_command(
  OUTPUT "${CMAKE_BINARY_DIR}/slice.journal"
  COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:edmacro> slice "${CMAKE_BINARY_DIR}/slice.journal"
  DEPENDS edmacro
  COMMENT "edmacro: slice.journal (the slice built through the editor UI)")
add_custom_target(edmacro_slice ALL DEPENDS "${CMAKE_BINARY_DIR}/slice.journal")

# Инструмент карт (M1): info/validate/dump/import/export/gen. В web-сборке — для node.
add_executable(bnmaptool tools/bnmaptool/bnmaptool.c)
target_link_libraries(bnmaptool PRIVATE bn_world bn_core)
bn_apply_flags(bnmaptool)
bn_apply_sanitizers(bnmaptool)
if(EMSCRIPTEN)
  target_link_options(bnmaptool PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1)
endif()

# Палитра и таблицы SW8 в файл .bnpal и картинку-образец (M3).
# Конвейер контента (M6): TGA, OBJ/MTL, запекание спрайтов — целочисленно (проверяется sim_purity).
add_library(bn_content STATIC tools/content/tga.c tools/content/obj.c tools/content/bake.c tools/content/io.c)
target_include_directories(bn_content PUBLIC tools/content)
target_link_libraries(bn_content PUBLIC bn_sw8 bn_core)
bn_apply_flags(bn_content)
bn_apply_sanitizers(bn_content)

foreach(tool tilepack spritebake)
  add_executable(${tool} tools/${tool}/${tool}.c)
  target_link_libraries(${tool} PRIVATE bn_content bn_sw8 bn_core)
  bn_apply_flags(${tool})
  bn_apply_sanitizers(${tool})
  if(EMSCRIPTEN)
    target_link_options(${tool} PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB)
  endif()
endforeach()

# Мод-пример «Шагоход» (M6): новый враг без пересборки движка. Мод собирается штатными
# инструментами (spritebake — тайлы из модели, bnmaptool — карта среза с шагоходами) в
# <build>/mods/strider; движок его только читает (--mod, в браузере ?mod=strider).
set(BN_MOD_SRC "${CMAKE_CURRENT_SOURCE_DIR}/mods/strider")
set(BN_MOD_OUT "${CMAKE_BINARY_DIR}/mods/strider")
add_custom_command(
  OUTPUT "${BN_MOD_OUT}/strider.bntiles"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${BN_MOD_OUT}"
  COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:spritebake> "${BN_MOD_SRC}/strider.obj"
          --object walk_a:8 --object walk_b:8 --object fire:8 --object pain:1
          --object die1:1 --object die2:1 --object die3:1 --size 64 --pic 1000 --pack "${BN_MOD_OUT}/strider.bntiles"
  DEPENDS spritebake "${BN_MOD_SRC}/strider.obj" "${BN_MOD_SRC}/strider.mtl"
  COMMENT "Mod strider: baking sprites"
  VERBATIM)
add_custom_command(
  OUTPUT "${BN_MOD_OUT}/strider_slice.bnmap"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${BN_MOD_OUT}"
  COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:bnmaptool> gen slice "${BN_MOD_OUT}/slice.bnmap"
  COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:bnmaptool> sprite "${BN_MOD_OUT}/slice.bnmap" "${BN_MOD_OUT}/strider_slice.bnmap"
          1000:1600:-5500:512:48 1000:4400:-5200:1024:48 1000:2300:-8300:512:48
  COMMAND ${CMAKE_COMMAND} -E rm -f "${BN_MOD_OUT}/slice.bnmap"
  DEPENDS bnmaptool
  COMMENT "Mod strider: slice map with striders"
  VERBATIM)
add_custom_command(
  OUTPUT "${BN_MOD_OUT}/mod.txt" "${BN_MOD_OUT}/strider.lua"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${BN_MOD_OUT}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BN_MOD_SRC}/mod.txt" "${BN_MOD_SRC}/strider.lua" "${BN_MOD_OUT}"
  DEPENDS "${BN_MOD_SRC}/mod.txt" "${BN_MOD_SRC}/strider.lua"
  COMMENT "Mod strider: scripts"
  VERBATIM)
add_custom_target(mod_strider ALL DEPENDS "${BN_MOD_OUT}/strider.bntiles" "${BN_MOD_OUT}/strider_slice.bnmap"
                  "${BN_MOD_OUT}/mod.txt" "${BN_MOD_OUT}/strider.lua")

add_executable(palgen tools/palgen/palgen.c)
target_link_libraries(palgen PRIVATE bn_sw8 bn_core)
bn_apply_flags(palgen)
bn_apply_sanitizers(palgen)
if(EMSCRIPTEN)
  target_link_options(palgen PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB)
endif()

# Замер 3D-рендера SW8 и выгрузка кадров (M2).
add_executable(renderbench tools/renderbench/renderbench.c)
target_link_libraries(renderbench PRIVATE bn_sw8 bn_vis bn_world bn_core)
bn_apply_flags(renderbench)
bn_apply_sanitizers(renderbench)
if(EMSCRIPTEN)
  target_link_options(renderbench PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB)
endif()

# ---------------------------------------------------------------------------
# Приложение: платформа SDL3 + вывод через OpenGL 3.3 core / WebGL2.
# ---------------------------------------------------------------------------
if(BN_BUILD_APP)
  include(BnSDL3)

  bn_embed_text("${BN_GEN_DIR}/bn_shader_present_vert.c" bn_shader_present_vert "${CMAKE_CURRENT_SOURCE_DIR}/shaders/present.vert")
  bn_embed_text("${BN_GEN_DIR}/bn_shader_present_frag.c" bn_shader_present_frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/present.frag")
  # M9 (ADR-0010): GPU-бэкенд «Millennium» — шейдеры мира
  bn_embed_text("${BN_GEN_DIR}/bn_shader_world_vert.c" bn_shader_world_vert "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/world.vert")
  bn_embed_text("${BN_GEN_DIR}/bn_shader_world_frag.c" bn_shader_world_frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/world.frag")
  # M9.4 (ADR-0011): карта владельцев пикселей из отрезков SW8
  bn_embed_text("${BN_GEN_DIR}/bn_shader_owner_vert.c" bn_shader_owner_vert "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/owner.vert")
  bn_embed_text("${BN_GEN_DIR}/bn_shader_owner_frag.c" bn_shader_owner_frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/owner.frag")
  # M9.5: true color — постобработка (тон, sRGB)
  bn_embed_text("${BN_GEN_DIR}/bn_shader_post_vert.c" bn_shader_post_vert "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/post.vert")
  bn_embed_text("${BN_GEN_DIR}/bn_shader_post_frag.c" bn_shader_post_frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/post.frag")
  bn_embed_text("${BN_GEN_DIR}/bn_shader_bloom_frag.c" bn_shader_bloom_frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/bloom.frag")
  bn_embed_text("${BN_GEN_DIR}/bn_shader_shadow_frag.c" bn_shader_shadow_frag "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gl/shadow.frag")

  # GL-слой: вывод кадра (present) и GPU-бэкенд (src/render/gl). Float разрешён только здесь.
  add_library(bn_present STATIC
    src/render/bn_gl.c
    src/render/present.c
    src/render/gl/gpu.c
    "${BN_GEN_DIR}/bn_shader_present_vert.c"
    "${BN_GEN_DIR}/bn_shader_present_frag.c"
    "${BN_GEN_DIR}/bn_shader_world_vert.c"
    "${BN_GEN_DIR}/bn_shader_world_frag.c"
    "${BN_GEN_DIR}/bn_shader_owner_vert.c"
    "${BN_GEN_DIR}/bn_shader_owner_frag.c"
    "${BN_GEN_DIR}/bn_shader_post_vert.c"
    "${BN_GEN_DIR}/bn_shader_post_frag.c"
    "${BN_GEN_DIR}/bn_shader_bloom_frag.c"
    "${BN_GEN_DIR}/bn_shader_shadow_frag.c")
  target_link_libraries(bn_present PUBLIC bn_mesh bn_sw8 bn_world bn_core)
  bn_apply_flags(bn_present)

  add_executable(build_next
    src/platform/main_loop.c
    src/platform/plat_sdl.c
    src/platform/game_ui.c
    src/platform/mods.c
    src/platform/edit_app.c
    $<$<BOOL:${EMSCRIPTEN}>:src/platform/plat_web.c>)
  target_link_libraries(build_next PRIVATE bn_present bn_edui bn_editor bn_sw8 bn_world bn_sim bn_audio bn_core ${BN_SDL3_TARGET})
  if(NOT MSVC AND NOT EMSCRIPTEN)
    target_link_libraries(build_next PRIVATE m)            # M9: PSNR в --gpu-check (log10)
  endif()
  bn_apply_flags(build_next)
  bn_apply_sanitizers(build_next)

  if(EMSCRIPTEN)
    set_target_properties(build_next PROPERTIES SUFFIX ".html")
    target_link_options(build_next PRIVATE
      -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2
      -sSTACK_SIZE=1MB                     # по умолчанию с 3.1.27 всего 64 КБ (ERRATA E-13)
      -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=64MB
      -sENVIRONMENT=web
      -sFORCE_FILESYSTEM=1 "-sEXPORTED_RUNTIME_METHODS=['FS','addRunDependency','removeRunDependency']"   # ?mod=: файлы мода (M6)
      -lidbfs.js                           # редактор (M7): сохранение карты в IndexedDB
      "--shell-file=${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html")
    set_property(TARGET build_next APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
      target_link_options(build_next PRIVATE -sASSERTIONS=2 -gsource-map)
    endif()
  endif()
endif()

# ---------------------------------------------------------------------------
# Тесты: одни и те же исполняемые файлы нативно и под node (wasm) —
# константы-эталоны в тестах проверяют совпадение native = wasm.
# ---------------------------------------------------------------------------
if(BN_BUILD_TESTS)
  enable_testing()

  add_test(NAME sim_purity
           COMMAND ${CMAKE_COMMAND} -DBN_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BnSimPurity.cmake)

  foreach(t fixed angle rng clock sim sw8 world geom mapio validate clip ray player replay fx game audio slice script mod pal render content edit edui portal mesh vox)
    add_executable(test_${t} tests/unit/test_${t}.c)
    target_include_directories(test_${t} PRIVATE tests src)
    target_link_libraries(test_${t} PRIVATE bn_edrobot bn_edui bn_editor bn_content bn_sw8 bn_mesh bn_world bn_sim bn_audio bn_script bn_core)
    bn_apply_flags(test_${t})
    bn_apply_sanitizers(test_${t})
    if(EMSCRIPTEN)
      target_link_options(test_${t} PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1 -sSTACK_SIZE=1MB -sALLOW_MEMORY_GROWTH=1)
    elseif(NOT MSVC)
      target_link_libraries(test_${t} PRIVATE m)
    endif()
    add_test(NAME unit_${t} COMMAND test_${t})
  endforeach()
  # test_mod читает настоящий мод с диска (mods/strider/strider.lua) — как игра, без пересборки
  target_compile_definitions(test_mod PRIVATE "BN_SOURCE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\"")
  if(EMSCRIPTEN)
    target_link_options(test_mod PRIVATE -sNODERAWFS=1)
  endif()

  # Критерий приёмки M0 «ровно 60 тиков в секунду» на реальных часах (native, без окна).
  if(BN_BUILD_APP AND NOT EMSCRIPTEN)
    add_test(NAME app_headless_tickrate COMMAND build_next --headless --seconds 3 --expect-tps 60)
    # Приёмка M6: мод с новым врагом подключается без пересборки движка (каталог из сборки мода).
    add_test(NAME app_mod_strider COMMAND build_next --headless --seconds 1 --mod "${BN_MOD_OUT}")
    set_tests_properties(app_mod_strider PROPERTIES
      PASS_REGULAR_EXPRESSION "enemies: 15 total, trooper 7, drone 5, strider 3"
      FAIL_REGULAR_EXPRESSION "cannot|ERROR|\\[lua\\]")
    # Приёмка M7: «срез» собирается в редакторе приложения по журналу действий (edmacro) —
    # та же карта, что в test_edui (BN_EDMACRO_WORLD_FNV).
    add_test(NAME app_edit_slice COMMAND build_next --headless --seconds 1 --edit --new-map
             --edit-macro "${CMAKE_BINARY_DIR}/slice.journal" --save "${CMAKE_BINARY_DIR}/edit_slice.bnmap")
    set_tests_properties(app_edit_slice PROPERTIES
      PASS_REGULAR_EXPRESSION "editor: macro done, 25 sectors, 158 walls, 45 sprites, check 0, world hash 0x256c9077bcb75b71"
      FAIL_REGULAR_EXPRESSION "cannot|refusal\\(s\\) [1-9]|NOT DONE")
  endif()
endif()
