# BlackHelm — реверс движка BIMA (FPS Creator / Black Ice Mod Advanced)

Цель: дорабатывать движок BIMA (исправлять баги, добавлять FPI-команды) без его исходников.

**Сводка всего, что известно о движке, и описание BlackHelm.dll — [ENGINE.md](../ENGINE.md).** Это первые заметки проекта (формат exe и `_virtual.dat`), бывший README.

## Структура папки
- `tools/` — скрипты:
  - `parse_virtual.py <_virtual.dat> <outdir>` — разбор упакованного блока программы DBPro (формат ниже).
  - `build_disasm.py <_virtual.dat> <parsed_dir> <outdir>` — применяет релокации и строит аннотированный дизассемблер.
  - `dis_stub.py <exe> <out.txt>` — дизассемблер заглушки (stub) exe. Файлов в git нет, создать заново:
    `python tools\dis_stub.py "<FPS Creator>\FPSC-Game.exe" notes\stub_disasm.txt > notes\stub_imports.txt`.
  - `dis_export.py <dll> <часть имени> [n]` — начало экспортируемой функции DLL; `dis_range.py <pe> <start> <end>` — диапазон адресов.
- `extracted/Level1_overlay/` — всё, что упаковано в `C:\Slipgate Build\Data\Level1\Level.exe` (`_virtual.dat`, DLL плагинов, .fx).
- `extracted/Level1_parsed/`, `extracted/Editor_parsed/` — разобранные таблицы (`table6.txt` — функции плагинов, `table7.txt` — строковые литералы, `code.bin` — машинный код).
- `disasm/engine_disasm.txt` — аннотированный дизассемблер движка из Level.exe (v3.4).
- `notes/` — заметки по темам; `stub_disasm.txt`, `stub_imports.txt` (дизассемблер заглушки и таблица импортов) создаются `dis_stub.py`.

Требования: Python 3 с пакетами `pefile`, `capstone`, `numpy`.

## Ключевые факты (2026-12-08)

### Версии exe
| Файл | Версия движка (строка в коде) | Примечание |
|---|---|---|
| `C:\Slipgate Build\Data\Level{1,2,3}\Level.exe` | `BIM_Advanced Beta Release v3.4, 13/01/2025` | все три уровня — байт-в-байт один и тот же exe |
| `...\FPS Creator\FPSC-Game.exe` (= `Bin\x64\FPSC-Game.exe`) | `v3.5, 13/07/2025` | коммит «Патч движка» от 2025-09-18 |
| `...\FPS Creator\Bin\x86\FPSC-Game.exe` | v3.5 | отличается md5 от x64-варианта |

**Внимание:** собранная игра использует v3.4, а в установке лежит v3.5. Патчить нужно ту версию, которой реально собирается игра — уточнить у автора.

### Устройство exe (стандартный рантайм Dark Basic Pro, 2008)
1. Заглушка (stub) PE x86, 124 КБ: `.text/.rdata/.data/.rsrc`, класс `CEXEBlock`.
2. За концом PE (offset `0x1F000`) — оверлей: записи `[u32 len][имя][u32 size][данные]`:
   `_virtual.dat` (программа), 39 DLL плагинов (dbprocore, DBPro*Debug, Matrix1Util_*, DarkAI, ODE, PhysX, EnhancementsOV…), несколько .fx.
3. При запуске stub распаковывает DLL во временную папку `dbpdata`, грузит их, затем загружает `_virtual.dat`.

### Формат `_virtual.dat` (восстановлен из `CEXEBlock::Load`, stub @ 0x405d90)
Не зашифрован и не сжат. Поля по порядку (все u32 LE):
```
h08, h0c(=ширина 1280), h10(=высота 720), h14(=глубина 32)
char appname[256]
nDLL; u32[nDLL]; nDLL x {u32 len; char[len]}; u32[nDLL]
nReloc; u32 offset[nReloc]; u32 type[nReloc]; u32 value[nReloc]
nStr; nStr x {len; chars}                (служебные строки/ошибки)
codeSize; u8 code[codeSize]               (машинный код x86, грузится VirtualAlloc RWX)
nFunc; u32 dllIndex[nFunc]; nFunc x {len; "C++ mangled name"}  -> table6
nLit;  nLit x {len; chars}                (строковые литералы) -> table7
n8; u8[n8*10]; n8 строк                   (в этих сборках n8=0)
varSpaceSize; u32; nA; u32[nA]; u32[nA]
nTail; u8 tail[nTail]
```
Типы релокаций (определены эмпирически, проверены дизассемблером):
| type | value | смысл |
|---|---|---|
| 1 | индекс в table6 | адрес функции плагина (`mov ebx, F; call ebx`) |
| 2 | индекс в table7 | указатель на строковый литерал |
| 3 | смещение | адрес глобальной переменной в пространстве переменных |
| 4 | число | непосредственная константа |
| 5 | смещение в коде | адрес/цель перехода (для call/jmp/jcc — rel32) |

`mov dword ptr [var_10], N` перед каждым оператором — **номер строки исходника BIMA** (debug-рантайм). Исходник BIMA v3.4 ~77 500 строк (публичный FPSC-Game.DBA — 64 236), 41 352 различных исполняемых строк.

### FPI
- Массив ключевых слов действий `actword$()` — переменная `var_31d`; заполняется в начале программы (пример: `passtosetup` @ код 0x11f45b, строка исходника 15046).
- Числовые ID действий совпадают с константами публичного исходника (например `AIACTPASSTOSETUP = 1241 = 0x4d9`).
- Диспетчер действий (`select aiactionseq().type`) — линейная цепочка `cmp eax, ID / je handler`, в v3.4 около кода 0x1916xx–0x1919xx.

## Выводы по возможности доработки
- Добавить новую FPI-команду **технически можно** бинарным патчем: формат программы известен полностью, код можно дописывать в конец блока со своими релокациями (свой «линкер»), а саму логику команды — писать на C++ в собственной DLL-плагине, добавив её в таблицу DLL/функций.
- Полное восстановление исходника на DBPro в исходном виде невозможно (имён переменных и меток в бинарнике нет), но возможна **частичная реконструкция**: кодогенератор DBPro шаблонный, есть номера строк, имена функций плагинов, все строки и числовые константы; имена глобальных переменных можно восстанавливать сопоставлением с публичным FPSC-Game.DBA.

## Разборы задач
- `notes/01_portals_doors.md` — порталы видны через закрытые двери: причина и варианты (патч обхода порталов в DBProBasic3DDebug.dll + FPI `portalblock`).
- `notes/02_level_transition.md` — очистка памяти между уровнями и передача состояния игрока (FPI без патча / новые команды `saveplrstate`/`loadplrstate`).
- `notes/03_portalblock_implementation.md` — реализованная команда `portalblock`: патч движка + BlackHelm.dll, как собирать, что проверено; v2 — закрытая дверь как окклюдер (`tools/occluder_sim.py`, `src/BlackHelm/test/occl_test.cpp`).
- `notes/04_test_level.md` — тестовый уровень: копии сегментов дверей с `visportalmode` 2/3 (`tools/make_pm_segments.py`), подготовка собранной игры (`tools/prepare_test_build.py`), планировка и порядок проверки, результаты прогонов doortest и CloseContacts (visportalmode=2 граф порталов не меняет; `tools/door_portals.py` — какие двери имеют портал в F10-дампе).
- `notes/05_map_editing.md` — работа с картами .fpm: формат, правила редактора, команды `--dump-map` / `--ascii-floor` / `--edit-map` в AltitudeEditor-cli (`C:\FPSC Maped`), проверка, тестовый уровень `mapbank\BlackHelm\doortest.fpm`.
- `notes/06_standalone_build.md` — сборка standalone-игры без редактора: `tools/fpsc_build.py --elevate` (эмуляция IPC редактора FPSBUILDGAME/FPSEXCHANGE, бэкап/восстановление файлов установки), права админа и Runtime Error 8204, проверка результата. Пример: `builds/DoorTest/DoorTest.exe`.
- `notes/07_gpu_selection.md` — игра рисует на встроенной AMD Radeon 610M, а не на RTX 5070: причина (dgVoodoo `Adapters = all`, адаптер 0 = AMD) и варианты исправления; `tools/gpu_check.ps1`, `tools/dxgi_adapters.py`.
- `notes/08_findings.md` — notable findings: why the BSP makes no portals at most doors, build pitfalls ([GAMEMAKE], v3.4/v3.5, CRLF in setup.ini), Slipgate's F9, GPU, FPS.
- `notes/keyword_tables_v35.json` — все ключевые слова FPI v3.5 с ID (`var_31d` — действия, `var_3a1` — условия).
- `disasm_v35/engine_disasm.txt` — аннотированный дизассемблер v3.5 (основная рабочая версия).

## Следующие шаги (план)
1. Выяснить, каким exe собирается игра (v3.4 или v3.5) и как билд-процесс получает `Level.exe`.
2. Найти парсер FPI (`_ai_dividetriggerblock`): как он ищет слово в `actword$` и размер массива.
3. Написать сборщик `_virtual.dat` (pack) и проверить, что неизменённая пересборка даёт байт-в-байт тот же exe и запускается.
4. Proof-of-concept: одна новая FPI-команда, реализованная в своей DLL.
