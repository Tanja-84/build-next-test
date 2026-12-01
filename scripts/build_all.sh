#!/usr/bin/env bash
# build_all.sh — «одна кнопка» M0: собрать и проверить всё, что умеет проект.
#
#   scripts/build_all.sh            # core + native + web (если есть EMSDK) + smoke (если есть playwright)
#   scripts/build_all.sh native     # только native
#   scripts/build_all.sh web        # только web
#
# Требования: cmake ≥ 3.25, ninja, компилятор C11. Native: dev-пакеты SDL3 (HANDBOOK §8).
# Web: Emscripten 7.0.x (переменная EMSDK, `source <emsdk>/emsdk_env.sh`). Smoke: node + playwright.
set -euo pipefail
cd "$(dirname "$0")/.."

what="${1:-all}"
step() { printf '\n\033[1;33m==> %s\033[0m\n' "$*"; }

if [[ "$what" == all || "$what" == core ]]; then
  step "core: ядро и unit-тесты без SDL3"
  cmake --workflow --preset core
fi

if [[ "$what" == all || "$what" == native ]]; then
  step "native: приложение + тесты (ASan/UBSan) + 60 тиков/с на реальных часах"
  cmake --workflow --preset native
fi

if [[ "$what" == all || "$what" == web ]]; then
  if [[ -z "${EMSDK:-}" ]]; then
    echo "EMSDK не задан — web пропущен (source <emsdk>/emsdk_env.sh)"
  else
    step "web: Emscripten + unit-тесты под node (эталонные хэши = native)"
    cmake --workflow --preset web
    if node -e "require('playwright')" 2>/dev/null; then
      step "web smoke: Chromium, WebGL2, 60 тиков/с"
      node tests/web/smoke.cjs build/web-release 5
    else
      echo "playwright не найден — browser smoke пропущен (npm i playwright && npx playwright install chromium)"
    fi
  fi
fi

step "готово"
