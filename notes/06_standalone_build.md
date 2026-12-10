# 06. Сборка standalone-игры (Build Game) без редактора

Дата: 2026-12-08. Инструмент: `C:\BlackHelm\tools\fpsc_build.py`. Проверено на BIMA v3.5 из установки
(`C:\Program Files (x86)\The Game Creators\FPS Creator\FPSC-Game.exe`): `mapbank\BlackHelm\doortest.fpm` →
`C:\BlackHelm\builds\DoorTest\DoorTest.exe` за 16 с.

## Быстрый старт

```
python C:/BlackHelm/tools/fpsc_build.py --elevate --name DoorTest --out C:/BlackHelm/builds \
    --level mapbank/BlackHelm/doortest.fpm
```
- `--elevate` обязателен (см. «Права»). Windows покажет запрос UAC для python — его подтверждает пользователь.
- Несколько уровней: повторить `--level` (порядок = порядок уровней). `--fpi` — экран загрузки на уровень
  (последний повторяется; по умолчанию `languagebank\english\gamebank\mygame\loadingpage1.fpi`).
- Любой ключ buildsetup.ini: `--set GAMEPROFILE.title=languagebank\...\titlepage.fpi`, `--set GAMEPROFILE.slot1=eai\crowbar1`,
  `--set GAMERUN.producelogfiles=1`, `--set GAMEMAKE.lightmapping=0`.
- Шаблон настроек — текущий `buildsetup.ini` установки (то, что последний раз выставили в диалоге Build Game),
  либо `--template <файл>`.
- Код возврата: 0 — exe собран и движок сообщил об окончании; 2 — нет; 3 — UAC отклонён.

Результат: `<out>\<name>\<name>.exe`, `Files\` (только используемые ресурсы, `levelbank\levelN.zip`),
`setup.ini` (realgameview=1, `[GAMEPROFILE]` с levelmax/levelfpmN), `userdetails.ini`, msvc*.dll.
Лог: `C:\BlackHelm\build_backup\<время>\build_log.txt` (все статусные строки движка `[030]…[322]`, «Saving all media…»).

## Как это устроено в оригинале (исходники FPSC + дизассемблер EnhancementsFREE.dll)

1. Кнопка «Build» в редакторе (FPSC-Game.DBA ~57440, обработчик BUTTON_CLICKED=10):
   `_gridedit_save_test_map`, сохраняет `editors\gridedit\temp.fpm`, пишет `buildsetup.ini` (корень установки,
   формат setup.ini: [GAMERUN] [GAMEMULTIPLAYER] [GAMEMAKE] [GAMEDEBUG] [GAMEPROFILE] + levelmax/levelfpmN/levelfpiN)
   и `build.ini` (`[BUILD] path=<папка>\ name=<Имя>.exe`), затем через FPSEXCHANGE просит FPSCreator.exe
   запустить `fpsc-game.exe -b`.
2. `FPSC-Game.exe -b` (~3700): `gcompilestandaloneexe=1`, `setupfilename$="buildsetup.ini"`, читает build.ini.
   `-bl<N>` — то же, но начать с уровня N.
3. `_gameflow_default`: открывает file map `FPSBUILDGAME`, ставит dword 40=12, **dword 44=1**, строку статуса в 1000 и
   крутится `while get file map dword(1,44)=1 : wait for file map event`. Сбрасывает 44 только диалог Build Game
   редактора → **без редактора движок висит вечно**. Это единственная блокирующая точка.
4. Для каждого уровня: строит вселенную, лайтмапы, `levelbank\levelN.zip`, собирает список файлов
   (`..\buildfiles.ini`), `_main_game_buildexe` копирует ресурсы в `<path>\<name>\Files`, FPSC-Game.exe → `<name>.exe`,
   пишет setup.ini/userdetails.ini. После уровня N<levelmax движок **перезапускает себя** `FPSC-Game.exe -bl<N+1>`
   (V118: обход лимита памяти) и завершается.
5. В конце: FPSBUILDGAME dword 24=1 (закрыть диалог), FPSEXCHANGE: строка 1000 «FPSC-MapEditor.exe», 1256 «-r»,
   dword 924=1 (просьба перезапустить редактор).

### IPC (одинаково в редакторе `IPC.cpp` и в плагине EnhancementsFREE.dll)
- Объекты: file mapping `<имя>` (размер+8), мьютекс `MUTEX_<имя>`, событие `EVENT_<имя>` (manual-reset).
- Первые 8 байт — `tInterData {ServerPID, ClientPID}`; смещения в `set/get file map dword` считаются **после** них.
- `wait for file map event` = `ResetEvent` + `WaitForSingleObject(5000 мс)`. Хост видит «событие сброшено» →
  обрабатывает → `SetEvent`. Без хоста каждое ожидание просто длится 5 с.
- Команды плагина: `OpenFileMap` (OpenFileMappingA, иначе CreateFileMappingA), `SetEventAndWait`, `Get/SetFileMapDWORD`,
  `Get/SetFileMapString`, `CloseFileMap`.

## Что делает fpsc_build.py
1. Бэкап в `C:\BlackHelm\build_backup\<время>\`: `build.ini`, `buildsetup.ini`, `buildfiles.ini`, `setup.ini` из корня
   установки и весь `Files\levelbank` (сборка перезаписывает `level1.zip` и `testlevel`).
2. Пишет `buildsetup.ini` (шаблон + уровни + `--set`) и `build.ini`.
3. Поднимает «хост»: создаёт FPSBUILDGAME / FPSEXCHANGE / FPSTESTGAMEDIALOG и в цикле отвечает на ожидания:
   FPSBUILDGAME 44→0, логирует строку статуса (1000), отмечает 24=1 как «готово», FPSEXCHANGE 924 игнорирует.
4. Запускает `FPSC-Game.exe -b` (cwd = корень установки), ждёт, пока не останется ни одного FPSC-Game.exe
   (учитывает перезапуски `-bl<N>`).
5. Восстанавливает бэкап (сравнивает побайтно, пишет только отличающиеся), проверяет наличие exe.

## Права (важно)
- FPSC-Game.exe имеет манифест requireAdministrator (запуск без прав → WinError 740). Редактор тоже работает от админа,
  поэтому за годы в `Files\entitybank`, `segments` и т.д. накопилось ~1180 файлов (`*.bin`, `*.dbo`), которые
  обычный пользователь не может перезаписать (созданы админом, без ACE пользователя). Пример — `buildfiles.ini` в корне.
- Запуск с `__COMPAT_LAYER=RunAsInvoker` обходит манифест, но движок падает на `[170] Loading entity bank`:
  **«Runtime Error 8204 - File is not open at line 42197»** (не смог открыть на запись .bin сущности).
- Поэтому `--elevate`: скрипт перезапускает себя через UAC (ShellExecuteEx «runas») и вся сборка идёт в админском
  процессе. Без `--elevate` скрипт предупреждает и пробует RunAsInvoker (годится только для чистой установки).
- Агент не нажимает «Да» в UAC за пользователя.

## Проверка результата
- `<name>.exe`, `Files\levelbank\level1.zip` (doortest: 442 КБ), `setup.ini` с правильным `levelfpm1`;
  DoorTest: 435 файлов, 106 МБ.
- В логе нет `Runtime Error`; последняя строка движка — «Saving all media to executable folder...», затем
  `engine reported finish: True; exe exists: True` и `install files restored`.
- Установка после сборки побайтно совпадает с бэкапом (проверено).
- Игровой запуск — вручную (полноэкранное окно). Для проверки патча движка в собранную игру подкладываются
  файлы через `tools/prepare_test_build.py` (см. 04_test_level.md).

## Ограничения / заметки
- Одновременно с открытым редактором FPS Creator не запускать (общие file map'ы и файлы).
- Мультиплеерная (arena) сборка не проверялась.
- Если сборка упала, установка всё равно восстанавливается; при таймауте (`--timeout`, по умолчанию 1800 с)
  FPSC-Game.exe оставляется живым для осмотра.
- Сборка из редактора даёт тот же результат, но предварительно сохраняет открытую карту в `mapbank\testmap` —
  скрипт этого не делает: собирается ровно указанный .fpm.

## How the CC_Base/CC_PM2 test builds differ from the author's build (checked 2026-12-09)
- **Template.** The builds ran with `--template "C:/Slipgate Build/Data/Level1/setup.ini" --set GAMERUN.realgameview=0`. That is a game `setup.ini`, not a `buildsetup.ini`: it has **no `[GAMEMAKE]` section** (lightmapping, its quality, `extracollisionbuilddisabled`, ...), so the build ran with engine defaults. The loading page was the default `mygame\loadingpage1.fpi` instead of `Slipgate_D1\loadingpage1.fpi`.
- **Level data in `C:\Slipgate Build\Data\Level1\Files\levelbank\level1.zip`:**
  - built 2025-03-27;
  - 158 lightmaps, `universe.dbo` 19.2 MB;
  - `map.ent` 7802 bytes.
- **Our build:**
  - `CloseContacts.fpm` from the install mapbank, inner files dated 2025-03-07;
  - 253 lightmaps, `universe.dbo` 10.9 MB;
  - `map.ent` 7713 bytes.
  - Geometry (`map.fpmb`, `header.dat`) is byte-identical; the entities differ.
  - So the install's `CloseContacts.fpm` is older than the revision the author's level was built from.
- The install's `buildsetup.ini` is from 2026-09-01 and not about Slipgate (`mygame`, `Otherside.exe`). The author's real build settings for Level1 are not on disk; `FPS Creator_old\buildsetup.ini` is from 2021.
- Experiment: the author's `level1.zip` was put into `test\cc_base` (ours saved as `test\cc_base_level1_ourbuild.zip`). The patched v3.5 exe loads it, and portalblock puts the blockers on the doors.
- **Result (2026-12-09):** with the author's `level1.zip` the see-through walls in `test\cc_base` are gone, per the author. So the cause was the level build (no `[GAMEMAKE]` in the template, older fpm), not the v3.5 exe, dgVoodoo or BlackHelm.dll.
- Consequence: the portal-graph conclusions for CloseContacts in 03/04 (2 of 12 doors have a doorway portal, the PM2 result) were drawn from **our** build's universe. On the author's universe the graph may differ; they need re-checking with an F8 dump on `test\cc_base`.

### Accepted build settings for CloseContacts (2026-12-09)
- Template `tools\templates\slipgate_lightmapped.ini` = `Slipgate Build\Data\Level1\setup.ini` (title is skipped, Slipgate weapons) plus the editor's `[GAMEMAKE]` lightmap block from the install `setup.ini`: `lightmapping=1`, texsize 256, quality 16, ambient 2, boost 4, atten 14, blur 1.
- Without `[GAMEMAKE]` the builder does not compute lightmaps and packs whatever lies in the install `levelbank\testlevel` (253 stale files from 2026-09-14): wrong, bright lighting.
- With the template the build computes 155 lightmaps for the level (author: 158).
- **Bug found and fixed (2026-12-09):** in the build process the patched engine loads BlackHelm.dll, and its runtime texture/effect shortcuts (texcache, texfast, texdisk, fxcache, existhot, ...) were active while the lightmapper ran. Result: the lift-shaft wall and other lightmapped surfaces showed only blurred lightmap patches, and corridors were too dark. The lightmapper thread count is not the cause (lightmapthreadmax=1 gave the same). Now the DLL turns all runtime shortcuts off when the command line has  -b; buildmips stays on. The install's BlackHelm.dll was updated (previous one in build_backup\engine_orig\BlackHelm_install_prev.dll).
- With the fix the build matches the author's look at the lift start and in the corridor. Reference test build: builds\CC_LM2 / test\cc_lm2 (load 12.5 s).
- Command: `python tools\fpsc_build.py --elevate --name CC_LM2 --out builds --level mapbank\Slipgate\Demo\CloseContacts.fpm --template tools\templates\slipgate_lightmapped.ini`
## fpsc_build.py fixes (2026-12-10)
- The elevated copy ran in `tools\`, so relative `--out`/`--template` pointed into `tools\` and a missing template crashed it after the backup. It now starts in the caller's folder.
- `buildsetup.ini` was opened for writing before the template was read, so that crash left it empty (and admin-owned). The text is now made first; and if an install root file is empty at backup time, the last non-empty backup copy is taken as its backup, so the restore puts the good file back.
