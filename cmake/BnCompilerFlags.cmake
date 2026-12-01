# BnCompilerFlags.cmake — предупреждения и флаги детерминизма для целей проекта.
# Применяется только к нашим целям (bn_apply_flags), не к SDL и прочим зависимостям.

option(BN_WERROR "Treat warnings as errors (включено в CI)" OFF)

function(bn_apply_flags target)
  set_target_properties(${target} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8 /fp:precise)
    # fopen/sscanf/strncpy — стандартный C; «безопасные» *_s-варианты MSVC непереносимы
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(BN_WERROR)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Wshadow -Wpointer-arith -Wstrict-prototypes
      -Wmissing-prototypes -Wdouble-promotion -Wvla -Wformat=2
      # Детерминизм (ADR-0002): без слияния в FMA и без -ffast-math.
      -ffp-contract=off -fno-fast-math)
    if(BN_WERROR)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
  endif()
endfunction()

# Санитайзеры для native debug: -DBN_SANITIZE=ON
option(BN_SANITIZE "Enable ASan+UBSan (native, gcc/clang)" OFF)
function(bn_apply_sanitizers target)
  if(BN_SANITIZE AND NOT MSVC AND NOT EMSCRIPTEN)
    # -fno-sanitize-recover: любое UB роняет тест (иначе UBSan только печатает, и тест «зелёный»)
    target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    target_link_options(${target} PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined)
  endif()
endfunction()
