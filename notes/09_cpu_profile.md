# 09. Почему FPS низкий на RTX: процессор, а не видеокарта

Дата: 2026-12-09. Тестовая копия `test\cc_base`, игра на RTX 5070 (см. 07).

## Замер прохода пользователя
- 62 с игры: в среднем 31 FPS (от 1 до 53). Время в `Present` 1,2–1,6 мс — видеокарта простаивает.
  Процессорная часть кадра 18–40 мс (до 130 мс на рывках) при 150–580 draw call и 17–150 тыс. треугольников.
  Узкое место — главный поток движка.
- Профайлер (`profile=1`, выборка 1 мс), доли кадра до исправлений:
  `NtUserPeekMessage` 10–15%, движок DBProBasic3D 25–33%, физика ODE 12–16%, d3dx9_31 10–14%
  (установка параметров эффектов и матриц на каждый draw), ожидание в `Present` ~5%, открытие файлов ~2%.

## Найдено и исправлено
- **Обработка сообщений Windows.** Ядро DBPro (`dbprocore+0x10B0`, цикл `PeekMessage/Translate/Dispatch`)
  вызывается из множества команд: около 2100 раз за кадр (~120 тыс./с), хотя сообщений приходит ~50 в секунду.
  Исправление в `src\BlackHelm\Diag.inc`: если очередь только что была пуста, повторные проверки в течение
  `peekthrottle` мкс (по умолчанию 1000) сразу отвечают «сообщений нет». Вызовов стало ~6 на кадр.
  Старт уровня: 48–53 → 57–64 FPS, процессорная часть кадра 18–20 → 15 мс.
- **Проверки существования файлов.** Каждый кадр игра проверяет `post-depthoffield.fx` (его нет) и
  `water\Bubble.png` через `DoesFileExist` (dbprocore) и `DB_FileExist` (DBProFileDebug), ~2% кадра.
  Кэш ответов (`existcache`, мс) сделан, но **выключен по умолчанию**: с 250 мс игра при загрузке падала с
  `Runtime Error 8204 - File is not open at line 42197` — скрипты создают файл и сразу проверяют его наличие,
  а кэш отвечал по-старому. Включать нельзя.

## Что осталось (без одной крупной причины)
- После исправления профиль ровный: ожидание в `Present` ~5%, вызовы d3dx из движка (параметры эффектов,
  `D3DXMatrixRotation*`), физика ODE, собственный код отрисовки DBProBasic3D. Каждое — 1–6%.
- Дальше выигрыш возможен только в коде самого движка: меньше draw call (на тяжёлых участках 400–580),
  меньше установок параметров эффектов на draw. Это отдельная большая работа.

## Проход пользователя после исправления PeekMessage (13:12, 52 с)
- В среднем 45 FPS. Медленные места 33–44 FPS при 270–570 draw call и 60–125 тыс. треугольников,
  процессорная часть кадра 21–28 мс, `Present` по-прежнему ~1,1 мс. Видеокарта всё ещё простаивает.

## На что уходит кадр по командам DBPro (профайлер, «внутри какой команды был скомпилированный скрипт»)
| Доля | Что |
|---|---|
| 52–57% | `Sync` — отрисовка кадра движком |
| 8% | `SetEffectConstantV` — скрипт сам ставит константы шейдеров каждый кадр |
| 5% | физика `ODE_Update` |
| 4–6% | собственный код скомпилированного скрипта (логика игры) |
| 3% | `FileExist` — скрипт каждый кадр проверяет `Bubble.png` и `post-depthoffield.fx` |
| 2% | `GetStaticVolumeCast` (лучи по статике), 1,3% `AIUpdate`, ~1,5% строки/сравнения строк |
| 10% | не удалось отнести (код без кадров стека) |

Внутри `Sync`: собственный код DBProBasic3D 41%, ожидание (`ZwWaitForSingleObject`) ~10% кадра,
d3dx9_31 13%, d3d9/dgVoodoo 13%, драйвер NVIDIA 4%. В списке движка 2577 объектов и 11 513 мешей —
функции по `+0x1E40`, `+0x5A04` каждый кадр проверяют флаги всех мешей (см. ниже: отсечение по порталам при этом работает).

Итого: логика игры (скрипт, физика, ИИ) — около четверти кадра; больше половины — отрисовка в `Sync`,
и почти вся она — работа процессора: обход тысяч объектов, установка эффектов и состояний на каждый draw.

## dgVoodoo нужен
- Без `D3D9.dll` dgVoodoo (родной D3D9 драйвера NVIDIA) тот же старт даёт 24 FPS вместо 62,
  процессорная часть 38–43 мс.
- Update 2026-12-23: the old number was probably taken on the AMD; see the measurements at the end of this file. By default builds go without dgVoodoo (the author's decision), `--dgvoodoo DIR` adds it.

## Инструменты
- Профайлер теперь показывает имена экспортов системных DLL и таблицу
  «библиотечный/системный код ← код игры, который его вызвал».
- `diag=1` в `BlackHelm.ini`: каждые 5 с строка `diag:` — вызовы `PeekMessage` в секунду и на кадр, сколько
  пропущено ограничением, `CreateFileA` в секунду и какие файлы открываются.
- В лог исключений добавлен разбор стека (`  stack:`).

## Обход объектов в Sync (2026-12-09)
Кадр на старте с выключенным профайлером: 14,0 мс, 66 FPS.
- **Скрытые объекты.** `DrawObject` (`+0x3F65`) вызывается ~2270 раз за кадр, из них ~2210 — объекты, скрытые
  `hide object` (флаг `+0x488`). Он сначала строит мировую матрицу (`CalcObjectWorld`), потом проверяет флаг.
  Исправление `skiphidden` (по умолчанию 1; проход пользователя 2026-12-09 — ничего не пропало) (`src\BlackHelm\Render.inc`): для скрытых сразу возврат. 14,0 → 13,2 мс, 66 → 70 FPS.
  Порталы и фрустум при этом работают: из 422 показанных объектов до `DrawObject` доходят ~60.
- **Анимация** (`UpdateObjectAnimation` из `+0x23E1`): ~61 объект, 0,6 мс за кадр, почти все на экране — не лишняя.
- **Проходы по всем 11 513 мешам** (`+0x5961`/`+0x1E34`, `+0x5A04`: флаги «буфер изменён») — ~1 мс, оставлены.
- `diag=1` дополнительно пишет `render: DrawObject per frame by site ...` и `render: animation per frame ...`.
- Профайлер (`profile=1`) сам отнимает ~5 мс кадра; FPS сравнивать только с `profile=0`.
- Внутри `Sync` профайлер теперь показывает долю по модулям, горячие адреса и цепочку вызовов Basic3D,
  а для всего кадра — «внутри какой команды DBPro был скрипт» (с разбором `mov reg, imm32; call reg` компилятора DBPro).

## Из чего состоят draw call (старт, 204 draw call за кадр, 2026-12-09)
`diag=1` пишет строки `draws:` (вызовы состояний устройства, сколько из них повторных, время) и
`render: SetEffectConstantV ...`.
- Кто рисует: 105 — сетки объектов внутри `DrawObject` (`DBProBasic3DDebug+0x3E0C`), 88 — статическая
  геометрия уровня (`+0x3E43`, вне `DrawObject`), 11 — спрайты/HUD (`DBProSpritesDebug+0x1464`).
- Вызовы устройства (dgVoodoo) дешёвые: ~9700 установок состояний за кадр (около половины повторяют
  стоящее значение: `SetSamplerState` 3656 из 4542, `SetRenderState` 1215 из 1513, константы пиксельного
  шейдера 2325 из 2902 регистров) — всего ~0,8 мс; сами draw call — ~0,85 мс (с затратами на замер).
  Фильтр повторных состояний дал бы ~0,3 мс — мало.
- Дорого то, что вокруг draw call: работа движка на сетку (эффект d3dx Begin/BeginPass/End, матрицы,
  проверки) — порядка 20 мкс на draw call против ~8 мкс в самом устройстве. Поэтому время кадра растёт
  вместе с числом draw call: 200 → 500 draw call даёт 13 → 25 мс.
- **Скрипт и `SetEffectConstantV`.** Скрипт каждый кадр проходит по всем загруженным эффектам и в каждый
  записывает 22 глобальные константы (свет, туман, вспышка): 5430 вызовов за кадр, 1,2 мс. Каждый вызов
  дважды ищет параметр по имени, отмечает его как «заданный пользователем» (`+0x1CEBC`) и пишет значение.
  Исправление `effcache=1` (по умолчанию, `Render.inc`): если для того же эффекта и имени значение не
  изменилось с прошлого раза, вызов сразу возвращается; при изменении — полный исходный путь. Кэш
  сбрасывается раз в секунду. Пропускается ~5350 из 5430 вызовов. A/B (две пары, `diag=0`):
  12,86 → 12,22 мс, ~71 → ~74,5 FPS.
- Итог на старте сейчас: ~12,2 мс, ~74 FPS.

## Как уменьшать число draw call (варианты, не сделано)
1. Сначала замер в тяжёлых местах (`diag=1`): доля объектов и статики среди 400–570 draw call.
2. Если основная доля — объекты: декоративные сущности в режиме static (FPSC вливает их в статическую
   геометрию при сборке уровня), одинаковые объекты — общий меш (instance), слияние соседних одинаковых.
3. Если статика: при загрузке уровня склеить сетки видимых областей с одним материалом в общие буферы
   (большая работа: свои буферы, своя отрисовка областей, совместимость с порталами).
4. Уменьшить работу движка на draw call: не начинать/заканчивать эффект заново, если следующая сетка
   использует тот же эффект и технику (нужна сортировка по эффекту внутри списков отрисовки).

## Тяжёлые места: тестовая камера (2026-12-09)
`benchcam=x,y,z[,yaw]` в `BlackHelm.ini` (`Render.inc`): перед каждым `Sync` камера 0 ставится в точку и
поворачивается на 10°/с (или стоит под углом yaw). Логика игры остаётся у игрока — меряется только отрисовка.
В лог раз в секунду `bench: yaw N`. Для обычной игры ключ не ставить.
- Проход пользователя 14:12 (`diag=1`): провалы до 35–45 FPS у (1530–1670, 659, −3200…−3550), 386–559 draw call,
  22–27 мс. В тяжёлые 5 с: статика 223–254 draw call, объекты 112–116, текст `DBProTextDebug` 40–105 (по 2 draw
  call на вызов `Text`), анимация 140–160 объектов 1,6–1,9 мс.
- Камера в (1532, 659, −3219), yaw 290: 441 draw call (статика 316, объекты 114, спрайты 11), 95 тыс. треугольников,
  **16–17,5 мс, 55–59 FPS** — это чистая отрисовка. Стартовый вид ~200 draw call — 12,2 мс, т.е. ~20 мкс на draw call.
- Значит, из 22–27 мс у игрока ~17 мс — отрисовка, остальные 6–10 мс — логика рядом с игроком (анимация
  персонажей, физика, ИИ, вывод текста), её в тестовой камере нет.
- Склейка статики по материалу почти ничего не даст: 316 draw call статики — 283 уникальных сочетания
  (tex0, tex1, tex2, шейдеры), хотя разных основных текстур во всём кадре 37. Различаются лайтмапы (их на уровне ~158).
  Склеивать имеет смысл только после сведения лайтмапов в атласы (пересчёт вторых UV статики при загрузке).
- `autocapture=N` + строки `site ...` в `BlackHelm_frame.txt`: на каждый адрес вызова — число draw call и уникальных
  материалов (с вершинным буфером и без). `diag=1` теперь ещё пишет `text: ...` — какие строки печатает `Text`.

## Статика рисуется дважды; что за «анимируемые» объекты (2026-12-09)
`diag=1` пишет `draws: per render camera: ...` (draw call по камере `GetRenderCamera` и цели отрисовки) и
`render: universe renders per frame ...`.
- **Два прохода уровня.** Постобработка BIMA: камера 0 рисует сцену в картинку 1920×1080 (тяжёлый ракурс: 295
  draw call, из них 231 кусок статики). Затем камера 3 рисует в основной кадр: снова уровень и объекты (~100 draw
  call, 85 кусков статики), потом цепочку bloom (256×192 … 1×1), потом полноэкранную непрозрачную склейку без
  теста глубины — она закрашивает всё, что камера 3 нарисовала до неё. После склейки — оружие и спрайты.
- **Исправление** `skippostuniverse=1` (`Render.inc`, перехват вызова `CUniverse::Render` по `+0x7D3D`): если
  уровень рисуется в основной кадр камерой `postcamera` (по умолчанию 3), а в этом кадре он уже был нарисован
  в цель размера основного кадра, — пропустить. Камера 3: 117 → 24 draw call. A/B (`diag=0`, две пары):
  тяжёлый ракурс 441 → 348 draw call, 15,4 → 13,8 мс, 61 → 66 FPS; старт 204 → 174, 12,34 → 12,06 мс.
  По умолчанию в коде пока 0 (ждёт проверки картинки), в тестовом ini включён.
- **Почему статики всё равно ~230 кусков.** Статика уровня нарезана по области × текстура × лайтмап; в тяжёлом
  ракурсе через порталы видно много областей: 231 разный вершинный буфер, 87 основных текстур, 86 лайтмапов,
  100 кусков меньше 64 треугольников (30 — меньше 16).
- **«140–160 анимируемых объектов» — это не движущиеся объекты.** Так движок называет проход по всем видимым
  показанным объектам (`UpdateObjectAnimation`), почти каждый стоит 2–5 мкс. Реальная цена — 3 объекта, ~0,85 мс
  в тяжёлом ракурсе: объект 16103 (105 сеток, кадр меняется — вероятно, оружие игрока с руками) 0,41–0,47 мс,
  10459 (7 сеток, анимированный персонаж) 0,26–0,29 мс, 10123 (41 сетка, «играет», но кадр не меняется) 0,15 мс.
  `diag=1` пишет `render: animation top objects: obj N: ... us`.
- **Повторная анимация.** Шаг анимации выполняется для каждой камеры: оружие игрока (объект 16103, 105 сеток)
  видно и камере 0, и камере 3, поэтому его кости пересчитывались 2 раза за кадр с тем же кадром анимации
  (2 × ~0,2 мс). Исправление `animonce=1` (по умолчанию, `Render.inc`): второй `UpdateObjectAnimation` в том же
  кадре при неизменном `+0x4D8` пропускается. Тяжёлый ракурс (две пары, `diag=0`): 14,05 → 13,18 мс, 65 → 69 FPS.
  `diag=1` пишет `render: animation by render camera: ... | skipped repeats N`.

## Боевые сцены: логика вышла вровень с отрисовкой (2026-12-09)
- Проход пользователя 15:05 (`diag=0`): просадки до 42–44 FPS в 15:07:56–15:08:04 — кадр 21–22,6 мс при 360–470
  draw call; в 15:07:50 49 FPS при 161 draw call (19 мс) — значит, там дорога не отрисовка.
- Строка `render: FPS` теперь всегда пишет `Sync without Present` (отрисовка движком), `outside Sync` (скрипт,
  физика, ИИ — всё между кадрами) и `worst frame`. Перехват `Sync` ставится всегда (`Render.inc`, `SyncHook`).
- Старт после всех исправлений: Sync 5,2 мс, вне Sync 6,4 мс — логика уже не меньше отрисовки.
  Профайлер на старте вне `Sync`: физика ODE (лист `DBProODEDebug` 19% выборок, `ODE_Update` 7%),
  `SetVector4` 6% (скрипт перед каждой из 5430 `SetEffectConstantV`; список векторов короткий — 5, дорога сама
  команда), `GetStaticVolumeCast` 2,5%, `FileExist` 2,4%, `ProcessMessages` 2%, строки (`EqualLSS`, `Left`, `Lower`) ~3%.
- `postpass` (по умолчанию 0): пропуск для камеры 3 обходов всех объектов/мешей (`+0x5961`, `+0x23E1`, `+0x5A04`
  из `Update`). Две пары A/B — разница в шуме (≤0,3 мс), оставлено выключенным.
- `profilems=N` — интервал выборки профайлера; при 4 мс он отнимает ~2,4 мс кадра (вместо ~5 при 1 мс).
- **Боевой проход пользователя 15:27 (профайлер 4 мс).** Бой 15:28:17–36: 34–45 FPS, отрисовка (`Sync`) 10–14,5 мс
  при 340–470 draw call, вне `Sync` 11–12,8 мс; спокойно в том же проходе: `Sync` ~7,5, вне ~8,5 мс.
  Доли команд (среднее по отчётам, спокойно → бой): `Sync` 52% → 52%, `ProcessMessages` 2,7% → 5,7%,
  `SetVector4` 5,1% → 5,4%, `ODE_Update` 6% → 3,8%, лучи и пересечения (`GetStaticVolumeCast`, `GetStaticRayCast`,
  `IntersectObject`) 2,3% → 4,8%, `CenterText` 0,6% → 1%. В бою появляется `D3DXCreateEffect` (~0,8%) — эффекты
  компилируются во время игры; теперь каждая такая загрузка пишется в лог `fx: loaded during play: файл, мс`.
- **Сообщения мыши.** Строка `input:` (раз в 5 с, всегда): число настоящих `PeekMessage`, время в них, сообщения по
  кодам. Игра каждый кадр ставит курсор в центр (`PositionMouse` → `SetCursorPos`), даже если он уже там; Windows
  отвечает `WM_MOUSEMOVE`, и `PeekMessage`, который его застаёт, стоит здесь ~0,5 мс (время в ядре, ~80 раз в секунду
  = 40 мс/с). Пропускать само сообщение фильтром хуже (56–62 мс/с: «мышь сдвинулась» остаётся и обрабатывается
  на каждом вызове). Исправление `samecursor=1` (по умолчанию, `Diag.inc`, перехват `SetCursorPos` в
  `DBProInputDebug`): если курсор уже в этой точке — не звать. Старт (две пары): 40 → 2 мс/с в `PeekMessage`,
  11,45 → 10,82 мс, 79 → 83 FPS. Когда игрок двигает мышь, перемещения настоящие и остаются.
- Тест `nomousemove` (фильтр `WM_MOUSEMOVE`) удалён как неудачный.
- **Проход 15:48 (samecursor, без профайлера).** Бой 15:49:21–30: 40–51 FPS, `Sync` 9,4–11,2 мс при 263–473 draw
  call, вне `Sync` 8,9–12,8 мс. Эффекты во время игры не компилировались (строк `fx: loaded during play` нет).
  Мышь в бою: 100–145 `WM_MOUSEMOVE`/с и 88–107 мс/с внутри `PeekMessage` — ~2 мс на кадр, ~0,7 мс на сообщение
  (время в ядре). Сообщений больше, чем кадров: движок заглядывает в очередь ~9 раз за кадр и каждый раз забирает
  накопившееся движение.
- **Исправление `peekframe=1`** (по умолчанию, `Diag.inc`): после пустой очереди следующий настоящий `PeekMessage`
  только в следующем кадре (или через 16 мс — для загрузки без кадров). Windows сливает движения мыши до чтения,
  поэтому оно читается раз за кадр. Старт: 370 → 86 настоящих `PeekMessage`/с. В бою не проверено (мышь двигает
  только игрок).
- **Проход 15:52 (peekframe).** Отклик мыши, по словам пользователя, в норме. Мышь в бою: 37–71 `WM_MOUSEMOVE`/с
  вместо 100–145, 30–63 мс/с в `PeekMessage` вместо 88–107 (~1 мс на кадр вместо ~2). Одно чтение движения мыши
  по-прежнему стоит ~0,8 мс в ядре — на этой машине; возможная причина — перехватчики ввода антивируса (в процесс
  внедрён `klhkum` Kaspersky), не проверено. Бой: 41–52 FPS при 335–456 draw call, `Sync` 9–12 мс, вне `Sync` 8–11 мс;
  спокойные места 62–93 FPS.
- Что осталось в бою: отрисовка растёт с числом draw call (~20 мкс работы движка на draw call, само устройство ~8);
  логика — физика ODE, лучи ИИ, сам скрипт (`SetVector4` 5430 раз за кадр).

## Работа движка на один меш (DrawMesh, 2026-12-09)
`diag=1` пишет `render: DrawMesh per frame ...` (перехват `DBProBasic3DDebug+0x3497` и слотов vtable `ID3DXEffect`:
34 SetVector, 38 SetMatrix, 52 SetTexture, 63 Begin, 64 BeginPass, 65 CommitChanges, 66 EndPass, 67 End) и
`render: DrawMesh effects per frame ...`.
- Тяжёлый ракурс (тестовая камера, с затратами замера): 318 вызовов `DrawMesh`, 4,0 мс из 8,2 мс `Sync` (~12,6 мкс
  на меш). Внутри: `BeginPass` 215 раз, 1,1–1,25 мс (ставит шейдеры, состояния и все константы прохода: 4306 вызовов
  `SetPixelShaderConstantF` по одному регистру, 3684 из 5166 регистров — то же значение); `Begin` + `End` 196 раз,
  0,45 мс (`Begin` с флагами 0 — d3dx сохраняет и восстанавливает состояния); сами draw call 1,08 мс; установки
  состояний устройства 1,26 мс (из них много повторных: render state 1896 из 2345, sampler 5358 из 7626).
- Из 318 мешей 122 без эффекта, 196 с эффектом; тем же эффектом, что предыдущий меш, рисуются только 66
  (130 смен эффекта, 38 разных эффектов в кадре). «Не перезапускать эффект для соседнего меша» сэкономит ~0,3–0,4 мс.
- Остальные ~4 мс `Sync` — вне `DrawMesh`: обходы объектов, мировые матрицы, порталы, постобработка.
## Раскладка Sync по шагам движка (тяжёлый ракурс, 2026-12-09)
`diag=1` пишет `render: sync step ...` — таймеры на экспортах Basic3D, которые камеры вызывают каждый кадр
(`UpdateOnce` → `+0x80CF`, `Update` → `+0x7CEE`, `UpdateGhostLayer`, `UpdateNoZDepth`, `UpdateAnimationCycle`,
`StencilRender*`), и на вызовах внутри них; в скобках — доля камеры 3. С затратами замера (`Sync` 7,4 мс):
| Шаг | Камера 0 | Камера 3 |
|---|---|---|
| `UpdateOnce`: подготовка кадра, всего | 1,78 мс | 0,70 мс |
| — `+0x5961` обход объектов и флагов мешей | 0,44 | 0 (раз за кадр) |
| — `+0x70AE` пересборка и сортировка списка всех 2577 объектов | 0,38 | 0 (раз за кадр) |
| — `+0x7DF8` список видимых, проверка сфер | 0,32 | 0,29 |
| — `+0x23E1` проход анимации | 0,42 | 0,15 |
| — `+0x5A04` флаги всех 11 513 мешей | 0,22 | 0,26 |
| `Update`: статика уровня (universe) | 2,87 | 0 (skippostuniverse) |
| `Update`: список объектов A | 0,43 | 0,23 |
| `UpdateGhostLayer` (прозрачные) | 0,50 | 0,09 |
| `UpdateNoZDepth` (оружие, без глубины) | 0,29 | 0,16 |
| остальное (постобработка, спрайты, текст, DLL камер) | ~0,5 | |
- Статика 2,87 мс — это почти целиком `DrawMesh` (231 кусок × ~12 мкс): обход порталов сам по себе дешёвый.
- Вне `DrawMesh` ~3,5 мс разбиты на 6–8 частей по 0,2–0,6 мс: обходы всех объектов/мешей и списки камеры 3.
- `postpass` (пропуск `0x5961`/`0x23E1`/`0x5A04` для камеры 3) по этой раскладке даёт ≤0,4 мс — совпадает с A/B.

## Фильтр состояний d3dx: что выяснилось (2026-12-09)
- d3dx запускает эффекты движка с `Begin(flags 0)`: состояния сохраняются, а в `End` восстанавливаются через 5
  state block на эффект — ~980 `IDirect3DStateBlock9::Apply` за кадр (`d3dx9_31+0xFF355…0xFF3CF`), ~0,24 мс.
  Внутри `Apply` dgVoodoo ставит состояния мимо vtable устройства, поэтому фильтр повторных состояний на уровне
  устройства или менеджера состояний не может знать текущее состояние — сделать его нельзя.
- Менеджер состояний (`statemgr=1`, тест, `StateFilter.inc`) работает (через него идут состояния проходов), но
  сохранение/восстановление в `End` остаётся; выигрыша нет. По умолчанию 0.
- `fxnosave=1` (`D3DXFX_DONOTSAVESTATE`): 7,8 → 5,9 мс, но **зелёный экран** — состояния эффектов протекают на
  следующие меши и постобработку. Не использовать.
- `fxnosave=4` (не сохранять только состояния сэмплеров): снимок совпадает с эталоном (0,33% — шум, вращающийся
  пикап); одна чистая пара A/B: 7,05 → 6,71 мс, 65,6 → 69 FPS; вторая пара испорчена фоновой нагрузкой
  (`sidebar`, `git`). По умолчанию 0, ждёт проверки игрой.
- `diag=1` пишет `statefilter: ...` — число `Apply` за кадр и кто их вызывает.
- **Проход пользователя 18:54 с `fxnosave=4`:** картинка в порядке (по словам пользователя). По секундам с 350+ draw call:
  `Sync` 10,2 → 8,6 мс, 47 → 52 FPS, минимум 41 → 47 (сравнение с проходом 15:52; маршруты не одинаковые, проход
  короткий — 32 с). `fxnosave=4` сделан значением по умолчанию.

## Проверки файлов каждый кадр: кэш «всегда одинаковых» путей (2026-12-09)
- Игра каждый кадр проверяет 4 пути (`water\Bubble.png` есть; в папке dbpdata его нет; `post-depthoffield.fx` нет в обоих
  местах) — ~345 проверок/с. Одна проверка на этой машине стоит ~75–80 мкс, хоть через `CreateFileA`, хоть через
  `GetFileAttributesA` (дорого само обращение к файловой системе) — 24 мс/с, ~0,3 мс на кадр.
- `existfast=1` (по умолчанию): проверка через `GetFileAttributesA` без открытия — почти без выигрыша (25 → 22 мс/с).
- `existhot=100` (по умолчанию, `Diag.inc`): путь, который спросили 100 раз подряд с одним и тем же ответом,
  дальше отвечается из памяти (в лог: `files: ... answered from memory`). Файл, который скрипт только что создал
  и проверил раз, туда не попадает — поэтому ошибки 8204, как у старого `existcache`, нет. Старт (две пары):
  24 → 0,35 мс/с, кадр 10,7 → 10,0 мс, 85 → 90 FPS. Строка `input:` пишет `file exist checks N/s (from memory M/s)`.
- Ограничение: если бы скрипт 100 раз подряд ждал появления файла, а потом создал его сам, ответ остался бы старым.

## Загрузка уровня (2026-12-09)
- Запуск: ~4,5 с exe распаковывает себя в `%TEMP%\dbpdataN` (после убитого процесса папка остаётся — их уже 39, 1 ГБ),
  затем ~31 с загрузка уровня до первого кадра.
- Профайлер (теперь пишет с загрузки DLL): >50% загрузки — `LoadEx` (картинки) → d3dx, 16% `LoadNodeTreeObjects`,
  10% `LoadEffectEx`.
- `texlog=1` (`TexLoad.inc`): 8871 загрузок текстур, 20 с в d3dx; 1383 разных файла. Главная причина — игра просит
  2048×2048 DDS размером 1024×1024 (качество текстур), и d3dx распаковывает DXT, уменьшает фильтром и пакует заново
  (~240 мс на файл). Плюс повторные загрузки тех же файлов (пути с `\` и `\` — разные строки).
- `texfast=1` (по умолчанию): у DDS с полной цепочкой мипов нужный уровень берётся из файла
  (`D3DX_SKIP_DDS_MIP_LEVELS`, фильтры NONE) — ~1 мс вместо ~240. Проверено: размер и число уровней совпадают.
- `texcache=1` (по умолчанию): повторная загрузка того же файла (путь нормализован) с теми же аргументами получает
  уже созданную текстуру (AddRef); кэш отпускает свои ссылки через 120 кадров без загрузок.
- Итог: загрузка 31,6 → 21,5 с; d3dx 20 → 11 с. Снимок стартового вида: отличие 0,13% пикселей, только кромка оружия
  (мип из файла вместо пересчитанного).
- Осталось: ~575 DDS без мипов (уменьшение + построение мипов при каждом запуске) — лечится мипами в самих файлах
  или дисковым кэшем готовых текстур; `LoadNodeTreeObjects`, `LoadEffectEx`.
- `texdisk=1` (по умолчанию): текстура, которую d3dx пересобирал дольше 10 мс (уменьшение, мипы, пересжатие),
  после загрузки сохраняется готовым DDS в `%LOCALAPPDATA%\BlackHelm\texcache` (рядом `.inf` с исходной информацией о
  файле, её получает игра). Ключ — путь, размер и дата исходного файла и аргументы загрузки, так что изменённый файл
  кэш не обманет. Следующие запуски берут готовый DDS с фильтрами NONE. Запуски: 22,1 с (запись 208 текстур, +0,4 с),
  14,5 с, 14,1 с. Кэш ~500 файлов, 132 МБ. Снимки совпадают с исходной загрузкой (отличия — только покачивание оружия,
  как между двумя обычными запусками). Удалить кэш безопасно — он соберётся заново.
- Загрузка уровня итого: 31,6 → 14,1 с (со второго запуска).

## Мипы при сборке игры (buildmips, 2026-12-09)
- `BuildMips.inc`: в режиме сборки (`FPSC-Game.exe -b` / `-bl<N>`) BlackHelm перехватывает `CopyFileA` в
  `DBProFileDebug.dll`. Каждой DDS, скопированной в билд без полной цепочки мипов, достраивается цепочка
  (d3dx на NULLREF-устройстве: верхний уровень filter NONE, нижние — D3DX_DEFAULT, как раньше делала игра при загрузке).
  Файл заменяется, только если размер, формат и полная цепочка сходятся, а верхний уровень совпадает байт в байт.
  Исходники в `entitybank` / `texturebank` не трогаются. Ключ `buildmips` (по умолчанию 1) в `BlackHelm.ini` установки.
- Для этого в установку FPS Creator положены патченный движок (`build\FPSC-Game_portalblock.exe` → `FPSC-Game.exe`),
  `BlackHelm.dll` и `BlackHelm.ini` (log=1, buildmips=1). Оригинал: `C:\BlackHelm\build_backup\engine_orig\FPSC-Game.exe`.
  Движок установки теперь патченный и для «Test Game» редактора.
- Сборка CloseContacts (`builds\CC_Mips`, шаблон `Slipgate Build\Data\Level1\setup.ini`): 590 DDS скопировано,
  440 получили мипы (+86 МБ, 7 с в сборке), 145 уже были с мипами, 5 оставлены (необычный формат, `*_N.dds` оружия, alpha.dds).
- Честная пара (та же сборка, в `cc_nomips` обработанные DDS заменены исходниками, texdisk=0): загрузка 20,8–23,4 с →
  12,5–12,9 с. Картинка: на глаз не отличается (42% пикселей отличаются, но >8 уровней — 1%; мип из файла вместо
  пересчитанного при загрузке).
- Игра, собранная патченным движком, без `BlackHelm.dll` рядом показывает окно Error (~25 с после старта). Поэтому:
  `fpsc_build.py` кладёт DLL рядом с exe; и сам BlackHelm при сборке, когда движок копирует `FPSC-Game.exe` в
  `<имя>.exe`, кладёт рядом `BlackHelm.dll` (+ ini) — для сборок из редактора. Проверено сборкой doortest: в логе движка
  «BlackHelm.dll put beside it: ok», собранная игра стартует и грузит DLL без окна ошибки.
- Внимание: `builds\CC_Mips` собран с шаблоном Slipgate Build — освещение и стартовое оружие отличаются от старого
  `builds\CC_Base` (FPS там ниже, 43 против 85, из-за другой сборки, не из-за мипов).

## Level loading: models and image checks (2026-12-09, test\cc_lm2)
- Profile with the new key `profilefocus=Module.dll:export` (leaf/owner tables only for samples inside that DBPro command). `LoadNodeTreeObjects` (DBProGameFX, 19-20% of loading) spends its time in kernel file calls:
  - `D3DXGetImageInfoFromFileA` from DBProImageDebug (`GetTextureCore` twice per texture, `LoadFullTex`, `GetImageFileExist` with info = NULL as a validity check): 26 018 calls per CloseContacts load, 23 076 of them for files that do not exist, 0.53 s.
  - Basic3D's universe/object loaders read files with `ReadFile` 4-12 bytes at a time: about 350 000 kernel reads per load.
- **infocache=1** (default, LoadIo.inc): the answer of `D3DXGetImageInfoFromFileA` is kept per normalized path. Failures are kept only while loading: the table is dropped 120 frames after the last call, so a file written during play is seen. Result: 1 504 real calls instead of 26 018, 0.12 s instead of 0.53 s; load 11.8/11.4 s -> 10.7/10.8 s; shots identical within run-to-run noise.
- **Rejected: buffering Basic3D's ReadFile** by hooking CreateFileA/ReadFile/SetFilePointer/CloseHandle in its import table. It worked (350 000 reads -> 482 buffer fills, about -0.6 s), but Kaspersky deleted the freshly built DLL. The DLL must not intercept kernel file calls; the code was removed.
- **uniread=1** (default, LoadIo.inc): instead, one engine function is patched. Almost all of those reads (349 242) come from the universe loader `DBProBasic3DDebug+0x40B40`, which reads `levelbank\testlevel\universe.dbu` (6.8 MB) field by field. Its `call [CreateFileA]` (+0x40B67) and `call [CloseHandle]` (+0x410D8) become calls into BlackHelm, and `mov esi, [ReadFile]` (+0x40B7C) loads BlackHelm's reader instead; bytes are checked first, no import table is touched. The open reads the whole file with one ReadFile, the 31 read sites copy from memory, the close frees it. Load (two pairs) 11.4/11.0 -> 11.0/10.6 s; shots identical within noise. Kaspersky left this DLL alone. Off in build mode.
- Build mode (` -b` on the command line): all runtime shortcuts (texcache, texfast, texdisk, fxcache, infocache, existhot, fxnosave, effcache, skiphidden, animonce) are forced off. With them on, the lightmapper produced broken lightmaps (see 06).
## Startup before the level: what the 4.7 s are (2026-12-10, test\cc_lm2)
Measured from outside (a watcher polls `%TEMP%\dbpdataN` and the process module list every ~3 ms; BlackHelm.dll is loaded only later by the program):
| Time from launch | What |
|---|---|
| 0.08-0.78 s | stub writes 47 files into a new `%TEMP%\dbpdataN`: `_virtual.pck` (28 MB) and then `_virtual.dat` (20 MB, unpacked from it, 0.1-0.58 s), 39 plugin DLLs, .fx files |
| 0.86-2.15 s | the program loads the 39 plugin DLLs from that folder, ~33 ms each |
| 2.15-4.72 s | D3D9/dgVoodoo device and window, engine start, until the program loads BlackHelm.dll |
- **The DLL loads are slow because the files are new.** The same 39 DLLs loaded by a test exe (`LoadLibraryA` in game order): from a folder written earlier 0.12 s; from a fresh copy of it 1.28 s (twice). The copy itself takes 40 ms. So ~1.2 s per launch is the first-load check of freshly written executables, almost certainly Kaspersky (its `klhkum` is injected into the game); EnhancementsFREE.dll alone ~120 ms.
- The stub never reuses a folder: every launch takes the next free N and writes everything again; a killed or crashed game leaves its folder (113 folders, ~3 GB in `%TEMP%` here).
- **Correction after trying it:** the 1.2 s from the test exe do not show up in the game. With extraction skipped, the program still spends ~30 ms per plugin DLL (0.49 -> 1.72 s for the 39 DLLs): that is DBPro's own work per plugin (reading its command table), not the check of new files.
- **`tools/stub_reuse.py` (stub patch, tried, not used in builds):** the stub picks `%TEMP%\dbpbh_<exe size>_<exe time>`, skips copying and unpacking when the marker `bh_<N>` matches the number of files there, writes the marker after a successful unpack, and no longer deletes the files at exit or wipes the folder at start. Code in the zero slack of `.text` (`tools/stub_cave/cave.c`, no relocations); the overlay does not move. Worked: first launch extracts 47 files and writes `bh_47`, later launches reuse them, the level loads normally.
- **Gain, fair A/B (both exes warmed, 4 pairs):** launch -> BlackHelm.dll 4.52/4.04/4.03/4.21 s (original) vs 3.99/4.03/4.00/3.98 s (patched), ~0.2 s on average, mostly fewer slow outliers. Launch to first frame 14.4-15.0 s both. An earlier A/B was wrong because each run copied the exe anew and the antivirus scanned the fresh 28 MB exe.
- Side effect worth having: no new 28 MB `dbpdataN` folder per killed run (116 here). Cost: one 58 MB folder per exe version stays in `%TEMP%`.

## The level archive is unpacked again on every launch (2026-12-10, test\cc_lm2)
- At every level start the game deletes the files of `Files\levelbank\testlevel` (DBPro `delete file`, DBProFileDebug) and unpacks `levelbank\level1.zip` into it again with `ExtractFileFromBlock` (EnhancementsFREE.dll, a DBPro file-block command): 187 files, 118 MB out of 18 MB (universe.dbo 18 MB, universephy.dbo 14 MB, universe.dbu 6.5 MB, 157 lightmaps). Checked by file creation times: all 187 files are new after a launch, written right after BlackHelm.dll loads.
- Cost (profiler, focus on the extraction): `ExtractFileFromBlock` 35% of the first 3 s of loading, about 1 s; the deletes ~0.1 s.
- Call log (`levelzip=2`): the script opens the block (`OpenFileBlock` with key), extracts 187 files one by one into `levelbank\testlevel\` and closes it. It deletes nothing in testlevel itself (the 199 `delete file` calls during loading are entity caches `entitybank\...\*.bin`, a separate cost).
- **levelzip=1** (default, `LevelZip.inc`): hooks on the EnhancementsFREE exports `OpenFileBlock` / `ExtractFileFromBlock` / `CloseFileBlock` (they are incremental-link `jmp` thunks, the jump target is redirected; DBPro commands, not kernel calls). After an unpack, `testlevel\bh_levelzip.txt` records the archive (full path, size, write time) and the size and write time of every extracted file. On the next start a file is skipped only if the archive is the same and the file on disk still has exactly that size and time; anything missing or changed is unpacked again, and another or rebuilt archive unpacks fully. Off in build mode.
- Result: extraction 945 ms -> 9 ms; load (two pairs) 10.5/10.5 -> 9.7/9.4 s; shots identical within noise. Checked: deleting universe.dbu and a lightmap and appending to map.way -> exactly those 3 files unpacked again; changing the zip's date -> all 187 unpacked.

## Entity .bin caches (2026-12-10, test\cc_lm2)
- During loading the script deletes all 199 `Files\entitybank\...\*.bin` (DBPro `delete file`) and writes them again within the same 2.4 s (entity bank load, 1.2-3.5 s after BlackHelm.dll loads): every .bin is created anew each launch.
- A .bin is the parsed entity profile (.fpe fields saved as binary: `version`, desc, numbers), 0.2 MB in total, 850 bytes on average. Since it is deleted before it could be read, the cache never saves anything in the game: the .fpe text is parsed every time.
- The file work itself is cheap: deleting and writing the 199 files again takes 75 ms. The possible gain is in skipping the .fpe parsing (DBPro string commands), which needs a patch of the compiled script's logic; its share of the 2.4 s is measured below.
- **Where the entity-bank time goes** (profiler with 1 s reports, the two seconds fully inside the window; shares of samples, the profiler slows the game roughly 2x, so times are scaled to the 2.4 s window without it):
  | Part | Share | ~Time |
  |---|---|---|
  | loading entity resources: models `Load`, textures `LoadEx`, effects `LoadEffectEx`, `FileExist`/`GetImageFileExist` | ~50% | ~1.2 s |
  | parsing .fpe text: `Lower` 13-15%, `Left`, `Mid`, `Str`, string assign/free/concat, `ReadString`, arrays | ~28% | ~0.65 s |
  | writing the .bin: `DeleteFileA`, `OpenToWrite`, `WriteString`, `WriteLong`, `WriteMemblock`, `CloseFile` | ~9% | ~0.2 s |
  | loading screen (`Paste`) | 3-6% | ~0.1 s |
- Reading the .bin instead of parsing would save at most ~0.85 s minus the cost of reading it, and needs a patch of the compiled script.
- **`Lower` is the single biggest piece** and is used in play too (6.2% of a 30 s run of loading plus standing in the level). Inside it (`profilefocus=DBProTextDebug.dll:?Lower@@YAKKK@Z`): almost all time is the statically linked C runtime's per-character lower-casing in DBProTextDebug (+0x3920..0x4150, locale-aware) and string allocation in dbprocore. A plain ASCII lower-case would make it several times cheaper without touching the script.

## Whole load after uniread + levelzip (2026-12-10, test\cc_lm2, profiler 1 s reports)
Load 9.5 s without the profiler (14.8 s with it). Shares of all samples by the DBPro command the program was inside; ~time = share x 9.5 s:
| Command | Share | ~Time | What |
|---|---|---|---|
| `Load` (Basic3D) | 20% | ~1.9 s | entity models; most of the last 4 s |
| `LoadNodeTreeObjects` (GameFX) | 16% | ~1.5 s | building the level's static geometry; 2 s at 100% |
| `Lower` | 11% | ~1.1 s | spread over the whole load, up to 20% in the model phase |
| `Left`, `Mid`, `ReadString`, string assign/concat/free | ~6% | ~0.6 s | script text work |
| `LoadEx` (textures) | 6% | ~0.6 s | |
| `LoadSound` | 6% | ~0.55 s | |
| `LoadEffectEx` | 6% | ~0.55 s | |
| `FileExist` + `GetImageFileExist` | 7% | ~0.65 s | ~3000 checks/s while loading |
| `SetObjectEffectCore` + `SetObjectEffect` + `CloneShared` | 7% | ~0.7 s | one second at 63% |
| `Paste` | 2.6% | ~0.25 s | loading screen |
Not measured yet: which model files `Load` reads (format, ms each) and what inside `LoadNodeTreeObjects` costs now.

## Entity models (`load object`) (2026-12-10, test\cc_lm2)
- `modellog=1` (diag, `ModelLog.inc`): times every Basic3D `Load` (three overloads; trampolines over the 9-byte prologue), outermost calls only, with the d3dx texture and effect time inside each (texture time needs `texlog=1`). Report at the first frame.
- All 588 models are already binary `.dbo` (426 MB of files), so there is no text model format to convert. Time does not follow file size: 15-17 MB zombies load in 12-28 ms, a 13 KB weapon `vweap.dbo` in ~300 ms.
- The three slow weapon models (xixse2 and crowbar1 `vweap.dbo`, g22_flak `HUD.dbo`, ~300 ms each, ~0.9 s) spend it in textures: their JPG textures (e.g. `Hand_D.JPG` 1024x1024) are loaded with `D3DXLoadSurfaceFromFileA` into every mip level separately, and each call decodes the JPG again (25-47 ms). 52 such loads of 22 files.
- **surfcache=1** (default, `TexLoad.inc`): the first load of a non-DDS file also decodes it exactly (filter NONE, no key) into a system-memory surface of the file's size; that and every later load of the file is `D3DXLoadSurfaceFromSurface` from it with the caller's rectangles, filter and key. Key: normalized path + size + write time; released 120 frames after the last surface load; at most 160 MB (15.9 MB here). `surfcheck=N` repeats the first N loads the original way and compares the destination byte for byte: 52 of 52 identical.
- A second level (keeping the finished pixels per destination) was tried and dropped: the repeats go to mip levels of different sizes, no two loads had the same destination.
- Result: model loading 1.88/1.98 -> 1.44/1.44 s; whole load (two pairs) 9.7/9.4 -> 9.1/9.2 s; shots identical within noise. Off in build mode.
- Left: ~580 small models at ~2 ms each (~1.2 s), the weapon models still ~150 ms each (first decode and mip filtering), `universephy.dbo` 63-564 ms (varies between runs).

## Model JPG/BMP textures made DDS at build time (`buildtex`, 2026-12-10)
- Why JPG is slow: `DBProImageDebug!GetTextureCore` sends `.dds/.png/.tga` to `D3DXCreateTextureFromFileExA` (file's own format, colour key 0); anything else goes level by level: `D3DXCreateTexture(w, h, D3DX_DEFAULT mips, 0, [0x10019320] = A8R8G8B8, MANAGED)`, then for every level `D3DXLoadSurfaceFromFileA(level, file, filter i == 0 ? POINT : DEFAULT, colour key [0x10018010] = 0xFF000000)`. w/h = file size (divided by the texture-divide argument). After `surfcache` the weapons still took ~125 ms each: one decode ~35 ms plus 11 filterings from the full 1024x1024 image.
- The build copies `hand_d.jpg` as is (the five weapons share one identical file). A `hand_d.dds` beside it is ignored: the name `Hand_D.JPG` is stored in the `.dbo` (field 0xA1: `A1 00 00 00`, size = len+4, len, chars; the sky `ngt.dbo` uses field 0x8D the same way).
- **buildtex=1** (default, `BuildMips.inc`, on with the build's `CopyFileA` hook): when the build copies a `.dbo`, every texture name in fields 0xA1/0x8D ending in `.jpg`/`.bmp`, without a folder part, whose image lies beside the source model and with no DDS of that name there, becomes a DDS in the build folder made by the same d3dx calls on a tool device (SCRATCH pool), and the name in the copy becomes `.dds` (same length). Power-of-two sizes up to 4096 only. In the game the DDS path loads it with its own format and size, and `texfast` copies the levels as they are.
- The first conversion differed by +-1 in 251 of 262144 pixels at 512 and 20 at 256: the game's device is made without `FPU_PRESERVE`, so x87 runs at single precision. With `_controlfp(_PC_24)` around the level loads all levels are identical to a dump of what the game built (`surfcheck=2` writes `bh_surfdump\<file>_<width>.raw`): 3 hand textures x 11 levels and 6 sky textures x 10 levels.
- Test without a build: `rundll32 BlackHelm.dll,BH_TexTest <Files folder>` treats every `.dbo` in place. On test\cc_lm2: 3 hand DDS (16 MB) + 6 sky DDS (8 MB); `couch.bmp` is named in its model but does not exist (the engine makes a 1x8192 texture from the failed info).
- Result (test\cc_lm2, A/B by swapping the `.dbo` files): load 9.2/9.0 -> 8.6/8.7 s; model loading 1.44 -> 1.07 s; no JPG goes through `D3DXLoadSurfaceFromFileA` any more; shots identical within noise. The sky loads after the first frame, so it does not count in the load time.
- Real build (2026-12-10, `builds\CC_BT`, CloseContacts with `tools\templates\slipgate_lightmapped.ini`): 230 `.dbo` copied, 34 jpg/bmp names, 9 DDS made (24 MB, 1.4 s), 0 failed; `couch.bmp` left (a `couch.dds` exists beside it). The DDS and patched `.dbo` files are byte-identical to the in-place test ones. The built game runs, no JPG goes through `D3DXLoadSurfaceFromFileA`, no exceptions. The install's `BlackHelm.dll` was updated (previous one: `build_backup\engine_orig\BlackHelm_install_prev_20261210.dll`).

## Startup before the level, sampled from outside (`tools/startprof.py`, 2026-12-10, test\cc_lm2)
`startprof.py <exe>` launches the game and every ~1 ms suspends the main thread, reads EIP and 2 KB of its stack (Wow64GetThreadContext), resumes it; stops when BlackHelm.dll appears. Reports a timeline (module loads, window), leaf functions, heuristic stack chains (`SP_FROM`/`SP_TO` window, `SP_FOCUS=mod1,mod2` frames only in those modules, `SP_STRS=1` sound file names seen on the stack). 32-bit system DLL names are resolved against SysWOW64.
| Time | What | Where the main thread is |
|---|---|---|
| 0-0.25 s | stub unpacks the engine | |
| 0.25-1.56 s | 39 plugin DLLs loaded | 88% `ZwOpenFile` under the loader: opening each freshly written DLL waits (antivirus check on open). This corrects the earlier guess "DBPro's own work per plugin". |
| 1.56-2.29 s | D3D9 (dgVoodoo) -> DXGI/D3D11, window visible at 2.29 s | display driver, D3D11 device |
| 2.3-4.3 s | material sounds | ~85% in DirectSound -> AudioSes/MMDevApi: RPC to the audio service (`ZwAlpcSendWaitReceivePort`) and registry reads, under DBProSoundDebug |
| 4.29 s | the program runs `load dll "BlackHelm.dll"` (end of the FPI keyword setup) | |
- The sounds are `audiobank\materials\*.wav` (footsteps A1-A4, S, I, D per material) for the materials flagged in `materialsused.bin` (here 0-6, 16, 17, 18 = 10 materials, ~70 files; the file also flags indices above `materialmax`).
- DirectSound cost on this machine (test program `dstest`, 22 kHz mono, 1 s buffers): `DirectSoundCreate8` 20 ms; a 2D buffer ~2 ms; a **3D buffer ~9.5 ms**; `DuplicateSoundBuffer` of a 3D buffer also ~9.5 ms; creating 40 3D buffers on 4 threads takes as long as on one (the audio service serializes). So ~2 s = about 200 3D buffers, and the same cost is in the level's `LoadSound` (~6% of the load).
- Not fixable from BlackHelm as it stands: the DLL is loaded after these sounds. A fix needs (1) the engine patch to `load dll` BlackHelm at program start (plugins are already loaded then; the overlay finds the device lazily), and (2) deferred sound buffers: hand DBPro a stand-in buffer that keeps the data and settings and creates the real DirectSound buffer on first play or in the background (most material sounds never play in a level).
- **DSOAL (DirectSound on OpenAL Soft) removes the sound cost.** The author's build ships it: `Slipgate Build\Data\Level2` and `Level3` have `dsound.dll` + `dsoal-aldrv.dll` + `alsoft.ini` (EAX enabled); in `Level1` the DLLs are renamed `.dl_` (off). The game folder's `dsound.dll` is taken before the system one. With it (`dstest`): `DirectSoundCreate8` ~106 ms once, a 3D buffer ~0.02 ms instead of ~9.5 ms, play/position/stop calls max 0.1 ms (native DirectSound: avg 0.05 ms but single calls up to 15-20 ms even with nothing else going on; a worker creating buffers does not make them worse).
- In the game (test\cc_lm2, DSOAL files copied in, 2 pairs): launch -> BlackHelm.dll 4.1/3.9 -> 2.4/2.3 s, DLL -> first frame 9.4/8.7 -> 8.5/8.6 s, **launch -> first frame 13.4/12.6 -> 10.9/11.0 s**. Window -> BlackHelm.dll is 0.3 s with DSOAL.
- So deferred sound buffers would only matter with native DirectSound. The DSOAL files stay in the test copy as `dsound.dl_` (off).
- Mistake to avoid: the first `startprof.py` killed the game the moment BlackHelm.dll loaded. The game rewrites `setup.ini` right then; the kill truncated it ([GAMEPROFILE] slots, levelmax, levelfpm1 gone) and the next launch stopped with "Runtime Error 118 - Array does not exist or array subscript out of bounds at line 45375". Restored from `builds\CC_LM2\setup.ini` (+ `systemmemorycapoff=1`); `startprof.py` now kills only after "Present hooked".
- EAX: the game never uses it. DBProSoundDebug `SetEAX` is a stub (`mov [esp+4],0x74; jmp error` = runtime error 116 "not supported"), and a full DSOAL trace of a level start has no EAX property-set calls (only "Found EAX5.0" at device creation). So `[eax] enable = true` in `alsoft.ini` changes nothing for this game. Global reverb is possible with OpenAL Soft's `default-reverb` preset; zone reverb would need BlackHelm to set EAX properties itself.
- Recording OpenAL output with `drivers = wave` and a backslash path in `[wave] file` made the game stop with "Could not obtain DirectSound buffer" (the path is probably read with escapes; use forward slashes). Test copy restored after it.
- **GPU does not matter for startup and load.** test\cc_lm2's `CC_LM2.exe` has no discrete-GPU exports (made before `gpu_exports.py` was part of builds), so the measurements above ran on the Radeon 610M. A/B with a patched copy `CC_LM2_rtx.exe` (nvidia-smi confirms RTX), 3 pairs after a warm-up each: launch -> BlackHelm.dll 3.95/3.97/4.00 s (Radeon) vs 4.25/4.14/4.19 s (RTX); load 8.73/8.88/8.87 vs 9.19/8.87/8.78 s; total 12.7-12.9 vs 13.0-13.4 s. Window visible 2.27 s vs 2.41 s: the RTX path is ~0.15-0.2 s slower to start (second driver), the load is the same within noise. Startup and loading are CPU/IO/audio work, so the conclusions above hold on both GPUs.

## Which effect files the shaders in a frame come from (`fxmap`, 2026-12-10, test\cc_lm2)
`fxmap=1` (diag, `Overlay.inc` + the `D3DXCreateEffectFromFileA` hook in `D3dxLow.inc`): while an effect file loads, the device's `CreateVertexShader`/`CreatePixelShader` (vtable 91/106) record the shader, the file and an FNV hash of the bytecode (`D3DXGetShaderSize`). An F9 / `autocapture` capture then adds `obj N` (object being drawn, set from the `DrawObject` hook while capturing), `pshash` and `fx` to each draw, plus `fxmap site ...` (draws, shader pairs, distinct pixel-shader bytecode, effect files, objects, pixel-shader changes between consecutive draws) and `fxmap file ...` lines.
Heavy view (`benchcam=1532,659,-3219,290`, 414 draws; 48 effect files loaded, 614 shaders):
| Site | Draws | Without shader | Shader pairs | Distinct ps bytecode | Effect files | ps changes between draws |
|---|---|---|---|---|---|---|
| `+0x3E43` level static | 249 | 91 | 13 | 12 | 13 | 147 |
| `+0x3E0C` objects | 84 | 43 | 40 | 22 | 21 | 48 |
- **Objects:** an entity's effect is a separate copy per object: `foliage_flat.fx` 8 objects -> 8 effect copies with identical bytecode, `decal_volumetric.fx` 6 -> 6, `dynamic_flat.fx` 6 -> 6. 18 of the 40 shader pairs are such duplicates. Half of the object draws (43) use no shader (fixed function). 14 draws of object 65536 use shaders created before the hook (`?`); 12 draws of 65123 have no shader.
- **Static:** only 13 effects for 158 shaded pieces, but drawn in portal/texture order, so the shader changes 147 times in 249 draws. Sorted by effect it would change ~13-20 times.
- So unifying shaders on the map would not reduce effect switches for objects as such: identical `.fx` files already give separate copies per object. What matters is the engine restarting the effect (`Begin/BeginPass/End`) on every mesh and the draw order.

## Static pieces sorted by effect, effect kept open (`unisort`, `fxreuse`, 2026-12-10, test\cc_lm2)
- How the level's static geometry is drawn (Basic3D): `CUniverse::Render` (+0x402C5) calls the portal walk `+0x3F11C` (at +0x40458; recursive, `ret 0xC`). For every reached area the walk calls `+0x3D225`, which draws the area's three mesh lists (`+0x24`, `+0x3C`, `+0x54`; or a node list) with `DrawMesh` (+0x3497) at +0x3D2AC / +0x3D309 / +0x3D36E / +0x3D450, each piece once per frame (stamp `mesh+0x3EC`). Between areas only CPU frustum tests (`SetupPortalFrustum`, `CheckRectangleEx`), no device state.
- `DrawMesh` with an effect (`mesh+0x258` = wrapper, `+4` = `ID3DXEffect`): wrapper `Start` (vtable +0x10: matrices, `SetVector`/`SetMatrix`/`SetTexture`) -> `Begin` -> per pass: device states and textures, `CommitChanges`, `BeginPass`, stage textures, draw, `EndPass` -> wrapper `End` (+0x14).
- **unisort=1** (`FxReuse.inc`): the four draw calls are redirected into a list, and after the walk returns the list is drawn sorted by (list, `ID3DXEffect`, original order). Alone it saves nothing measurable (the engine restarts the effect for every mesh anyway); the picture stays within noise.
- **fxreuse=1**: while the sorted list is drawn, a single-pass effect is not ended between pieces that use it: `EndPass`/`End` are held back, the next `Begin` returns at once, and its `BeginPass` re-applies the render, sampler and shader states the real `BeginPass` set (recorded through the effect state manager) and calls `CommitChanges`. A different effect, a piece without effect or the end of the list finishes the held effect.
  - Mistake found on the way: replaying the recorded **textures** too put the previous piece's textures back (the engine sets each piece's textures before `BeginPass`): 24% of the picture wrong, dark lightmapped floor. Without the replay at all: 4% wrong (pass states lost). Replaying everything except textures: identical within noise.
  - `fxreuse=2`: keep only `Begin`/`End` open, real passes (correct, ~half the gain).
- Heavy view (`benchcam=1532,659,-3219,290`, RTX, 3 pairs, 15 s each): `Sync` 5.76/5.49/5.27 -> 5.21/5.03/4.98 ms, CPU 12.18/11.74/11.87 -> 11.46/11.45/11.38 ms, 74.6/76.8/76.0 -> 78.3/78.7/79.1 FPS. Shots against the unsorted run: 0.014-0.033% pixels differ by >8 (two unsorted runs: 0.009-0.015%).
- `diag=1`: 249 static pieces per frame (lists 104/90/55/0); of the 158 with an effect only 24 begin the effect, 134 continue the open one.
- Default 0 in code until checked in play; on in `test\cc_lm2\BlackHelm.ini`. Objects are not covered (they are drawn by `DrawObject`, and identical `.fx` files give separate effect copies per object, see `fxmap` above).

## Held weapon models without animation (`buildvweap`, 2026-12-23)
- `modellog=1` on test\cc_lm2: 588 object loads, 426.4 MB of files. With a `pistol226\vweap.dbo` without animation: 149.1 MB. The difference, 277.3 MB, is 42 copies of 6.6 MB.
- Cause: script lines 43438-43466 load the `vweap.dbo` of every active gun for each character. No playback command on these objects was found in the disassembly; the other `vweap.dbo` have an empty animation block (code 2, 8 zero bytes).
- Memory after loading (CC_LM2.exe without the GPU exports, one run each): private 1937 -> 1604 MB, working set 1856 -> 1521 MB, free address space ~1118 -> 1455 MB. Free below 2 GB stays ~50 MB. About 56 MB of the gain is more than the file data and may be run-to-run difference.
- On the RTX (CC_LM2_rtx.exe, light file only): 1666 MB. The pistol in the monsters' hands looks right (checked by the author).
- **buildvweap=1** (default, `BuildMips.inc`): when the build copies a `vweap.dbo`, the block is emptied in the copy. Conditions: only matrix keys, every animated limb exists in the model, frame 0 equals the limb matrix within 0.001. Otherwise the copy is kept and the log says why.
- Test `rundll32 BlackHelm.dll,BH_VweapTest <folder>` on copies of the install's 10 models: only pistol226 changes, 7,103,387 -> 180,931 bytes, identical to the file tried in the game. Damaged and altered copies are kept.
- Not tested yet: a full game build with this DLL.

## Who holds the memory; equal textures (`texsame`, 2026-12-23, test\cc_lm2, RTX)
- Method: a small debugger with breakpoints on the returns of `NtAllocateVirtualMemory`/`NtFreeVirtualMemory` (32-bit ntdll) records the call stack for every committed page; no DLL hooks.
- Private 1606 MB by the first module on the stack: D3D9.dll (dgVoodoo) 368, nvwgf2um 345, Basic3D 275, dsound 180, winmmbase 55 (called by dsound), exe 68, d3d11 47, DBProCore 44, d3dx9_31 34, amdxx32 11, sound plugin 9, not traced 73.
- Textures lie twice: dgVoodoo's own copy (`+8DFF9`, 232 MB) and the driver's (`nvwgf2um +4A218F`, 311 MB, buffers included).
- 1350-1436 heap blocks of 44120 bytes (60 MB): not shaders (`shadershare` shares 507 of 592 and their number stays). The stack is d3dx9_31 `+104976` = `BeginStateBlock` (vtable +0xF0) during effect creation -> dgVoodoo.
- All-zero pages: 196 MB, 128 MB of them in RAM. Largest: one dsound buffer 50.5 MB, dgVoodoo 35, DBProCore 21, the exe 20, d3d11 and d3dx 12 each.
- `incident.wav` (music of the loading screen, 24-bit) stays in memory after loading: 24 MB (1567 -> 1543 with a 0.1 s file in its place).
- **texsame=1**: 45 textures shared (72 MB of files). Private 1602/1616 without, 1558/1567 with. Fixed-camera shots differ no more than two runs without it (0.02-0.04% of pixels).
- **shadershare=1**: -13..-16 MB, off by default.
- DXT compression of 51 uncompressed textures (130 MB of files) was only compared by eye: PSNR 37-50 dB on 8 samples.

## Textures without dgVoodoo's copy (`texdefault`, 2026-12-23, test\cc_lm2)
- `TexDefault.inc`: MANAGED textures loaded from files are created in the DEFAULT pool (615 of them). `LockRect` on one loads the file again into a SYSTEMMEM texture and locks that; after a write it is copied back with `UpdateTexture`.
- Private memory, one run each: RTX 1563 -> 1190 and 1589 -> 1211 MB; CC_LM2.exe 1664 -> 1196 MB. Free address space on the RTX 1037 -> 1456 MB; below 2 GB unchanged (~40 MB).
- Loading: texture uploads 0.75 -> 2.9 s, the level is ready 2-3 s later. FPS at the fixed camera 71.7 -> 76.2 (RTX, one run each), so not slower.
- Shots of the same frame differ by 0.03-0.06% of pixels, two shots of one run by 0.01%.
- Readers: 170 read-only locks while loading, the logged callers all BlackHelm itself (GlassDoor); no write locks.
- Minimize/restore twice and Alt+Enter twice: the game goes on, no `Reset` from the engine. Without dgVoodoo (system d3d9.dll, D3D9.dll renamed): private 1667 -> 1197 MB, minimize/restore works, shots equal. The device is windowed (`GetPresentParameters`); for a full-screen device of the system D3D9 the option turns itself off (that branch is not tested).
- Not tested: playing the level through, level changes, other levels. Default 0.
- The minimize test made Windows add `HIGHDPIAWARE` for CC_LM2_rtx.exe (AppCompatFlags\Layers), which changes the game's resolution; the entry was removed.
- Address space below 2 GB (dgVoodoo, texdefault=1): used 649 MB private, 287 DLLs, 87 mapped; reserved but not used 952 MB; free 43 MB. Reservations of 8 MB and more by owner: NVIDIA 128, AMD driver 98 (0 used), BlackHelm for d3dx 128 + 96 (12 + 0 used), thread stacks 366 (the exe header asks for 10 MB each: 40 such threads, 406 MB in all, 1.6 MB really used, the deepest 112 KB).
- dgVoodoo against the system D3D9, both with texdefault=1, RTX, 1920x1080. Heavy view (1532,659,-3219, yaw 290), order d-n-n-d, 14 s each: dgVoodoo 78.4 / 77.8 FPS, system 81.9 / 79.8. Full camera turn at (1360,700,-3845), 36 s, one run each: 98.1 against 94.4. Level ready in 18-19 against 17 s. The GPU is mostly idle (10-38%): the CPU sets the limit, ~7 of ~12 ms per frame are outside `Sync` (script and game logic).
- The same heavy view on the AMD (CC_LM2.exe), order d-n-n-d, 9 s each: dgVoodoo 30.7 / 30.8 FPS, system D3D9 25.9 / 24.8 (CPU part 38-40 ms, the driver waits inside `Sync`). This looks like the "24 FPS, 38-43 ms without dgVoodoo" of 2026-12-09. `fxnosave=0`, or `unisort`, `fxreuse` and `skippostuniverse` off, do not slow the RTX down without dgVoodoo.
- Thread stacks: changing the header in memory from BlackHelm.dll reaches only 9 of 41 threads (the rest start before the DLL). `tools/patch_stack.py` changes the exe file. With 2 MB: stacks 416 -> 88 MB, free below 2 GB at DLL load 726 -> 996 MB, after loading 71 -> 141 MB, free in all 1544 -> 1790 MB (RTX, dgVoodoo, texdefault=1, one run each); shots equal; works on both GPUs. Part of `fpsc_build.py` since 2026-12-23 (`--no-stack` turns it off).
- Play session by the author, 2026-12-23 14:56, 70 s with loading (RTX, system D3D9, texdefault=1, 2 MB stacks): exit code 0, no errors, private 1171-1182 MB after loading without growth, free below 2 GB 185-195 MB. FPS after loading 63 on average, 40 at least (11:35 session with dgVoodoo: 64 and 34 over 206 s). At 400+ draws 46 against 55 FPS, 6 and 11 seconds of data, different fights; 2.8 of the 4 ms are outside `Sync`.

## Full build with the new DLL (builds\CC_Mem, 2026-12-23)
- CloseContacts built with `fpsc_build.py` in 131 s: all steps ran (light `vweap.dbo`, 440 mip chains, 2 MB stacks), install files restored. Shots of two views against test\cc_lm2: 0.00% and 0.07% of the pixels differ by more than 8.
- **Found and fixed:** `Present` was hooked only with `overlay=1` (`debugkey=1`), so in a normal build the frame counter stayed 0. The load caches were never released (private 1315 MB instead of 1230), and the per-frame checks of `animonce` and the see-through list of glass doors did not renew. test\cc_lm2 has `debugkey=1`, so it never showed there. Now frames are always counted (`g_frameHook`; off in build mode); the draw call counters are hooked only for the overlay, capture and diag.
- With the system D3D9 the hook is put again 4-7 times while loading and stays after that.
- The install door scripts (`autodoor`, `doorkey`, `doorremote`, `dooruse`) have no `portalblock`, so a fresh build has 0 blockers (test\cc_lm2: 10) and closed doors hide nothing. `unisort`, `fxreuse` and `skippostuniverse` are off by default and on in test\cc_lm2.
- Later the same day: `unisort`, `fxreuse` and `skippostuniverse` are on by default (off in build mode), and the four door scripts with `portalblock` are in the install (`Files\scriptbank`, originals as `.bak_2026-12-23`). New build builds\CC_Mem2: 10 blockers, heavy view 443 -> 351 draws, 80 FPS against 77 in test\cc_lm2 (one run each), private 1226 MB. Shots equal.
- `benchcam` holds only the camera; the player and the gun ride on with the lift. At (1360,700,-3845) take shots early (frame 250): later the lift and the gun pass through the picture and shots differ by up to 9%.
- Play session of builds\CC_Mem2 by the author, 16:53, 171 s with loading: exit code 0, no errors, private 1216-1252 MB without growth, free below 2 GB 180 MB or more, 7 doors opened and unblocked, 2 closed again. FPS 50 on average (sampled every 5 s, lowest 33) against 60-63 in the test\cc_lm2 sessions. Right after it the same view in both games, order n-o-o-n: 69.4 / 68.8 (build) and 62.0 / 71.2 (test game), so the build is not slower; the same view gave 77-82 earlier that day, so the machine was slower too.

## DXT compression of the uncompressed colour textures (trial, 2026-12-23, test\cc_lm2, undone)
- 64 uncompressed colour DDS of 256x256 and more (142.3 MB in files, not all loaded) -> DXT1, or DXT5 where alpha is used: 26.3 MB. Left out: hands, icons, normal maps, `SpotLight2`.
- With `texdefault=1` this saves video memory, not process memory: RTX video memory taken by the game 522 -> 413 MB, private 1162 -> 1156 MB, free addresses about the same; CC_LM2.exe (AMD) private 1204 -> 1196 MB. One run each. The older estimate of ~100 MB of process memory was made before `texdefault`.
- Shots of three views: 0.08%, 0.00% and 0.00% of the pixels differ by more than 8. Worst textures: crowbar (PSNR 29.5 dB), golden pistol (30.6).
- Not worth it for the 4 GB limit; an option when video memory is short.

## What is left to speed up in fights (2026-12-23, test\cc_lm2, RTX, system D3D9)
- **Processor halves.** Ryzen 9 8940HX: two groups of 8 cores with 32 MB L3 each (masks FFFF, FFFF0000). Switched inside one run, heavy view (1532,659,-3219, yaw 290): default 63.0 FPS, process on half 1 62.2, on half 2 73.2, main thread on half 1 64.9, on one core 65.7, high priority 64.1 (n 9-11 s each). Second run: default 69.3, half 2 76.9, only the main thread on half 2 72.4, half 2 without SMT siblings 74.2 (n 12-14). Other programs sit on half 1 by default.
- Profile of the same view (2 ms sampling): `Sync` 52%, ODE leaf 17% (`ODE_Update` 6.7%), `SetVector4` 6.7%, `GetStaticVolumeCast` + `GetStaticRayCast` 4.9%, AI 1.8%.
- `SetVector4` (`DBProVectorsDebug+0x5C20`): checks the type (`+0x10D0`), then looks the vector up in a list (`+0x7560`), for each of ~5430 calls per frame.
- Inside `Sync`: the loops over all ~11 500 meshes (`Basic3D +0x1E34`, `+0x5A04`) read two flags in each mesh; ~18% of `Sync` samples. The uploader `+0x1FCC` locks the whole vertex buffer with flags 0 (`Lock`, vtable +0x2C) for each mesh whose flag `+0x3E9` is set: ~8% of `Sync`, more with animated characters (not measured).

### Done from this list (2026-12-23)
- Runs differ from each other by 2-5 FPS, so small gains are only visible when switched inside one run. Heavy view, 4 rounds, n 12-13 s each: all off 65.3 FPS (CPU 14.78 ms); affinity to half 2 70.8 (13.61); CPU sets half 2 69.6 (13.88); `fastvec` 65.9 (14.63, noise); `odesleep` 72.2 (13.39); affinity + `fastvec` + `odesleep` 76.8 (12.52).
- `cores=1` (`Cores.inc`): with 5 busy programs put on its half the game moved to the other one after ~8 s, and back when the load changed sides.
- **What ODE computes:** CloseContacts has 137 bodies; 86 were never asleep, 74 of these lie still. The solver is `QuickStep` (`SOR_LCP` at `DBProODEDebug+0x286BF`, 20 iterations, unoptimized build), called for each body or small group separately. ODE has auto-disable on (3 units/s, 20 steps), but `ODE_SetGravity` (`+0x3900`) calls `dBodyEnable` (`+0xCDA5`) every time, and the script calls it for each object every frame.
- `odesleep=1`: a call that changes nothing does not wake. Every 32 frames a sleeping body is woken for 6 steps, so that it falls if its support is gone. Not played yet: lifts with things on them, barrels, shot objects.
- 11 awake bodies fall without end (300-1500 units/s) in this level: probably objects outside the floor. Not looked into.

### First fight with the profiler (2026-12-23, `cores` + `fastvec` + `odesleep`)
- The user saw nothing wrong with objects, but the game felt slower. In the fight 28-42 FPS, CPU 23-35 ms (`Sync` 12-19, outside 10-17), 300-490 draws. No earlier fight was recorded, so there is nothing to compare with. The profiler costs 0.35 ms per frame in the heavy view (2 runs each).
- Calm -> fight, ms per frame: `Sync` 5.7 -> 15.7, everything else grows much less (`ODE_Update` 0.4, AI 0.3).
- Inside `Sync` in the fight: ~19-24% is animation (`DBProBasic3DDebug+0x265CC`), nearly all of it one loop, `+0x25BC0`: the matrix key of each bone is searched from key 0 (132-byte keys; the start index `anim+0x138` is read but only ever set to 0). Next ~11-13% is skinning on the CPU (`+0x2F3A4`: x87, one matrix multiply per vertex per bone; not touched yet).
- `animkey=1` (`Anim.inc`): bisection, then the original computes the matrix from that key. Check mode on load: 0 differences (195 keys walked on average). Without a fight the characters do not animate, so it was measured in a played fight (below).

### Fight with the options switched every 3 s (2026-12-23, no profiler)
- Short: 71 s played, 42 usable seconds, mean CPU 19.4 ms. Regression with draws and slow drift, bootstrap error, ms per frame:
- `animkey` -2.0 +-0.7 (all of it in `Sync`: -2.0 +-0.3); `odesleep` -2.0 +-0.8 (outside `Sync` -1.8 +-0.6); `cores` -1.1 +-1.0 (`Sync` -0.9 +-0.4), direction only.
- So none of the three slows the fight down. In the heavier parts 38-50 FPS while switching.

### Skinning with SSE (2026-12-23)
- `skinfast=1` (`Skin.inc`) replaces `DBProBasic3DDebug+0x2F3A4`. Both versions run on the same meshes, taking turns to be first: 1849-vertex meshes 89.3 -> 17.5 us, ~50-vertex ones 4.7 -> 1.5 us. Largest difference: position 0.000015 (coordinates up to 193), normals below 0.000001.
- In a fight it was measured only together with the other options: see the next section.
- `odesleep` is on by default since this date (the user's decision).

### Fight with everything on (2026-12-23, 163 s, no profiler)
- Seconds grouped by draws per frame; different fights, so a rough comparison. First fight (no `animkey`/`skinfast`, with the profiler, ~0.35 ms) -> this one: 300-400 draws 35.3 -> 47.8 FPS (`Sync` 14.7 -> 8.3 ms, outside 12.6 -> 12.0); 400+ draws 34.3 -> 46.0 (`Sync` 16.3 -> 9.0, outside 12.0 -> 12.1). Lowest second 35 FPS.
- The larger part of a fight frame is now outside `Sync` (~12 ms: script, physics, ray casts, AI).

## Background programs cost a third of the frame rate (2026-12-24)
- Standing in the start hall of `cc_lm2`: about 71 FPS with the ChatGPT/Codex app busy (1.8 cores) and Unity open (1 core), about 105 after ChatGPT was closed (Unity still at 0.95 of a core). The DLLs of 12-23 and 12-24 give the same in both cases. During a Codex build it was 43.
- So check the load of other programs before comparing frame rates between sessions.
- A higher priority class does not help (tested in one run, start hall, normal / above / high): no load 107 / 99 / 108 FPS, 3 threads copying memory 26 / 24 / 26, 15 busy threads 42 / 39 / 42, 30 busy threads 42 / 41 / 43. So it was not built in.
- What costs the frames is memory: one thread copying large arrays on the other half of the processor takes the game from about 100 to 33 FPS, on the same half to 22. Seven threads that only count, on the other half: 85 in one run, 50 in another; the clock of the game's cores fell from about 3.4 to 2.7 GHz.

## Seconds at half speed: the thread wakes up late (`finetimer`, 2026-12-24)
- User report: drops to 38-45 FPS. In the play of 11:58 five times 1-2 s with the time outside `Sync` at 15-20 ms instead of ~8, `Sync` unchanged, no fight needed. The same happens to a player standing still in the start hall: outside `Sync` 6 -> 10-15 ms for 1-20 s.
- Not the cause (checked): doors, shots, jumps, weapon change; number of draws; frame length; repeated logic (always 1 physics step and 5619 `SetVector4` per frame); core clock (at 4.4-4.7 GHz on a pinned core it was as slow).
- In the slow seconds the game uses less processor time (0.7-0.9 cores instead of 1.0-1.2): the main thread waits. With the profiler on there were no slow seconds in 55 s, because it calls `timeBeginPeriod(1)`. So profiles never showed this.
- Switched every 4.4 s in one run (4 pairs, 141 draws): 107 -> 137 FPS, outside `Sync` 6.0 -> 4.0 ms, no slow seconds. With 15 busy threads: 35 -> 57 FPS. Built in, two runs: 51-107 -> 128-138, under load 49 -> 57.
- Which call waits was not found (`DBProSoundDebug` +0x1580 is seen in `ZwWaitForMultipleObjects`, rarely). In the user's play with it (84 s, with fights): lowest 62 FPS, no second below 50 (before: 44 of 152, 7 of 85, 7 of 120).

## Hitches in fights: shots and growing arrays (`hitfast`, `dimfast`, 2026-12-24)
- User report: hitches, worst in fights. Recorder for long frames: `profile=1`, `hitch=N`. Reproduced by moving the player along the route of the recorded plays and shooting.
- Shots, 44-75 ms in one frame: `IntersectObject` and `GetStaticRayCast` test every triangle of the objects near the line with `D3DXIntersectTri` (about 170 per part, millions per second). Two loops in `DBProBasic3DDebug`: +0x15DDD (parts of an object, most of the work) and +0x3B681 (one mesh).
- `hitfast`: a mesh whose box the line misses is left out (box taken fresh from the vertices, made larger by a margin); in the others a quick test with a margin comes before the exact one. Everything near goes to the engine. Checked against the engine: 264734 parts, 250824 left out, 0 hits lost; 41 million triangles, 0 hits lost. The quick triangle test alone gave little (about 54 -> 45 ms).
- Growing arrays, 10-15 ms in one frame: when something new appears, the script makes seven arrays of 17000 elements one longer, up to five times in a frame. `ReDimCore` copies each element through nine nested loops. `dimfast`: 0.142 -> 0.015 ms per array, 9.5 million elements compared, 0 different.
- Both off / on, two runs each, same route: frames with shots 44-62 and 44-75 ms -> one of 30 / none; worst frame of the fight 62 and 75 -> 35 and 35 ms. Mean 70, 71 -> 72, 75 FPS.
- Left: about one frame of 32-35 ms per run on entering a new place (main thread waits about 18 ms in `Sync`, `DBProBasic3DDebug` +0x2010, probably a vertex buffer lock), and rare ones of 31-35 ms where several small things meet. Not measured in a real play yet.
- The shotgun (11 pellets, each its own line; the box test is made for each line) was checked with `hitfast=2` in two more runs, few shots in each: 262810 and 222742 parts, 248358 and 209255 left out; 51.0 and 44.7 million triangles; 0 hits lost.

## Walking against a detailed object (`castfast`, 2026-12-24)
- User report: a heavy FPS drop in one place. Play log: (209 520 -3469), pressed against object 10158: 93 -> 24-33 FPS, 24-34 ms outside `Sync`. Reproduced by putting the player there and holding S.
- Profile: 73% of the thread in `GetStaticVolumeCast`. It slides up to five times, and every pass (+0x17BB6) puts all collected triangles (about 2700 there) through the exact test: 7 ms per blocked cast. `seamfix` made up to two more casts of the same price: 28 ms.
- `castfast`: at the only call of +0x17BB6 (+0x17E1C) the triangles are filtered by the box of the movement (radius + 2%), order kept, the found triangle's number translated back. About 15-30 triangles are left.
- Checked with `castfast=2` (packet of the pass compared byte by byte): 8228 and 28306 passes at the object, walls, seams, jumps and stairs: 0 differ.
- One run, switched: 100 FPS with, 28 without (`seamfix=1`); 60 without both. A cast 9-13 -> 0.8 ms.
- `seamlog=1` logs the number and time of the casts every second and reads `seamfix` and `castfast` again while the game runs.
