# Инструкции для сессий Claude в проекте Build-Next

1. **Начало сессии:** прочитай `HANDBOOK.md` (минимум §1–§7), последние две записи `DEVLOG.md`
   и `docs/adr/README.md`. Отвечай по-русски.
2. **Приоритет документов:** принятый ADR > HANDBOOK > `docs/spec/build-next-spec-v2.html` >
   комментарии в коде.
3. **Жёсткие правила:**
   - не копировать код из Build, EDuke32, NBlood, Raze, Duke3D, Chocolate Duke3D (ADR-0001),
     читать его для понимания можно;
   - никаких ассетов Duke3D и других игр в репозитории;
   - в `src/sim`, `src/world`, `src/script` нет float/double, `rand()`, системного времени
     (ADR-0002, HANDBOOK §6);
   - SW8-рендер должен давать побайтно одинаковый кадр на native и web (golden-тесты).
4. **Перед изменением** назови затронутые ADR и инварианты. Если правка противоречит
   принятому ADR, сначала предложи новый ADR.
5. **В конце сессии:** добавь запись в `DEVLOG.md` по шаблону HANDBOOK §9 (новые сверху,
   обнови оглавление). Обнови таблицу статуса в HANDBOOK §2 и дату в шапке HANDBOOK.
6. Факты об оригинальном Build/Duke3D бери из `docs/research/BUILD-REFERENCE.md`. Если
   уточняешь их по коду, укажи файл и функцию.
7. **Проверка перед завершением работы:** `scripts/build_all.sh` (нужен `source <emsdk>/emsdk_env.sh`
   для web). Быстрый цикл: `cmake --workflow --preset core`. Эталонные хэши `BN_*_FNV` в
   `tests/unit/` менять только намеренно, с записью в DEVLOG.
8. Новые цели CMake подключают `bn_apply_flags()` (C11, предупреждения, детерминизм). Код
   симуляции — в `src/{core,sim,world,script}`, его проверяет тест `sim_purity`.
