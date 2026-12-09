# 05. Работа с картами FPSC/BIMA (.fpm) — AltitudeEditor-cli

Инструмент: `C:\FPSC Maped` (Altitude Editor, Qt 5.15 / MinGW 8.1 32-bit). Добавлен модуль
`src/MapEditOps.h/.cpp` и три команды CLI. Скилл для Claude: `C:\Users\Wolf4\.claude\skills\fpsc-map\SKILL.md`.

До изменений AltitudeEditor умел сохранять только `map.ele` (сущности): правки сетки сегментов в файл не писались.
Теперь сетка, оверлеи и банки сегментов/сущностей читаются и пишутся напрямую в исходных массивах DBPro,
поэтому при сохранении ничего не теряется.

## Команды
```
AltitudeEditor-cli --dump-map <map.fpm> [--out f.json] [--no-entities]
AltitudeEditor-cli --ascii-floor <map.fpm> [слои|all] [--full]
AltitudeEditor-cli --edit-map <in.fpm|new> <ops.json> <out.fpm> [--files <Files>] [--fpg <name.fpg>]
```
Сборка: `C:\FPSC Maped\build`, `ninja FPSCMapViewerTool FPSCMapViewer` (PATH: `C:\Qt5\Tools\mingw810_32\bin`,
`C:\Qt5\Tools\Ninja`, `C:\Qt5\5.15.2\mingw81_32\bin`). Список операций — в скилле.

## Формат .fpm (проверено на CloseContacts.fpm)
ZIP с ZipCrypto, пароль `mypassword`. Внутри:

| Файл | Формат |
|---|---|
| `header.dat` | 8 × int32: layermax(20), maxx(40), maxy(40), olaylistmax, multiplayer, 0,0,0 |
| `map.fpmb` | DBPro `save array` map(layermax,maxx,maxy): int32 тип(0), int32 N, N × (int32 индекс, int32 значение), int32 −1 |
| `map.fpmo` | то же, mapolay(): индекс списка оверлеев клетки (0 — нет) |
| `map.fpml` | то же, olaylist(olaylistmax,50) as DWORD (тип 6); элемент (i,t) = i + t·(olaylistmax+1); список 0 не используется |
| `map.seg` | int32 N + N строк с CRLF: пути `.fps` от `segments\`; индекс в банке с 1 |
| `map.ent` | то же для `.fpe` от `entitybank\` |
| `map.ele` | сущности, версия 218 (разбор — `EntityParser.cpp`, расширенные блоки — WASP `FPSC-Game.DBA` ~34345) |
| `map.way` | int32 число нитей, (count,start,finish)…, int32 число точек, (x,y,z float, link, index)… |
| `cfg.cfg` | камера редактора (3 float + int), nogridsmart, artmode, select, путь проекта, **FPG** (профиль игры), shroudsize, layershowsingle |

Индекс клетки: `i = layer + x·21 + y·21·41`.
Значение клетки (mapid): `sel<<20 | scaler<<16 | ground<<14 | rotate<<12 | orient<<10 | symbol<<4 | tile`.
`tile` 1–15 + `rotate` кодируют стены (таблица `makemaskfromtile`), `ground` 0 — комната, 2 — плита потолка,
`symbol` 1 — нет пола, `orient` — поворот самого сегмента/оверлея (0 верх, 1 право, 2 низ, 3 лево).
Маска стен: L=0x80, T=0x40, R=0x20, B=0x10, внутренние углы LT=8, RT=4, RB=2, LB=1 («верх» — y−1).

## Правила редактора, перенесённые в код (FPSC-MapEditor.dba)
- Покраска комнаты (`_gridedit_addtogridmap`, режим AUTO): маска 0xF0 минус стороны, где сосед той же `ground`
  существует; затем `considercorners`, `filtercorners`, обратная таблица `returntamask`.
  Потом два прохода по соседям 3×3 (`_gridedit_updatetile`): у соседа убирается стена к новой клетке
  (или добавляется, если клетку удалили).
- Оверлей (`_gridedit_addolay_map`): список до 51 записи на клетку, один и тот же сегмент с той же ориентацией
  не дублируется. Новый индекс — первый свободный, массив растёт на 100 с перекладкой.
- Сущности сегмента (`_gridedit_addsegmententities`): для частей `partmode=3` смещение offx/offz
  поворачивается `orient` раз как (x,z)→(z,−x), центр клетки (x·100+50, −(y·100+50)), Y = offy+50+layer·100;
  у overlay-сегментов сдвиг на 1 единицу к стене; координаты **усекаются до целых** (переменные редактора — int);
  ry = roty части + orient·90; `editorfixed=1`, `staticflag=0`.
- Новая сущность из .fpe заполняется как `_entity_fillelementfromprofile` + умолчания `_entity_loaddata`
  (rateoffire 85, spawnangle 90, spawnatstart 1, ext[42]=1 — так у всех 692 сущностей CloseContacts).

## Проверка
- Прогон без операций: все 9 файлов архива CloseContacts побайтно совпадают с исходными.
- Повторная установка трёх дверей CloseContacts: позиция, поворот, скрипты и прочие поля сущности совпали
  с тем, что записал редактор. Отличия — только имена/звуки, которые автор менял вручную, и phyweight/phyfriction
  (редактор считает их по размеру меша).
- Перекраска 37 изолированных прямоугольных комнат из 40 карт mapbank на пустой карте: 25 совпали клетка
  в клетку. Остальные 12 содержат ручные правки (внутренние стены, клетки без стен или без пола).
- **Потолок** (исправлено 2026-12-08, раньше вывод был ошибочным — сравнение шло только по закрашенному слою):
  редактор (`_gridedit_drawsingletile`, «auto ceiling») при покраске полного сегмента-комнаты (partmax ≥ 16, есть пол,
  ground 0, режим AUTO) ставит на l+1, если там пусто, клетку того же сегмента с `ground=2`, tile 6, без стен
  (режим «только пол»). Потолок комнаты — это roof-часть сегмента (`visroof`, offy −51) клетки слоя **выше**;
  движок показывает её всегда, кроме symbol=1. Нет клетки сверху → нет потолка в игре (так было в первой
  версии doortest). В `mapbank.fpm` над 30 из 31 клетки слоя 5 стоят такие плиты/верхние сегменты.
  В инструменте `room` ставит плиту по умолчанию (`ceiling:false` — не ставить), `erase` снимает плиты ground 2/tile 6 над стёртым.
- **Не проверено:** что BIMA-редактор открывает карту, созданную с нуля (`new`), и собирает из неё уровень.

## Тестовый уровень дверей
`Files\mapbank\BlackHelm\doortest.fpm` (собран инструментом, ops: `C:\BlackHelm\maptest\doortest.json`).
Слой 5, четыре комнаты 3×3 `sciencepack\labroom.fps` в ряд по x 2–13, y 10–12, между ними двойные стены и двери:
обычная `Door Armoury (auto)` (x4), `BlackHelm\Door Armoury PM2 (auto)` (x7), `PM3` (x10), все повернуты вправо.
Player Start в (2,11), белый свет в каждой комнате, FPG `Slipgate_D1.fpg`.
Над всеми 36 клетками — плиты потолка на слое 6 (пересобрано 2026-12-08: первая версия была без потолка;
старая копия — `maptest\doortest_noceiling.fpm`). Standalone-сборка: `builds\DoorTest` (см. 06).
AltitudeEditor видит 4 зоны и порталы Z1→Z2→Z3→Z4 через двери, `--check-leaks`: 0 проблем.
Дальше — по `04_test_level.md`: открыть в редакторе, Build Game, `prepare_test_build.py`, F10/F9.

## Ограничения
- Путевые точки (`map.way`) сохраняются как есть, правка не реализована.
- Свет/зоны создаются как сущности-маркеры; надёжнее клонировать из шаблонной карты (`template`).
- Префабы и копирование кусков карт не реализованы.
