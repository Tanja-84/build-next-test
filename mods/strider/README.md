# Мод «Шагоход» (strider)

Пример мода M6: **новый враг без пересборки движка** — своя модель, свои спрайты, своё
поведение и карта с ним. Всё сделано штатными инструментами проекта; ассетов чужих игр нет
(ADR-0001).

| Файл | Что это |
|---|---|
| `src/make_strider.py` | генератор low-poly модели из коробок (своя модель) |
| `strider.obj`, `strider.mtl` | модель: позы `walk_a`, `walk_b`, `fire`, `pain`, `die1..die3`; цвета привязаны к рампам палитры (`bn_ramp`) |
| `strider.lua` | враг: держит дистанцию, обходит игрока боком, бьёт очередью из трёх сгустков плазмы; при гибели роняет аптечку |
| `mod.txt` | состав мода для движка |

Собранный мод (`<build>/mods/strider/`, цель CMake `mod_strider`):

```
spritebake strider.obj --object walk_a:8 --object walk_b:8 --object fire:8 --object pain:1 \
           --object die1:1 --object die2:1 --object die3:1 --size 64 --pic 1000 --pack strider.bntiles
bnmaptool gen slice slice.bnmap
bnmaptool sprite slice.bnmap strider_slice.bnmap 1000:1600:-5500:512:48 1000:4400:-5200:1024:48 1000:2300:-8300:512:48
```

Тайлы: 1000–1007 шаг A, 1008–1015 шаг B, 1016–1023 выстрел (по 8 направлений, `ROT8`),
1024 боль, 1025–1027 падение.

Запуск:

```
build_next --mod build/native-release/mods/strider          # native
build_next.html?mod=strider                                  # браузер (рядом со страницей — mods/strider/)
build_next --mod … --dev                                     # F5 — перечитать strider.lua на лету
```

Поменять модель: `python3 mods/strider/src/make_strider.py`, затем пересобрать цель
`mod_strider` (движок не пересобирается). Поменять поведение: правка `strider.lua` и F5.
Руководство по сценариям — `docs/scripting.md`.
