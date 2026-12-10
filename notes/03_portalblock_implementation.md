# portalblock — реализация (BIMA v3.5)

Дата: 2026-12-08. Статус: собрано, движок запускается, команда работает (по логу); визуальная проверка отсечения — за автором.

## Состав
| Файл | Что это |
|---|---|
| `tools/dbpro_exe.py` | чтение/запись exe DBPro и `_virtual.dat` (пересборка без изменений даёт байт-в-байт исходный файл) |
| `tools/patch_portalblock.py` | патчер `FPSC-Game.exe` v3.5: добавляет FPI-действие `portalblock` |
| `src/BlackHelm/BlackHelm.cpp` (+ `.def`, `build.bat`) | `BlackHelm.dll` (x86, MSVC 2022): перехват обхода порталов и логика блокировки |
| `build/FPSC-Game_portalblock.exe` | патченный движок v3.5 |
| `src/BlackHelm/out/BlackHelm.dll` | собранная DLL |
| `test/Level1/` | тестовая копия `Slipgate Build\Data\Level1` с патченным exe, DLL и изменёнными скриптами дверей |
| `test/orig_scripts/` | оригиналы изменённых скриптов |

Сборка:
```
python tools\patch_portalblock.py "C:\Program Files (x86)\The Game Creators\FPS Creator\FPSC-Game.exe" build\FPSC-Game_portalblock.exe
src\BlackHelm\build.bat
```

## Как работает
### Патч движка (`_virtual.dat`)
- В конец машинного кода дописаны две вставки со своими релокациями DBPro.
- Вставка A (конец подпрограммы заполнения ключевых слов, код `0x13e694`):
  `actword$(1900) = "portalblock"`; если слот DLL 237 пуст — `load dll "BlackHelm.dll", 237`.
  ID 1900 свободен; парсер FPI перебирает `actword$(0..1984)`, поэтому новое слово распознаётся без других правок.
- Вставка B (диспетчер действий: последний `jmp endselect` по `0x193456` перенаправлен):
  при `type = 1900` — `call dll 237, "BH_PortalBlock", e, entityelement(e).x, .y, .z, aiactionseq(seq).value`.
- В таблицу функций добавлен `?_CallDLL@@YAXHKKKKKK@Z` (DBProSystemDebug.dll), в таблицу строк — 3 литерала.

Семантика релокаций подтверждена по загрузчику stub (0x4057b8…0x405a03):
1 — функция плагина, 2 — литерал, 3 — переменная (4/8/0xC/0x10 — служебные), 4 — константа, 5 — **всегда rel32** (`val − site − 4`), 6 — таблица 8.

### BlackHelm.dll
- Грузится движком через `load dll` и в `DllMain` патчит в памяти `DBProBasic3DDebug.dll` (проверяя байты перед патчем):
  - `RVA 0x3f207`, `0x427dc`: вызов теста «бокс портала во фрустуме» → `HookBoxTest`;
  - `RVA 0x427a8`: на глубине 0 второй обход пропускал тест — заменено на `Depth0Stub`.
- Портал отсекается, если его центр по горизонтали ближе `r` к позиции двери, а высота двери попадает в вертикальный размах портала (± `r`).
- `BlackHelm.ini` рядом с exe: `log=1` (лог `BlackHelm.log`, статистика каждые 5 с), `debugkey=1` (F7 включает и выключает блокировку, F8 выгружает граф; клавиши задаются `togglekey`/`dumpkey` — коды VK; видимые порталы пишутся в `BlackHelm_portals.txt`).
- Счётчики: FPS — `?GetDisplayFPS@@YAHXZ` (DBProSetupDebug.dll, то же, что `screen fps()`), полигоны — `?GetStatistic@@YAHH@Z(1)` (Basic3D, то же, что `statistic(1)`).
  При `debugkey=1` раз в секунду они пишутся в лог и в заголовок окна игры: `FPS 55 | polys 6586 | portalblock ON (F9)`.
  FPS в BIMA ограничен примерно 60 кадрами, поэтому для сравнения ON/OFF надёжнее число полигонов.

## v2: закрытая дверь как окклюдер (2026-12-08, собрано, в игре ещё не проверено)
Причина: в CloseContacts только у 2 дверей из 12 есть портал прямо в проёме. visportalmode этого не меняет
(04, прогон 3), поэтому проверка «портал рядом с дверью» (v1) почти ничего не отсекала.
- Дверь — прямоугольник в плоскости стены. Плоскость — линия сетки 100, на которой стоит сущность (x или z,
  допуск ±2; позиции дверей в BIMA сдвинуты на 1 к краю клетки). Ширина 100 (`portalblock=1`) или 2N
  (`portalblock=N`, N ≥ 2). Высота — слой сущности `[floor, floor+100]`, floor = ⌊(y+1)/100⌋·100.
- Портал пропускается, если из глаза текущего обхода все его углы лежат за плоскостью двери (или на ней)
  и проецируются внутрь прямоугольника (допуск 1). Плоский портал даёт 4 угла, наклонный — 8 углов бокса.
  Отсечение верное при любой разбивке BSP: всё, что видно через такой портал, видно только сквозь закрытую
  дверь. Портал в самом проёме — частный случай (углы на плоскости).
- Глаз: место 1 (`0x3f207`, метод CUniverse) — `[[this+0x74]+0xa4]`, this в `[ebp-8]` (та же точка уходит в
  SetupPortalFrustum). Место 2 (`0x427dc`) и глубина 0 (`0x427a8`) — первый аргумент функции `0x42561` `[ebp+8]`.
  Перехваты: `Site1Stub` / `Site2Stub` (naked) кладут указатель в `g_eye` и прыгают в `HookBoxTest`.
- Если плоскость не определилась (сущность не на линии сетки), работает старая проверка v1 (центр ≤ r).
- **Нельзя на прозрачных дверях** (стекло, например `OfficePack\DoorsGlass\LiftDoors1` в CloseContacts, e=19/20):
  за закрытой стеклянной дверью пропадёт видимое.
- Лог: `portalblock ON … door plane x=500 half=50 y=500..600`, `blocker e=N first occlusion: … eye=(…)`,
  `eye check (box test): eye=(…)` — первые 3 глаза (сверить с позицией игрока), в stats — `blocked=… (occluder …)`.
- Проверка до игры: `tools/occluder_sim.py` (модель на Python по F10-дампу) и `src/BlackHelm/test/occl_test.cpp`
  (тот же код DLL на том же дампе). Результаты совпадают. На cc_base: 11 из 12 дверей отсекают от 2 до 301
  портала в зависимости от точки камеры (e=73 — скрытая сущность на y=−19350).
- Прежняя версия сохранена: `src/BlackHelm/BlackHelm_v1_radius.cpp.txt`, `out/BlackHelm_v1_radius.dll`.

## FPI
```
portalblock=1     ; закрытая дверь шириной 100 (v1: радиус 60)
portalblock=N     ; N>=2: полуширина двери N (v1: радиус N)
portalblock=0     ; снять блокировку
```
Можно вызывать каждый кадр в «закрытом» состоянии: повтор с той же позицией ничего не делает.
Шаблон правки скрипта двери (пример `autodoor.fpi` из теста):
```
:state=0:portalblock=1                       ; ПЕРЕД строкой открытия
:state=0,anywithin=100:state=1,setframe=0,sound=$0,portalblock=0
...
:state=3,frameatstart=0:state=0,setframe=0,portalblock=1
```

## Результаты проверки (2026-12-08, test/Level1)
- Патченный exe v3.5 запускается с данными уровня, собранного v3.4; уровень загружается и играется.
- `BlackHelm.dll` загружается, перехваты ставятся (`hooks installed`).
- При загрузке уровня 12 дверей выполнили `portalblock=1` и передали позиции.
- Перехват обхода вызывается: ~300 проверок порталов в секунду. В точке старта блокировок 0: дверных порталов в кадре нет.
- **Не проверено:** что при взгляде на закрытую дверь портал отсекается и что открытие двери возвращает отрисовку.

## Проверка автором (2026-12-08, 19:45) и дамп портального графа
- Автор погулял по уровню и переключал F9: **ни одного отсечения** (`blocked=0` всё время).
- За сессию движок проверил всего 50 разных порталов, ни один не лежит в дверном проёме.
- `statistic(1)` («полигоны») скачет 282 ↔ 35 862 ↔ 282 — метрикой не годится; ориентир — FPS.
- F10 (новое в DLL) выгружает весь граф: `test/Level1/BlackHelm_universe.txt`. Указатель `CUniverse*` — глобал `RVA 0xbbc24`;
  зоны — `vector` по `+0x1b4` (begin `+0x1c0`, end `+0x1c4`), порталы зоны — `vector` по `+0x70` (begin `+0x7c`).
  В Level1: 172 зоны, 894 портала. Порталы — проёмы в плоскостях стен BSP; типичный размер 100 × (100…600).
- Совпадения портала с плоскостью двери: строго в проёме (центр ≤ 60, размер ~100×100) — только у 2 дверей из 12 (e=74, e=210);
  у e=315/342 ближайший портал в соседней клетке (70 единиц). Пересчитано `tools/door_portals.py` (см. 04, прогон 3).
  У остальных портала в проёме нет вообще.

### Причина
Сегменты дверей — overlay (`visoverlay = 1` у всех door-сегментов библиотеки; 2684 сегмента из 5661 — overlay).
По коду `_universe_construct` overlay-сегмент получает `tportalblocker = 0`: его стены **не режут** BSP, поэтому проём
двери не становится порталом, и комнаты по обе стороны связаны через другие порталы. Перехватывать на таких дверях нечего.

> Уточнение 2026-12-08 (прогон doortest, см. 04): у overlay-двери портал в проёме **может быть**. В doortest он
> есть у обычной Door Armoury (auto), а `portalblock` его находит и отсекает. Портал зависит от того, как BSP режет
> соседние стены, а не только от `tportalblocker` двери. visportalmode=3 делает дверь сплошной и ломает видимость.
> Прогон 3 (CloseContacts): с visportalmode=2 у всех дверей граф порталов не изменился вообще — «Решение» ниже не работает.

### Решение (нужна проверка)
В `.fps` сегментов дверей (копии) прописать `visportalmode = 2` → `tportalblocker = 1` (BIMA v3.5 читает ключ — строка
`'visportalmode'` есть в коде). Тогда стены дверного сегмента режут BSP, проём становится порталом, и `portalblock` его ловит.
Требует пересборки уровня в редакторе; после неё проверить F10-дампом, что в проёмах появились порталы, и что нет новых «утечек».

## Отладочные клавиши и Slipgate (2026-12-08)
- Раньше были F9/F10. В Slipgate `setuplevel.fpi` F9 (scancode 67) — быстрое сохранение, F10 (68) — быстрая
  загрузка. Теперь F7/F8, можно переопределить в `BlackHelm.ini`: `togglekey=`, `dumpkey=` (коды VK).
- **Ошибка в скрипте установки** `FPS Creator\Files\languagebank\english\gamebank\Slipgate\setuplevel.fpi`
  (в готовой `C:\Slipgate Build` её нет). «Выход» в меню переделан на
  `:state=4,hudselectionmade=5:makesvar=Closed 1 Closed,savesvars,state=7` + `:state=7:quitgame,destroy`,
  а F9 тоже ставит `state=7` (быстрое сохранение по таймеру). Срабатывает строка выхода — **игра закрывается
  вместо сохранения**. Так «падала» тестовая сборка. В лог DLL при этом приходит штатная выгрузка
  (`process detach (FreeLibrary)`), исключений нет. В тестовых копиях `test/cc_base`, `test/cc_pm2` выход
  перенесён на state=30. **В установке исправлено так же (2026-12-08, по просьбе автора)**: выход теперь через
  state=30. Оригинал сохранён в `C:/BlackHelm/backup/setuplevel.fpi.install_orig`. В других языках установки
  такой ошибки нет.
- В DLL добавлены: лог исключений (`EXCEPTION … модуль+смещение, регистры` — первые 8) и строка
  `process detach` при выгрузке, чтобы отличать падение от штатного выхода.
- Проверка глаза (2026-12-08, cc_base): все проверки идут через место 1. Глаз — реальная камера: при появлении
  игрок падает с (1360 1458 −3845) до (1360 658 −3845).

## v2, первый прогон в CC_Base (2026-12-08, 23:27, F7)
- Хук работает: s1 вызывается каждую секунду, глаз — реальная камера, s2/d0 не вызывались, noeye=0. 12 блокеров с правильными плоскостями.
- Строк «first occlusion» нет, полигоны при ON и OFF одинаковые (6534 / 15057 / 25006).
- Причина не в коде. Пока блокировка была ON (35.9–47.5 с), камера стояла в стартовом коридоре (1360, 659, −3845). Ближайшая дверь, e=55, была в ~530 единицах.
- Офлайн-прогон той же логики по точкам глаза из лога отсекает только порталы проёмов дверей 74 (723/731) и 210 (565/686). Обход от старта до них не доходит.
- Нужен прицельный тест: подойти к закрытой двери **74** (1000, 450, −2850, этаж 400) или **210** (150, 550, −3600, этаж 500) и переключать F7 ON/OFF. У остальных 10 дверей своего портала в проёме нет, и v2 через них ничего не отсечёт. Это структурное ограничение: прямоугольник двери 100×100 не накрывает порталы размером с комнату.

## Известные ограничения / риски
- Блокировки не сохраняются в сейв; после загрузки сейва их восстановят строки `:state=…:portalblock=1` в закрытых состояниях.
- Радиус по умолчанию (60) рассчитан на дверь шириной в один сегмент (100). Для широких или смещённых дверей нужен `portalblock=N`.
- `BlackHelm.dll` должна лежать рядом с `Level.exe` (сейчас вручную; можно встроить в оверлей exe).
- Перехват завязан на конкретный `DBProBasic3DDebug.dll` (md5 `50bcbb4e…`). При другой версии DLL перехват не ставится (в логе будет ERROR), игра работает как раньше.

### v2, второй прогон CC_Base (2026-12-08, 23:31)
- F7 нажат один раз в 23:31:56, ещё у старта, и выключил блокировку. Всю прогулку она была OFF. blocked=0 (occluder 0) во всех строках. Камера оставалась на этаже 600 (y≈660); до дверей 74/210 (этажи 400/500) игрок не дошёл.
- Автор видел «просвечивающие» стены около (1239, 659, −3197). BlackHelm там ничего не отсекал (OFF, blocked=0), так что это не v2. Нужна сверка с чистой сборкой `builds\CC_Base`.

### Тестовые копии и эталон: отличия (2026-12-08, после жалобы «визуал странный, медленнее»)
- Эталон `C:\Slipgate Build\Data\Level1\Level.exe` — движок **v3.4** (`_virtual.dat` md5 64474ef5). Все сборки `fpsc_build.py` и патченые копии в `test\` — **v3.5** из установки (`_virtual.dat` 4cd02760). Остальные 39 DLL оверлея, включая `DBProBasic3DDebug.dll` (50bcbb4e), одинаковые; отличаются только программа движка и stub.
- В эталоне есть dgVoodoo (`D3D9.dll` + `dgVoodoo.conf`, OutputAPI=bestavailable, Adapters=all) и `alsoft.ini`. В наших сборках их не было, поэтому они шли через родной D3D9 драйвера AMD.
- В `setup.ini` эталона `systemmemorycapoff=1`, в наших не было. Остальные ключи `[GAMERUN]` совпадают (xboxmag 25 против 0.25 — геймпад, не влияет).
- Видеокарта у обоих одна и та же — встроенная AMD Radeon 610M (см. 07). Медленнее не из-за карты.
- В `test\cc_base`, `cc_pm2`, `doortest` докопированы `D3D9.dll`, `dgVoodoo.conf`, `alsoft.ini` и добавлен `systemmemorycapoff=1`. Движок остаётся v3.5: `patch_portalblock.py` привязан к смещениям v3.5. Для v3.4 патч нужно портировать по `disasm/engine_disasm.txt`.

### Runtime Error 118 at line 45375 when starting test\cc_base (2026-12-08, 23:37)
- **Cause: line endings in `setup.ini`.** At 23:36 I added `systemmemorycapoff=1` with Git Bash `sed -i`, and it silently converted the whole file from CRLF to LF. The DBPro engine cannot read `setup.ini` with LF and crashes at startup (line 45375 = 0xb13f in v3.5, title page code).
- Verified by elimination (launches with `__COMPAT_LAYER=RunAsInvoker`, criterion: in `BlackHelm.log` the DLL unloads ~20 ms after loading on error):
  - removing `D3D9.dll`, `systemmemorycapoff` or any of the Slipgate state keys (`Loading`, `LevelJump`, `LevelHasStarted`, `Closed`, ...) does not help;
  - the same file with CRLF starts.
- The Slipgate state keys are harmless; the game writes them itself.
- **Rule: never edit FPSC `setup.ini` (and other engine ini/fpi) with `sed -i` from Git Bash.** Only edit them in Python in binary mode, keeping `
`.
- Fixed: `setup.ini` in `test\cc_base`, `cc_pm2`, `doortest` is back in CRLF, with `systemmemorycapoff=1`, without the state keys. `D3D9.dll` (dgVoodoo) is in `cc_base`. `cc_base` and `cc_pm2` start.
- The game writes its own entity `.bin` caches into `Files\entitybank` at startup. That is normal.

### F8 dump on the author's level data (2026-12-09, 00:12)
- 172 areas, 894 portal records, the same as on our build. Only doors **74** and **210** have their own doorway portal (`door_portals.py`), so the conclusion holds.
- e=74: «Classroom Door with glass(use)» (sciencepack classdoor3), floor 400, cell (9,28): the restroom door with the stalls.
- e=210: «SDoor» (door_c_emboss, part of the «Door Control Room (emboss)» overlay), floor 500, cell (1,36), next to the vault door (Door Vault (use)), with a red light above it.

### Editor portals vs engine portals, CloseContacts (2026-12-09)
- New CLI command: `AltitudeEditor-cli --dump-viszones <map.fpm>` prints the editor's rooms (vis zones) and the openings between them (door / window / exterior). Comparison script: `tools/editor_vs_engine_portals.py <viszones.txt> <test dir>`. Results: `maptest/cc_viszones.txt`.
- Editor: 24 zones, 31 openings, 14 of them doors. Engine (F8 dump on the author's level data): an exact 100×100 doorway portal at 9 openings, a wider coplanar portal at 4, nothing at 18.
- Door openings with an exact portal: 6.
  - (9,28) e=74 — had portalblock;
  - (1,36) e=210 — had portalblock;
  - DoorX e=120 (`doorremote_silent.fpi`) — no portalblock before;
  - Control Door e=26 (`doorkey_blue.fpi`) — no portalblock before;
  - Airlock_doors_RED e=34 (`airlock_door_redkey.fpi`) — no portalblock before;
  - Airlock_doors e=186 (`airlock_door_remote.fpi`) — no portalblock before.
- The other 8 door openings (doors 16, 17, 55, 119, 315, 342, 352, and the opening at (5,36)) have no doorway portal in the engine. v2 cannot help there; the BSP does not split along those doorways.
- In `test\cc_base` portalblock was added to `doorremote_silent`, `doorkey_blue`, `airlock_door_redkey`, `airlock_door_remote` (originals in `backup\cc_base_scripts`). Blockers: 16.
- `MakeRect` tolerance widened from ±2 to ±5 (DoorX stands at x=497), same in `occluder_sim.py`. All 16 blockers get a door plane.
- FPS at the start with the author's level data + dgVoodoo: 40–43 (before: 23–28).

### All doors in CloseContacts and why some have no portal (2026-12-09)
- 28 door entities on the map (`maptest/cc_dump.json`). With portalblock in `test\cc_base`: 17. Added `doorremote_lift.fpi`: Door1 at (1399, 650, −3850) is the door right at the start, and it has an exact doorway portal.
- **Exact doorway portal: 7 doors** — 74, 210, 120 (DoorX), 26 (Control Door), 34 and 186 (airlocks), Door1 by the start.
- A wider coplanar portal: Classroom (default_suspend, 300×200), door_g_u (x=600, 400 wide).
- No portal: 16, 17, 55, 119, 315, 342, 352, the lift doors 19/20, door_a, the wooden breakable door, both Kasseyus doors at z=−2200, Corridor3 Door2, door_f at x=200, door_e_k at x=2100.
- **Why there is none.** A BSP split plane is taken only from the polygons of segments that cut the BSP (`tportalblocker` ≠ 0). A door is an overlay segment with `tportalblocker = 0`: its polygons are not splitters, and the room wall in that cell edge is removed. The doorway plane can only appear as the continuation of a coplanar wall next to it, if the BSP picks that wall as a splitter **before** other planes have cut the wall line. Around the "empty" doors the dump shows the opposite: the space is already cut by perpendicular planes (e16: portals at z=−2300 and z=−2400 along the corridor sides) and horizontal ones (y=600, the floor of the next level). The doorway piece of the wall plane ends up in a sub-space with no polygons of that plane, so there is nothing to split on, and both sides of the door belong to the same area.
- PM2 (`tportalblocker = 1` on the door) did not change the graph (run 3), PM3 seals the doorway. A way to make the engine split exactly along the doorway is still to be found, e.g. an invisible "hint" quad in the doorway plane or a patch of the BSP splitter choice in `_universe_construct`.

## v3: zone culling from map.fpmb (zones=1, 2026-12-09)

Works with the standard FPSC editor and build: it uses only files a built game already has, plus portalblock calls from the door scripts.

**Code:** `src/BlackHelm/Zones.inc`, included in BlackHelm.cpp. Ini key `zones=1` is the default; `zones=0` turns it off.

**Room graph**, built once per universe (when the universe pointer changes):
- The grid comes from `Files\levelbank\testlevel\map.fpmb`: 21 layers × 41 × 41 cells. World mapping: x = cx·100, z = −cy·100, y = layer·100.
- Walls come from the tile and rotation table (`BASE_WALLS`, as in VisZoneManager::isMaptileWallPresent).
- Overlays (windows, doors) are not in fpmb. Openings are found from the engine instead:
  - a portal lying on a cell edge that the tiles call a wall;
  - a cell edge that lies strictly inside the box of a BSP area. Area box: area+0x00 min xyz, area+0x0c max xyz, checked against all 894 portals of CloseContacts. A window often has no portal because the area passes through it.
- Vertical link from layer l to l+1: the upper cell is empty or has symbol == 1.

**Doors:**
- Every closed door with portalblock=1 that stands on a 100-grid line cuts its cell edge(s).
- When a door's state changes, the connected components are rebuilt (flood fill over about 38k cells).
- Doors that do not call portalblock are never cut, which is the safe choice. Decorative door models with default.fpi stand in windows (CloseContacts Corridor 2 Door 1/1a) and stay open.

**Test per portal:**
- The test applies to planar portals only.
- Points are sampled 5 units past the portal, on the side away from the eye, on a grid of up to 25 units, inset 2 units from the edges.
- The portal is skipped only if every sample point lies in a component that differs from the eye cell's component.
- Outside the grid, or when unsure, the portal stays visible.
- The v2 occluder still works alongside it.

**Offline check:** `tools/rooms_windows.py` with the reference level1.zip, cc_dump.json, cc_viszones.txt and cc_universe_raw.txt (dumpraw=1):
- no Altitude Editor zone is split;
- 12 of 13 editor window portals connect rooms. The 13th is Door1, a lift door that the editor places as a window overlay, and it is cut correctly;
- 9 door portals separate zones.

**Unattended run in CC_Base** (2026-12-09 00:57):
- `map.fpmb loaded, 526 cells`, `68 wall edges opened`, `16 closed doors on the grid, 15 components`;
- at the start, in the lift, all portals behind closed Door1 are culled by the zone test (86–90 per second);
- after Door1 opens: 14 components and nothing blocked;
- FPS 39–45, the same as before; no exceptions.

**Known issue:** the glass lift doors LiftDoors1 (OfficePack\DoorsGlass, e19/20) use doorremote.fpi with portalblock. When closed they cut the zone behind the glass, so the lift is not drawn through the glass. This was already true for v2. Fix: give glass doors a door script without portalblock, for example a copy of doorremote.fpi without the portalblock lines.

**Not checked:** walking through the level with a visual check that no visible room disappears. This needs the user.

### test/cc_base synced with the reference Files (2026-12-09 01:13)
- Missing exit switch: see 08 (Test copies). Files now match `Slipgate Build\Data\Level1\Files`.
- portalblock was added again to the reference versions of 9 scripts: autodoor, doorkey, doorkey_blue, doorremote, dooruse, doorremote_silent, doorremote_lift, airlock_door_remote, airlock_door_redkey. CRLF is kept.
- The reference doorkey_blue.fpi has no `ACTIVATEIFUSED=1`, which the old copy had.
- backup/cc_base_scripts holds the originals of the 4 airlock/lift/silent scripts, which match the reference. backup/cc_base_files_before_sync holds the whole old state.
- Unattended start: zones work, the lift descends, Door1 opens, FPS 47–60 (before: 40–45).

### Walk 2026-12-09 01:15: slowdown in the lower room (area 128)
- The switch works. The player got through the airlock, Control Door 352, door 55 and door 315. No exceptions.
- Slowdown on floor 5 near (150, 559, −3700), engine area 128 (x 100..300, z −3800..−3700):
  - portal tests: 11–22 thousand per second, against 300–1200 elsewhere;
  - FPS: 18–29;
  - with F7 (no culling) the same: 11–23 thousand tests, FPS 21–34.
- Cause: the portal graph there is very dense. From area 128 there are 65 thousand simple portal paths of depth 8 and 2.1 million of depth 10. From the lift room (area 38) there are 68 and 117. The engine walks paths without a "visited" mark, so the cost grows with the number of paths. The level geometry (many small BSP areas from the overlays) and the engine cause this, not BlackHelm.
- Cost of the hook itself, ini `log=1` (QPC, now in the log every second as `time: hook X ms/s, engine box test Y ms/s`):
  - about 1.1 µs per test (0.43 ms/s at about 380 tests);
  - the engine box test is about 0.5 µs;
  - at 20 thousand tests per second the hook costs about 22 ms/s, about 2% of the time.
- Hook speed-ups:
  - keys are polled once per GetTickCount tick, not twice per test;
  - BlackHelm_portals.txt is written only with the new ini key `portallist=1` (it used to do a linear scan per test whenever debugkey=1).
- A possible next step for the dense room: cut repeat visits to the same area within one frame. It is not safe in general, because another path may bring a wider frustum. It needs a careful check.

## Cutting repeat visits in the portal walk (dedupe, 2026-12-09)

**Disassembly of the walk.** Function `0x3f11c` is a thiscall on CUniverse, with arguments (prevArea, depth, area).
- `0x3d225(depth, area)` marks the area. Meshes are drawn once per frame: the mesh stamp at +0x3ec is compared with the frame counter `universe+0x15c`.
- For each portal of the area:
  - `0x3b5b6`: the portal faces away from the eye (axis code `portal+4`, ±x/±y/±z);
  - the target must not be prevArea;
  - box test `0x2097e` against frustum[depth] (6 planes of 16 bytes at RVA 0xfcb08 + depth·0x60);
  - frustum[depth+1] = `0x2053e`: planes through the eye and the portal edges, plane 0 = the portal plane, plane 1 copied from level 0. Each plane is replaced by the parent's plane if the portal point is not inside the parent plane (> ~1);
  - the target must not already be on the current path (array `universe+0x160`);
  - recursion, at most 18 deep.
- So the engine walks every simple path. Only the walk itself repeats, not the drawing.

**Rule** (`Dedupe.inc`): within one frame (counter `universe+0x15c`), a portal already accepted at depth ≤ current depth is not walked again.
- A later visit through the same portal builds a frustum from the same portal edges, cut by a parent's planes, so it is not wider than the first visit's in practice. With a deeper start, the depth limit also shrinks.
- This is a heuristic, not a proof: the "on the path" exclusions differ between visits. Hence the shadow mode below.

**Ini keys:**
- `dedupe=0` off;
- `dedupe=1` apply the rule;
- `dedupe=2` shadow: walk as usual, but count the areas that only the would-be-cut walks reach in that frame. The log shows these as `lost areas`; the first 20 are named. For the rule to be safe this must be 0;
- `dedupekey` (default F6) cycles 2 → 1 → 0 → 2.

The log shows a `dedupe=` line every second (frames, walks cut, would cut, lost). The frame counter runs at about 2× FPS (about 108 a second at 54 FPS), so the walk runs about twice per frame.

**Unattended start (dedupe=2 and dedupe=1):** no errors. In the lift and the room below, would cut = 0 (few paths there). The real check is room 128 on floor 5, which needs the user.

### dedupe test in room 128 by the user (2026-12-09 01:36) - result: do not use
- With F6 in room 128 (eye 128, 559, −3710):
  - dedupe=1 cut portal tests from 31–44 thousand to 4.6–6.3 thousand per second, about 7 times fewer;
  - FPS stayed the same, 25–38 in every mode (0, 1 and 2), and also with F7.
  - So the portal walk is not what limits FPS in this room. The cost is in drawing what is visible: GPU, dgVoodoo, lights, entities. This needs its own investigation.
- Shadow mode (dedupe=2) showed 17–80 "lost" areas per second, 1–8 per frame. So the rule sometimes cuts walks that are the only route to an area, and it is not safe.
- Decision: the default stays `dedupe=0`. The code stays for experiments.

## FPS overlay (overlay=1, 2026-12-09)
- `Overlay.inc` hooks IDirect3DDevice9::Present (vtable slot 17). The device comes from `?GetDirect3DDevice@@YAPAUIDirect3DDevice9@@XZ` in DBProSetupDebug.dll. It checks once a second and hooks again if the device changes.
- It draws with `Clear` rectangles on the back buffer using a 3×5 font, with no D3DX. Viewport, scissor and render target are saved and restored.
- Lines:
  - `FPS n`, counted from Present calls; green ≥50, yellow ≥30, red below 30;
  - `PT` portal tests per second, `ZN` zone-blocked portals per second, `PB` F7 state, `DD` dedupe mode;
  - `LOST` in shadow mode.
- Ini keys: `overlay=1` (on by default when debugkey=1), `overlayscale=3`. The user confirmed it is visible on screen.

## Why room 128 is slow: the GPU (2026-12-09)

**Tools** (BlackHelm.dll; Overlay.inc and Profiler.inc):
- Render counters at Present: draws/prims/RT switches per frame, CPU time between Presents, time inside Present (waiting for the GPU). They appear in the log line `render:` and in the overlay's third line.
- `profile=1`: sampling profiler of the render thread (about 600 samples/s, EIP + EBP chain), with the top entries in the log every `profilesec` seconds.
  - First version hung the game: during the suspension it read the stack under __try, the exception went into VehLog (Log + GetModuleHandleEx), and the suspended main thread held the CRT/loader lock.
  - Now nothing is taken during the suspension: reads are checked with VirtualQuery, and VehLog ignores the profiler thread.
- F9 / `autocapture=N`: one-frame capture into BlackHelm_frame.txt. For each draw: RT, prims, pixels (occlusion query), GPU time (timestamp queries; dgVoodoo supports them), blending/alpha test/z, ps/vs/texture.

**Measurements (CloseContacts, 1920×1080):**

| Place | FPS | CPU ms | Present ms | Draws | Prims |
|---|---|---|---|---|---|
| Lift | 50 | 16–17 | 2–3 | ~165 | ~50k |
| Room 128 (143, −3688) | 30–32 | 22–24 | 9–12 | ~300 | ~64k |
| Corridor at airlock (1650, −3500) | 30–32 | 30–32 | ~1 | ~430 | ~107k |

- Room 128: the profiler shows 21–24% of samples in ntdll+0x78690 (waiting for the GPU in Present), against 6% in the lift.
- Capture (maptest/frame_room128.txt against maptest/frame_lift_start.txt):
  - 70% of GPU time goes to the level-geometry shader (DrawPrimitive, opaque);
  - about 3.7–5.5 ns per pixel;
  - 4.0 million pixels per frame, about 2× the screen, because already drawn pixels are drawn over again (draws are grouped by texture, not front to back): 14.7 ms;
  - in the lift: 1.2 million pixels, 6.6 ms.
- The scene is also drawn a second time at full resolution (RT1, 70 draws, about 2 ms; glow), followed by a downscale chain 256×192…1×1 (bloom/luminance, about 1 ms).
- The corridor at the airlock is CPU-bound instead: 430 draws, Basic3D. A separate matter.

**Root cause:** the game draws on the integrated **AMD Radeon 610M** (see 07), not on the RTX 5070. 4 ns/px is that GPU's limit with this shader.
- Test with `Adapters = 2` in dgVoodoo.conf of the test copy: the game did not start (exited before BlackHelm.dll loaded; on a laptop the discrete GPU probably has no display output). The original config is restored (backup/cc_base_dgVoodoo.conf.orig).
- Next steps:
  - check through the Windows GPU setting for the exe (needs the user's permission);
  - for players: export NvOptimusEnablement / AmdPowerXpressRequestHighPerformance from the exe (07, option 3);
  - possible engine-side savings: lower resolution; draw level geometry front to back or with a depth pre-pass (halves the shaded pixels in room 128).

## Glass door blocks the view through it (2026-12-10, test\cc_lm2)
- Seen by the user in play: through the window of the closed door e=225 at (999, 447, -2850) ("Classroom Door with glass(use)", `sciencepack\doors\classdoor3_use.fpe`, script `dooruse.fpi`, which calls portalblock) the room behind is not drawn: sky and a strip of ceiling. In the log this door is "portalblock ON e=74": the `e` in BH_PortalBlock is the engine's entity element number, not the map's entity index.
- Bench camera at (943, 459, -2829), yaw 90 (`benchcam`), shots: the same with `unisort` off and on, and with `zones=0`; the room appears with `blocking=0` (F7 off). So the occluder test of the closed glass door removes the portals behind it. Not related to `unisort`/`fxreuse`.
- This is the documented limitation ("do not use portalblock on see-through doors"); `dooruse.fpi` gives every door that uses it a block, glass or not.
- New test keys: `blocking=0` (start with F7 off), `benchopen=e,x,y,z`.
- **Fix: `glassdoors=1` (default, GlassDoor.inc).** Before BH_PortalBlock creates a blocker it asks whether the door is see-through. The door's object is the one within 1 unit of the position the script passes. The diffuse texture (stage 0) of each of its meshes is read: one mip level no wider than 256 is locked read-only and its alpha decoded (ARGB, DXT1 punch-through, DXT3, DXT5). At least 0.5% of texels with alpha < 128 = glass, and the door never blocks. The mesh transparency flag (sMesh+0x411) is no use: FPSC turns it on for every mesh.
  - Done once per door when its script first closes it at level start; all doors of that frame share one scan of the object list. CloseContacts: 1527 objects, 181 see-through, 212 textures, 14.9 ms once. Both "Classroom Door with glass" doors (e=17, e=74, classdoor2.dds DXT5, 18.1% clear) are found; the other 10 doors still block (lift doors are DXT1 without punch-through).
  - Shot from the bench camera: the room behind the window is drawn with `glassdoors=1`, sky with `glassdoors=0`.
  - Engine layout used: object list `[base+0xBBC00]`, sObject +0 mesh count, +8 sMesh**; sMesh +0x37C texture count, +0x388 sTexture[] (stride 0x148, +0x104 IDirect3DTexture9*); +0x411 transparency, +0x414 alpha test (from `SetTransparency` / `SetAlphaTest`). Object position exports: `?GetXPositionEx@@YAKH@Z` (float bits), existence `?GetExist@@YAHH@Z`.
