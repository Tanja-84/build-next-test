# SOURCES — аннотированная библиография проекта Build-Next

> Все найденные материалы по Build Engine, Duke Nukem 3D, научной базе и web-технологиям, с
> пометкой, **что именно брать в проект**. Ревизия 2026-11-28.
>
> **Статус ссылки:** ✅ прочитано или проверено в этой сессии (код склонирован, страница
> получена) · 🔎 существование подтверждено поиском, полный текст не читался · ⚠️ данные
> противоречивы или ссылка была повреждена в v1.
>
> Из контейнера сессии 2026-11-28 были доступны только GitHub и веб-поиск. Сайты advsys.net,
> fabiensanglard.net и wiki.eduke32.com напрямую не открывались, их содержание известно по
> поисковой выдаче. Факты в `BUILD-REFERENCE.md` по возможности проверены **по исходному
> коду**.

---

## A. Первоисточники: код и авторская документация

| # | Источник | Статус | Что брать |
|---|---|---|---|
| A1 | **Ken Silverman — Build Engine**: <https://advsys.net/ken/build.htm>, исходники: <https://advsys.net/ken/buildsrc/> | 🔎 | Официальная страница, история, лицензия BUILDLIC. Исходники 2000 года. |
| A2 | **`jfbuild/doc/buildinf.txt`**, `build.txt`, `build2.txt`, `buildlic.txt` в <https://github.com/jonof/jfbuild> | ✅ | **Главный документ**: форматы ART, MAP и PALETTE, описание каждой функции API, формат сетевых пакетов Duke3D. `build.txt` — дневник Кена 1993–1997, образец ведения DEVLOG. |
| A3 | **JFBuild** (Jonathon Fowler), <https://github.com/jonof/jfbuild> | ✅ | Build в portable C с исходными именами (`gotsector`, `xb1`, `bunchfirst`), Polymost, загрузчик KVX (`qloadkvx`), инструменты `kextract`, `kgroup`, `arttool`, `wad2map`. |
| A4 | **JFDuke3D**, <https://github.com/jonof/jfduke3d> | ✅ | Игровой код Duke3D (GPL) с минимальными правками: `actors.c` (все SE), `sector.c` (ST), `premap.c` (LOOKUP.DAT), `gamedef.c` (CON), `sounds.c`. |
| A5 | **Chocolate Duke Nukem 3D** (Fabien Sanglard), <https://github.com/fabiensanglard/chocolate_duke3D> | ✅ | Оригинал 1.5 в ANSI C с поясняющими комментариями (`pvWalls`, `visitedSectors`). Цели проекта: обучение и верность оригиналу. Лучший код «для чтения». |
| A6 | **SLAB6 / формат KVX**: `slab6.txt` в дистрибутиве SLAB6, <https://advsys.net/ken/download.htm> (выдержка: <https://gist.github.com/falkreon/8b873ec6797ffad247375fc73614fd08>) | 🔎 | Формат вокселей Build. Парсер на Rust для сверки: `roxlap-formats` (docs.rs). |
| A7 | **BUILD2** (Ken Silverman), страница на advsys.net; новости: <https://www.moddb.com/news/ken-silverman-releases-build2-engine/>, <https://80.lv/articles/ken-silverman-shares-build2-engine> | 🔎 ⚠️ | Наследник Build с настоящими 3D-порталами (2006–2011). Релиз около 2018 года, исходники около 2019. Читать как источник идей, лицензию проверить отдельно. |
| A8 | Исторические снимки работ Кена: <https://forums.duke4.net/topic/10589-release-historical-build-engine-object-files-and-sources>, <https://forums.duke4.net/topic/12612-historical-snapshots-of-ken-silvermans-works/> | 🔎 | Эволюция движка по версиям, ранние сборки. |

## B. Разборы, история, статьи

| # | Источник | Статус | Что брать |
|---|---|---|---|
| B1 | **Fabien Sanglard — Duke Nukem 3D Code Review** (2013): <https://fabiensanglard.net/duke3d/>, **Build Engine Internals**: <https://fabiensanglard.net/duke3d/build_engine_internals.php>, Legacy: <https://fabiensanglard.net/duke3d/code_legacy.php>, единым текстом: <https://fabiensanglard.net/duke3d/duke3d_code_review_unrolled.txt> | 🔎 | Лучшее объяснение bunches, `umost/dmost` и `tsprite` с картинками. Важная поправка самого автора: сначала он писал, что в Build нет float, потом нашёл FPU-ассемблер в коде наклонов. |
| B2 | 3D Realms — History of the Build Engine: <https://archive.3drealms.com/news/history-build-engine> | 🔎 | История, список игр. |
| B3 | Wikipedia — Build (game engine): <https://en.wikipedia.org/wiki/Build_(game_engine)>; Ken Silverman: <https://en.wikipedia.org/wiki/Ken_Silverman> | 🔎 ⚠️ | Хронология. Даты расходятся (Ken's Labyrinth 1992/1993, «2005» в биографии), перепроверять по A1/A2. |
| B4 | The Making of Duke Nukem 3D (PCGamesN): <https://www.pcgamesn.com/duke-nukem-3d/the-making-of-duke-nukem-3d> | 🔎 | Производство, размер команды, сроки. |
| B5 | Apogee devblog — Duke Nukem: Little known facts: <https://apogeeent.com/devblog/duke-little-known-facts>; Interview with Darrin Hurd: <https://www.apogeeent.com/devblog/interview-with-darrin-hurd> | 🔎 | Косвенные данные о том, что спрайты рендерились из 3D-моделей. |
| B6 | TCRF — Duke Nukem 3D (PC), прототип LameDuke: <https://tcrf.net/Proto:Duke_Nukem_3D/LameDuke> | 🔎 | Прототипы и вырезанный контент: как менялся дизайн. |
| B7 | Chuck Jones (ArtStation), работы по Duke3D: <https://chuckjones3d.artstation.com/projects/ZLyqx> | 🔎 | Pig Cop и другие персонажи из первых рук. |
| B8 | Doom Wiki — Rendering engine: <https://doomwiki.org/wiki/Rendering_engine> | 🔎 | Сравнение с BSP-рендером Doom (visplanes, segs). |
| B9 | Supertanker — Duke Nukem history: <https://supertanker.duke4.net/duke_history.php>; Duke4.net — A brief history: <https://forums.duke4.net/topic/3030-a-brief-history> | 🔎 | История портов (EDuke, JFDuke, EDuke32). |
| B10 | Obituary: Stephen Hornback (Shacknews): <https://shacknews.com/article/97967/obituary-remembering-stephen-hornback-videogame-artist-and-dukes-mighty-foot> | 🔎 | Кто делал графику. |

## C. Современные форки и порты

| # | Источник | Статус | Что брать |
|---|---|---|---|
| C1 | **EDuke32**: <https://eduke32.com/>, код: <https://voidpoint.io/terminx/eduke32>; wiki: <https://wiki.eduke32.com/> — Sector Effector Reference Guide, Sector Tag Reference Guide, True Room Over Room Mapping Guide, Polymer, Polymer Deficiencies, Full list of structure members | 🔎 | TROR (YAX), Polymost и Polymer, расширенный CON, Mapster32. Список недостатков Polymer — готовый перечень того, чего избегать. |
| C2 | **NBlood** (кодовая база EDuke32), <https://github.com/nukeykt/NBlood> | ✅ | Доступный на GitHub код EDuke32-линии: `polymer.cpp` (проход на каждый источник, `pr_maxlightpasses`), `voxmodel.cpp` (`vox2poly`), `polymost.cpp` (`r_useindexedcolortextures`), лимиты v8 в `build.h`, YAX. |
| C3 | **Raze**, <https://github.com/ZDoom/Raze>, <https://raze.zdoom.org/about> | ✅ | `source/core/rendering/scene/hw_bunchdrawer.cpp` + `hw_clipper.cpp` (одномерный угловой клиппер), `sectorgeometry.cpp` (earcut с запасным вариантом libtess2 и кэшем по dirty-флагам), порталы (`hw_portal.cpp`). Лицензия: свой код GPL v2, Build-код BUILDLIC. |
| C4 | **eduke32-wasm** (DigitalCyberSoft), <https://github.com/DigitalCyberSoft/eduke32-wasm>, <https://digitalcybersoft.github.io/eduke32-wasm/> | ✅ README | Главный цикл под **ASYNCIFY**. Сохранения в IndexedDB. **Keyboard Lock** в fullscreen. **WebRTC + Nostr** только для сигналинга. Host-authoritative потоковая передача состояния с предсказанием у гостей. Переносимая сериализация снимков (64-бит native ↔ 32-бит wasm). Отпечатки GRP (CRC-32 + SHA-256). |
| C5 | NetDuke32 (StrikerTheHedgefox) — возрождённый lockstep-неткод; упоминается в C4 | 🔎 | История сетевой части. |
| C6 | EDuke32 в браузере (Gawen), <https://forums.duke4.net/topic/13014-eduke32-in-the-browser-and-multiplayer-finally-works/> | 🔎 | Второй независимый опыт WASM-порта. |
| C7 | JFSW, Rednukem (<https://github.com/nukeykt/NRedneck>), BuildGDX (Java) | 🔎 | Другие Build-игры. Полезно сравнить, как в них устроены SE и физика. |

## D. Научные работы

| # | Работа | Статус | Зачем нам |
|---|---|---|---|
| D1 | C. B. Jones, *A New Approach to the 'Hidden Line' Problem*, The Computer Journal 14(3):232–237, 1971. DOI 10.1093/comjnl/14.3.232 | 🔎 | Самый ранний источник идеи «ячейки и проёмы»: видимость трассируется через отверстия между ячейками. |
| D2 | I. Sutherland, R. Sproull, R. Schumacker, *A Characterization of Ten Hidden-Surface Algorithms*, ACM Computing Surveys 6(1), 1974 | — | Классификация алгоритмов удаления невидимых поверхностей: где в ней Build (front-to-back с маской колонок). |
| D3 | H. Fuchs, Z. Kedem, B. Naylor, *On Visible Surface Generation by A Priori Tree Structures*, SIGGRAPH '80 | — | BSP-деревья, основа Doom и Quake. Контраст с динамикой Build. |
| D4 | J. Airey, J. Rohlf, F. Brooks, *Towards Image Realism with Interactive Update Rates in Complex Virtual Building Environments*, Proc. 1990 Symposium on Interactive 3D Graphics. Тех. отчёт: <https://techreports.cs.unc.edu/papers/90-027.pdf> | 🔎 ⚠️ | Ячейки, порталы, PVS. Ссылка ResearchGate в v1 была повреждена. |
| D5 | S. Teller, C. Séquin, *Visibility Preprocessing for Interactive Walkthroughs*, SIGGRAPH '91: <https://people.csail.mit.edu/teller/pubs/siggraph91.pdf> (копия: <https://www.cs.princeton.edu/courses/archive/spr01/cs598b/papers/teller91.pdf>) | 🔎 | Видимость через цепочки порталов (stabbing lines). Пригодится для PVS-подсказок ИИ и звука. |
| D6 | S. Teller, *Visibility Computations in Densely Occluded Polyhedral Environments*, PhD thesis, UC Berkeley, 1992 | — | Полная теория (продолжение D5). |
| D7 | D. Luebke, C. Georges, *Portals and Mirrors: Simple, Fast Evaluation of Potentially Visible Sets*, Proc. 1995 Symposium on Interactive 3D Graphics, pp. 105–106: <https://researchr.org/publication/LuebkeG95> (PDF: <https://articles.tomasparks.name/publications/Luebke1995.pdf>) | 🔎 | Динамические порталы через экранные прямоугольники и зеркала. Применяем для **TROR, зеркал и 3D-порталов**, но не для основной двумерной видимости (см. ERRATA E-08). |
| D8 | D. Cohen-Or, Y. Chrysanthou, C. Silva, F. Durand, *A Survey of Visibility for Walkthrough Applications*, IEEE TVCG 9(3), 2003: <https://www.cs.princeton.edu/courses/archive/fall16/cos526/papers/cohenor03.pdf> | 🔎 | Обзор всего поля видимости. С него удобно начинать. |
| D9 | P. Heckbert, *Fundamentals of Texture Mapping and Image Warping*, MS thesis, UC Berkeley, 1989 | — | Аффинное и перспективное текстурирование: почему у пола Build по строке точная перспектива. |
| D10 | E. Lengyel, *Oblique View Frustum Depth Projection and Clipping*, Journal of Game Development 1(2), 2005: <https://terathon.com/lengyel/Lengyel-Oblique.pdf>, код: <https://terathon.com/code/oblique.html> | 🔎 | **Обязательно для GPU-порталов и зеркал**: косая ближняя плоскость вместо user clip planes. В WebGL2 их нет. |
| D11 | L. Williams, *Casting Curved Shadows on Curved Surfaces*, SIGGRAPH '78 | — | Shadow mapping, основа Shadow Atlas. |
| D12 | O. Olsson, M. Billeter, U. Assarsson, *Clustered Deferred and Forward Shading*, HPG 2012; T. Harada, J. McKee, J. Yang, *Forward+*, Eurographics 2012 | — | Много источников за один проход. Замена многопроходному подходу Polymer. |
| D13 | B. Bayer, *An Optimum Method for Two-Level Rendition of Continuous-Tone Pictures*, IEEE ICC 1973 | — | Упорядоченный дизеринг для эмуляции 256 цветов. |
| D14 | J. Amanatides, A. Woo, *A Fast Voxel Traversal Algorithm for Ray Tracing*, Eurographics '87 | — | Hitscan по вокселям и сетке, DDA. |
| D15 | T. Funkhouser et al., *A Beam Tracing Approach to Acoustic Modeling for Interactive Virtual Environments*, SIGGRAPH '98 | — | «Акустические порталы»: распространение звука через порталы секторов. |
| D16 | M. Held, *FIST: Fast Industrial-Strength Triangulation of Polygons*, Algorithmica 30, 2001; D. Eberly, *Triangulation by Ear Clipping* (Geometric Tools) | — | Теория earcut: многоугольники с дырами и вырожденные случаи. |
| D17 | M. Lysenko, *Meshing in a Minecraft Game* (2012): <https://0fps.net/2012/06/30/meshing-in-a-minecraft-game/>; *Ambient Occlusion for Minecraft-like Worlds* (2013): <https://0fps.net/2013/07/03/ambient-occlusion-for-minecraft-like-worlds/> | 🔎 | Greedy meshing и AO вершин (3 соседа, 4 уровня). Сливать только грани с одинаковым AO. |
| D18 | P. Bettner, M. Terrano, *1500 Archers on a 28.8: Network Programming in Age of Empires and Beyond*, GDC 2001: <https://www.gamedeveloper.com/programming/1500-archers-on-a-28-8-network-programming-in-age-of-empires-and-beyond> | 🔎 | Детерминированный lockstep по командам, тот же класс, что сеть Duke3D. |
| D19 | G. Fiedler, *Fix Your Timestep!* (2004), *Deterministic Lockstep* (2014), *Floating Point Determinism* (2010), gafferongames.com | — | Фиксированный шаг, интерполяция, детерминизм. |
| D20 | GGPO (Tony Cannon), MIT с 2019: <https://github.com/pond3r/ggpo>; GGRS (Rust): <https://github.com/gschup/ggrs> | ✅ репо | Rollback. Нужны сохранение, загрузка и шаг без рендера, плюс строгий детерминизм. Есть разреженное сохранение (sparse saving). |

## E. Книги

| # | Книга | Зачем |
|---|---|---|
| E1 | **M. Abrash, *Graphics Programming Black Book*** (1997), бесплатно: <https://github.com/jagregory/abrash-black-book> ✅ | Оптимизация растеризации на 486 и Pentium, span-рендер Quake, архитектура памяти. Ближайший по эпохе и духу текст. |
| E2 | F. Sanglard, *Game Engine Black Book: Wolfenstein 3D* (2017) и *DOOM* (2018) | Как делали движки той эпохи, с железом и инструментами. |
| E3 | D. Kushner, *Masters of Doom* (2003) | История индустрии 1990-х и контекст конкуренции с 3D Realms. |
| E4 | T. Akenine-Möller et al., *Real-Time Rendering*, 4th ed. (2018) | Отсечение, тени, шейдинг: справочник для GPU-пути. |
| E5 | A. LaMothe, *Tricks of the 3D Game Programming Gurus* (2003); *Black Art of 3D Game Programming* (1995) | Программный растеризатор с нуля в стиле эпохи. |
| E6 | R. Nystrom, *Game Programming Patterns* (2014), <https://gameprogrammingpatterns.com/> | Game Loop, Update Method, Data Locality, Object Pool. |

## F. Web, WASM, браузер

| # | Источник | Статус | Что брать |
|---|---|---|---|
| F1 | Emscripten ChangeLog: <https://github.com/emscripten-core/emscripten/blob/main/ChangeLog.md> | ✅ | Актуально на 7.0.x (ноябрь 2026): `STACK_SIZE` 64 КБ с 3.1.27; `-pthread` вместо `USE_PTHREADS` с 6.0.1; `USE_WEBGPU` удалён в 4.0.18 (вместо него `--use-port=emdawnwebgpu`); SDL3 стабилен с 6.0.10; JSPI стабилен с 6.0.8; `IDBFS autoPersist` с 3.1.61. |
| F2 | Emscripten docs: Runtime environment / main loop: <https://emscripten.org/docs/porting/emscripten-runtime-environment.html>; SIMD: <https://emscripten.org/docs/porting/simd.html>; File System API; Asyncify; Pthreads | 🔎 | `emscripten_set_main_loop`. Ограничения SIMD: нет gather, особенности `swizzle`. |
| F3 | Keyboard Lock: <https://developer.chrome.com/docs/capabilities/web-apis/keyboard-lock>, MDN: <https://developer.mozilla.org/docs/Web/API/Keyboard/lock> | 🔎 | Только Chromium, только fullscreen и HTTPS, нужен жест пользователя. Долгое нажатие Esc — выход. |
| F4 | MDN Pointer Lock API (опция `unadjustedMovement`) | — | «Сырой» ввод мыши без ускорения ОС. |
| F5 | WebGL2 Fundamentals — эмуляция палитровой графики: <https://webgl2fundamentals.org/webgl/lessons/webgl-qna-emulating-palette-based-graphics-in-webgl.html>; Khronos `texelFetch`: <https://registry.khronos.org/OpenGL-Refpages/es3/html/texelFetch.xhtml> | 🔎 | R8 и R8UI индексы, `texelFetch`, только `NEAREST`. |
| F6 | coi-serviceworker: <https://github.com/gzuidhof/coi-serviceworker> | ✅ репо | Заголовки COOP и COEP на статическом хостинге (GitHub Pages), чтобы получить `SharedArrayBuffer` и потоки. |

## G. Библиотеки-кандидаты (лицензии проверены по LICENSE в репозиториях)

| Библиотека | Лицензия | Назначение |
|---|---|---|
| miniaudio — <https://github.com/mackron/miniaudio> | Public Domain (Unlicense) **или** MIT-0 | Микшер, 3D-звук, WebAudio-бэкенд, декодеры WAV, FLAC и MP3 |
| stb (stb_image, stb_vorbis, stb_truetype…) — <https://github.com/nothings/stb> | MIT **или** Public Domain | Загрузка PNG и OGG, шрифты |
| earcut (JS) / earcut.hpp (C++) — <https://github.com/mapbox/earcut>, <https://github.com/mapbox/earcut.hpp> | ISC | Триангуляция секторов. Для C11 нужен порт около 700 строк. |
| libtess2 — <https://github.com/memononen/libtess2> | SGI Free Software License B 2.0 | Запасной триангулятор для «кривых» секторов (так делает Raze) |
| TinySoundFont — <https://github.com/schellingb/TinySoundFont> | MIT | MIDI через SoundFont (SF2) |
| Nuked-OPL3 — <https://github.com/nukeykt/Nuked-OPL3> | **LGPL 2.1** | Точная эмуляция OPL3 (звук Sound Blaster). Учесть LGPL при статической линковке. |
| GGPO / GGRS | MIT / MIT-Apache | Rollback (опционально, позже) |
| MagicaVoxel `.vox` spec — <https://github.com/ephtracy/voxel-model> | спецификация | Формат вокселей для собственных ассетов |
| Bisqwit portal engine (порт на SDL2/C99) — <https://github.com/assyrianic/Bisqwits-Portal-Render-Engine> | см. репозиторий | Минимальный учебный портальный рендер на ~1000 строк; оригинальное видео: Bisqwit, *Creating a Doom-style 3D engine in C* |
