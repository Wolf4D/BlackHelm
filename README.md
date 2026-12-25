# BlackHelm

<img src="assets/icon.png" alt="BlackHelm" width="160" align="right">

An extender for the **BIMA** engine (Black Ice Mod Advanced, the FPS Creator branch built on Dark Basic Pro), made for the
game Slipgate. There is no engine source: everything is done from a disassembly of the exe and through hooks in its DLLs.
It fixes rendering, frame rate drops in fights, player movement, level loading, memory use and the build process, and adds
new FPI commands.

Details, measurements and evidence: [ENGINE.md](ENGINE.md) (engine summary) and `notes/` (write-ups by topic, in Russian and English).

## How it works

A BIMA game is a Dark Basic Pro runtime exe: a small x86 stub plus an overlay that holds the compiled engine program
(`_virtual.dat`, plain x86 code with a relocation table) and 39 plugin DLLs. On start the stub unpacks the DLLs, maps the
code and applies the relocations. The extender works at three levels:

1. **Patches of the engine program.** `tools/dbpro_exe.py` parses `_virtual.dat` (code, relocation table, plugin function
   table, string literals) and rebuilds the exe byte for byte. Each patch (`tools/patch_*.py`) checks the original bytes
   at its site, appends a code cave to the end of the code with its own relocations (type 1 plugin function, 2 string
   literal, 3 global variable, 5 code address), and puts a `jmp` to the cave at the site. The runtime's loader fixes the
   cave up like any other code. This is how `BlackHelm.dll` gets loaded, new FPI keywords are registered
   (`actword$()` entries with free IDs plus a branch at the end of the action dispatcher), and engine logic is changed.
2. **BlackHelm.dll.** The patched engine loads it with `load dll` and calls it with `call dll`. In `DllMain` it hooks
   functions in the plugin DLLs (rendering, animation, physics, d3dx, texture and level loading, the message loop): import table entries are
   replaced, and a few functions are patched in place after a byte check. Each fix has its own key in `BlackHelm.ini`
   next to the exe (the full table is in ENGINE.md, section 5). Engine globals and subroutines are reached through
   addresses the code caves pass in.
3. **Build tools.** A headless game build, texture conversion at build time, and patches applied to the built exe.

When the engine runs in build mode (`-b`), all runtime speed-ups and the player movement fixes are off and only the build fixes work: with texture
caches on, the lightmapper produced broken lightmaps.

## Fixes

### Rendering

- **Doors do not cull anything.** Rooms behind a closed door are drawn in full. Doors are dynamic entities and take no
  part in the static portal graph (`disableportal`/`enableportal` do nothing), and for most door openings BSP builds no
  portal at all: the door is an overlay segment with `tportalblocker = 0` and the cell wall is removed (in CloseContacts
  only 7 doors out of 28 have a portal in the opening). Fix: a new FPI action `portalblock=1/0` for door scripts
  (`patch_portalblock.py`, action ID 1900) tells the DLL where the closed doors are. The DLL builds a room graph from the
  map grid `map.fpmb`, adds windows found from the engine's own portals and zone boxes, and hooks the portal walk in
  `DBProBasic3DDebug`: a portal into a zone that cannot be reached from the camera's room without passing a closed door
  is rejected (`zones=1`).
- **The sky shows through a glass door.** A closed glass door blocked the portal, so the room behind it was not drawn
  and the sky showed through the glass. Fix: at level start, the DLL reads the textures of each door object (a mip level
  no wider than 256, locked read-only, ARGB/DXT1/DXT3/DXT5 alpha decoded); a door with at least 0.5% texels of
  alpha < 128 is glass and never blocks (`glassdoors=1`, one 15 ms scan).
- **Hidden objects cost as much as visible ones.** Out of 2577 objects only ~420 are shown and 2155 are hidden with
  `hide object`, but every one goes through `DrawObject`, which computes the world matrix before it checks the hidden
  flag. Fix: the five `DrawObject` call sites are redirected to a wrapper that returns early for hidden objects
  (`skiphidden=1`).
- **Thousands of redundant effect constants.** Every frame the script sets the same 22 vectors in every effect: 5430
  `SetEffectConstantV` calls per frame. Fix: the call is hooked and skipped when the effect already holds that value
  (`effcache=1`).
- **Static geometry is drawn twice.** Camera 0 renders the scene into the post-processing texture, camera 3 into the
  back buffer, and then a full-screen composite without depth overwrites everything camera 3 drew. Fix: the universe
  render is hooked and skipped for the post-processing camera (`skippostuniverse=1`, `postcamera=3`).
- **The effect is restarted for every static piece.** Almost every piece has its own lightmap (316 draw calls, 283
  texture combinations), so batching by material is impossible, and d3dx runs each piece as `Begin/BeginPass/End` with
  a state save and restore. Fix: static pieces are collected during the portal walk and drawn after it, sorted by effect;
  neighbouring pieces with the same effect continue the open pass and only change textures and constants (`unisort=1`,
  `fxreuse=1`; heavy view `Sync` 5.5 → 5.1 ms).
- **Sampler states are saved on every effect start.** d3dx starts effects with `Begin(0)`, which saves and restores all
  states through a state block, although the engine sets them again anyway. Fix: `Begin` is called with
  `D3DXFX_DONOTSAVESAMPLERSTATE` (`fxnosave=4`; `D3DXFX_DONOTSAVESTATE`, value 1, gives a green screen).
- **Weapon animation is computed twice.** The animation step runs per camera, and the player's weapon (105 meshes) is
  seen by two cameras, so its bones were updated twice for the same frame (2 × ~0.2 ms). Fix: a second
  `UpdateObjectAnimation` of the same object in the same frame is skipped (`animonce=1`).
- **Thousands of `PeekMessage` calls per frame.** The DBPro core polls the queue ~2100 times per frame, and the script
  centres the cursor every frame, which makes Windows post `WM_MOUSEMOVE`. Fix: once the queue is found empty, the next
  real poll waits for the next frame (or 16 ms), and `SetCursorPos` to the point where the cursor already is is skipped (`peekthrottle`, `samecursor`, `peekframe`).
- **File checks every frame.** The script checks that the same files exist every frame (~75 µs each through the
  engine's open-and-close path). Fix: checks go through `GetFileAttributes`, and a path that gave the same answer 100
  times is answered from memory (`existfast`, `existhot`).
- **Out of memory while loading effects.** d3dx9_31 (2006) fails with addresses above 2 GB, and the lower 2 GB run out
  halfway through loading (fragmented by texture loads), after which the heap hands d3dx blocks above 2 GB and it returns
  `E_OUTOFMEMORY`. Fix: at start the DLL reserves a heap and a pool of 64 KB slots below 2 GB and redirects all of d3dx's
  memory there through its import table (`malloc`/`new`/`HeapAlloc`, large `VirtualAlloc`), with the old path as a
  fallback (`d3dxheap`, `d3dxpool`).

### Fights and hitches

The game is limited by one processor thread, and in fights the engine's own work on that thread doubles. Measured on a
Ryzen 9 8940HX with an RTX 5070; the method and all numbers are in `notes/09_cpu_profile.md`.

- **Every animated bone is searched from the first key.** For each bone and frame the engine walks the list of matrix keys
  from the start (195 keys on average). Fix: the key is found by bisection and the engine computes the matrix from it
  (`animkey=1`, about −2 ms per frame in a fight).
- **Characters are deformed one vertex at a time.** Skinning runs on the CPU in x87 code with a matrix multiply per vertex
  and bone. Fix: the same sums with SSE (`skinfast=1`, 89 → 17.5 µs for a mesh of 1849 vertices; positions differ by
  0.000015 at most).
- **Objects at rest never fall asleep.** The script calls `ODE_SetGravity` for every physics object in every frame, and the
  command wakes the body even when nothing changes, so the contact solver works on objects that lie still. Fix: a call
  that changes nothing does not wake; a sleeping body is still woken briefly every 32 frames, so that it falls if its
  support is gone (`odesleep=1`, about −2 ms per frame in a fight).
- **A shot tests every triangle near its line.** Shots are ray casts through `D3DXIntersectTri`, with 44–75 ms spent in one
  frame. Fix: parts of models whose box the line misses are left out, and in the rest a quick test comes before the exact one;
  everything close goes to the engine's own test (`hitfast=1`; 95% of the parts are left out, no hit lost in the check against the
  engine). Every line is judged separately, so shotgun pellets are handled correctly.
- **Growing an array copies it element by element.** When something new appears, the script makes seven arrays of 17,000
  elements one longer, up to five times in a frame: 10–15 ms. Fix: a plain copy loop for one-dimensional arrays
  (`dimfast=1`, 0.142 → 0.015 ms per array). With `hitfast` the worst frame of the test fight went from 62–75 to 35 ms.
- **Walking against a detailed object.** Up to five times per test of the player's way the engine checks every triangle around him.
  Pressed against one object of the test level that was 7 ms per test: 60 FPS instead of 95, and 28 with the seam fix below, which
  repeats the test. Triangles the player cannot reach are now left out first (`castfast=1`): 100 FPS there, same results.
- **Seconds at half speed for no visible reason.** The cause is the Windows system timer, the clock by which Windows wakes up
  threads that wait for a given time. By default it ticks every 15.6 ms (64 times a second), and a timed wait ends only on
  a tick, so a thread that asked for 1 ms may sleep for up to 15. The game's main thread waits a moment in every frame (which
  call does it was not found), and when it is woken up late, the frame gets longer: for 1–20 s at a time the part of the frame
  outside `Sync` took 10–15 ms instead of 6, while the game used less processor time than usual. Fix: at start the DLL asks Windows for a 1 ms tick with
  `timeBeginPeriod(1)` (`finetimer=1`, 107 → 137 FPS standing in the start hall, no more slow seconds). Windows drops
  the request by itself when the game exits.
- **Windows moves the game between groups of cores.** On processors with several groups that have an L3 cache each (AMD with
  two chiplets) the game ends up on the group where all other programs run. Fix: it is kept on the group with the least
  other work, checked every 5 s (`cores=1`, 63 → 73 FPS in a heavy view). On other processors it does nothing.
- **`SetVector4` looks its vector up twice**, ~5400 calls per frame. Replaced by one short function (`fastvec=1`); the gain is
  within the noise.

Other programs matter as much as any of this: a busy background program can cost a third of the frame rate or more, mostly
through memory traffic, and a higher priority for the game does not help.

**To see the difference**, set `debugkey=1` in `BlackHelm.ini` and press F3 in the game: all speed-ups that act while the game runs go off, the
overlay shows `OPT OFF`, and a second press brings them back. In the test level that is about 130 FPS against 60 in the same place. Loading and
memory savings stay as they are until a restart, and bug fixes are not touched.
The Half-Life options (`camfx`, `plrinertia`, `plrgravity`, `plrjump`) go off and on with the same key.

### Player movement

The items without the word "option" are bugs of the engine itself, present without the DLL as well.

- **The player is thrown through walls and out of the map.** When a character or an object ends up inside the player, the
  physics undoes the overlap in a single step, at any speed (up to 60 units in one frame). Fix: a step is limited to 12 units sideways,
  and overlaps with movable bodies are pushed apart gradually; walls and floors behave as before (`plrpush=12`).
- **Jumps are lost, cut short or start in the air.** Three faults in the engine script: next to a wall any tiny loss of height
  counts as a head bump, in the first frame of a jump the ground test uses the speed from before the jump, and a jump may
  start whenever the vertical speed is about zero, floor or not. Fix: the script's conditions are corrected in memory, and a jump
  starts only from a floor. The edge of a ledge no longer throws the player far up: 105 units at
  most in the tests, a plain jump is 84–93 (`jumpfix=1`).
- **The player bounces like a ball while the jump key is held.** The script asks whether the key is down, not whether it was
  pressed, so he jumps again on every landing; under a low ceiling, where jumps are short, that was 9 jumps in 2.5 s. Fix: one
  press gives one jump, and the key has to be let go before the next (part of `jumpfix=1`). A press in the air that is still held on
  landing does start a jump.
- **Camera motion as in Half-Life 1** (an option, off by default): the view rolls a little when the player moves sideways,
  bobs with the steps and dips on landing. A script can only do this badly: the camera's Z angle is a roll in one
  direction of view and a nod in another. The DLL takes the real speed of the player and turns the view itself; aiming
  does not change. `camfx=1` in `BlackHelm.ini` switches it on at the start; the new FPI action `camfx=1` / `camfx=0`
  (ID 1904, `patch_camfx.py`) switches it at any time and overrides the ini. Strength: `camroll` (degrees), `cambob`, `camland`.
- **Movement as in Half-Life 1** (options, off by default). The engine sets the player's speed anew in every frame: he stops and
  turns at once, and a jump flies on with the speed it began with, slowly, as on the Moon. `plrinertia=1` adds acceleration, friction,
  sliding along walls and a little steering in the air. `plrgravity=2.2` gives the gravity of Half-Life: a jump is as high as before
  but takes 0.9 s instead of 1.4, so it is also about a third shorter: check wide gaps in finished levels. `plrjump` sets the height.
  The numbers can be changed in `BlackHelm.ini` while the game runs.
- **The player stops at nothing.** At the seam between two floor tiles he sometimes stands still with the key held, or a jump ends
  at once. A standing player touches the floor exactly; when rounding puts him a thousandth of a unit below it, the engine's
  test of the way takes the edge of the tile for a wall. Fix: a test that did not move at all is repeated slightly higher; a real
  wall stops that one as well (`seamfix=1`). 14 of 18 starts at such places got stuck before, none after.
- Still open: a player was seen stuck once in the airlock doorway of the test level. The seams may have been the cause, this is not
  confirmed (`notes/08_findings.md`).

### Level loading (CloseContacts: 31.6 → ~8.7 s)

- **The level is unpacked on every start.** The script extracts `levelN.zip` into `levelbank\testlevel` every time
  (187 files, 118 MB, ~1 s). Fix: the EnhancementsFREE block commands
  (`OpenFileBlock`, `ExtractFileFromBlock`, redirected at their incremental-link thunks) and DBPro `delete file` are
  hooked. A marker `bh_levelzip.txt` stores the archive signature (path, size, write time) and the size and time of each
  extracted file; a file is extracted again only if the archive or the file on disk changed (`levelzip=1`, −1 s).
- **The same texture is loaded many times.** 8871 texture loads for 1383 distinct files: the same file under different
  path spellings (`\` and `/`, letter case). Fix: `D3DXCreateTextureFromFileExA` is hooked, the path is normalised, and a
  repeated load with the same parameters gets the already created texture with `AddRef` (`texcache=1`).
- **DDS textures are recompressed while the level loads.** At "half" texture quality the game asks for a 2048 DDS as 1024.
  d3dx then decompresses the DXT data, downscales it and compresses it again, ~240 ms per file, and the result is thrown
  away on exit, so every start pays for it again. Fix: this work is done once, when the game is built. The build gives
  each DDS without mips a full, already compressed mip chain (`buildmips=1`, details below). While loading, the game takes
  the ready 1024 level straight from the file with `D3DX_SKIP_DDS_MIP_LEVELS` and recompresses nothing (`texfast=1`, ~1 ms per
  file). DDS files that come with a full chain need no work in the build.
- **Effects are compiled on every load.** 235 `D3DXCreateEffectFromFileA` calls for 45 distinct `.fx` files, each
  compiled from source. Fix: each file is compiled once with `D3DXCreateEffectCompiler`, the bytecode is kept, and later
  loads call `D3DXCreateEffect` from it (`fxcache=1`, 2.4 → 0.5 s).
- **Probing for images that do not exist.** 26,000 `D3DXGetImageInfoFromFileA` calls, 23,000 of them for missing files:
  `GetImageFileExist` tries extension variants, and `GetTextureCore` asks twice in a row. Fix: answers are cached;
  "not found" answers live only until the level has loaded, because scripts create files and check them right away
  (`infocache=1`, 0.53 → 0.12 s).
- **`universe.dbu` is read 4–12 bytes at a time.** The Basic3D universe loader (`+0x40B40`) makes ~349,000 `ReadFile`
  calls. Fix: three instructions of that one function are patched after a byte check:
  the open reads the whole file into memory with one `ReadFile`, the 31 read sites copy from memory, and the close frees
  the buffer (`uniread=1`, −0.4 s). Hooking kernel file calls in import tables would be simpler, but the antivirus
  deletes such a DLL.
- **Model JPGs are decoded once per mip level.** For textures that are not DDS/PNG/TGA, `GetTextureCore` creates the
  texture and then calls `D3DXLoadSurfaceFromFileA` for every mip level with the whole file (11 decodes of a 1024×1024
  JPG, ~125 ms per load). Fix: the decoded image is kept and every level is filled from memory (`surfcache=1`, −0.4 s).
  At build time such textures are also converted to DDS next to the model, and the texture name inside the `.dbo` copy
  is changed to `.dds`; the pixels are byte-identical to what the engine builds (`buildtex=1`; the game's device runs
  x87 in single precision, so the conversion does the same with `_controlfp(_PC_24)`).
- **DDS files without mips.** ~575 DDS files with a single level were downscaled and given a mip chain by d3dx on every
  load. Fix, at build time: the `CopyFileA` hook in `DBProFileDebug` builds the full chain for each such DDS copied into
  the game (top level unfiltered, lower levels with d3dx defaults, as the game did at load); the file is replaced only if
  size, format and chain match and the top level is byte-identical (`buildmips=1`; CloseContacts 20.8–23.4 → 12.5–12.9 s).
  The runtime fallback came first and stays on: a texture that d3dx still spends over 10 ms rebuilding is saved as a
  ready DDS to `%LOCALAPPDATA%\BlackHelm\texcache`, keyed by path, size, date and load arguments, and loaded from there
  next time (`texdisk=1`). With `buildmips` it only catches the few files the build skips (unusual formats) and games
  built without the patched engine.

### Memory

- **Every character loads its own copies of the held weapon models.** For each character the engine calls `load object` on
  the `vweap.dbo` of every gun active on the level, with nothing shared between the copies. The held weapon just follows
  the hand, its own animation is not played, but `pistol226` carries the whole first-person animation in that file: 6.6 MB
  of keys against 0.18 MB of model. In CloseContacts that is 42 copies, 277 MB. Fix, at build time: when the build copies a
  `vweap.dbo`, the animation block of the copy is emptied (`buildvweap=1`). It is done only if the first frame equals the
  model's own pose, so the weapon stays where it was in the hand; otherwise the file is kept and the log says why. Source
  files are not touched. Process memory after loading CloseContacts: 1937 → 1604 MB.
- **The same picture under several names.** `lightpost_01_D2.dds`, `1seg_arch.dds` and `2seg_arch.dds` are one file, and the
  engine loads each as its own texture. The texture hook compares a file with the loaded ones of the same size and load
  arguments (a quick key, then byte by byte) and returns the texture already made (`texsame=1`; CloseContacts: 45 textures,
  about −50 MB, 0.2 s of checks, the picture is the same).
- **What limits a level.** The exe is large address aware, so the process has 4 GB, but d3dx only works with memory below
  2 GB, and that part is nearly full after loading (see `d3dxheap`/`d3dxpool` in ENGINE.md). Copies of a character share
  their animation (`CloneShared`); each one adds only its geometry, 0.2–0.3 MB.

### Build and launch

- **A build without the editor hangs.** In build mode (`FPSC-Game.exe -b`) the engine talks to the editor's Build Game
  dialog through the file mappings `FPSBUILDGAME` and `FPSEXCHANGE` (with `MUTEX_`/`EVENT_` objects): it sets dword 44
  to 1 and waits until the dialog clears it. Fix: `tools/fpsc_build.py` creates these mappings and plays the dialog's
  side, writes `buildsetup.ini`/`build.ini`, follows the engine's self-restart per level (`-bl<N>`), and backs up and
  restores the install's files.
- **The game runs on the integrated GPU.** On a laptop the integrated GPU is adapter 0, and the game takes adapter 0.
  Fix: `tools/gpu_exports.py` adds an export directory to the exe stub with the data exports `NvOptimusEnablement` and
  `AmdPowerXpressRequestHighPerformance` = 1, which the NVIDIA and AMD drivers read at process start. The values sit
  outside the export directory range, otherwise Windows treats them as forwarders.
- **One exe for all levels does not work.** If a launcher restarts the same exe, the level number is always 1:
  `setup.ini leveladv` only picks the archive (`level<leveladv>.zip`), while `gamelevel`, which drives `levelequal`,
  win zones and loading screens, is reset to 1 at game start. Fix: `patch_leveladv.py` replaces that reset with
  `gamelevel = leveladv` when `leveladv > 0`. Also, `nextlevel` appends a new `leveladv=` line to `setup.ini` on every
  transition; at start the DLL keeps only the last value (`leveladvfix=1`). `nextlevel=N,quitgame` then ends the
  process cleanly, and the next start opens level N.
- **Player state between levels.** New FPI actions `saveplrstate` and `loadplrstate` (IDs 1901/1902,
  `patch_plrstate.py`) write and read `plrstate.ini`: health, lives, armour, the weapons in slots 1–10 by gun name, the
  clip and reserve ammo arrays, and the names of collected entities (keys and items). The cave passes the DLL a table of
  engine variable addresses, and the DLL gives weapons by calling the same engine subroutines as `giveplrweapon`.
  A gun that the new level does not use was loaded only half way: the engine loads gun models at level load only for guns
  flagged as needed (start slots, pickups, enemy weapons), and a gun given later left a second copy of its HUD model on
  screen. So the patch also hooks the start of the gun load loop: the DLL flags the guns from `plrstate.ini` first, and
  they load with the level like guns placed on the map.

## Building

### Requirements
- Windows and FPS Creator with BIMA **v3.5** (the engine program patches are made for this version; they check the
  version string and the bytes at each site and refuse anything else).
- Visual Studio 2022 Build Tools with the x86 C++ compiler.
- Python 3 with `pefile`, `capstone` and `numpy`.

### 1. BlackHelm.dll
```
src\BlackHelm\build.bat
```
Output: `src\BlackHelm\out\BlackHelm.dll` (x86, static CRT, no extra dependencies).

### 2. The engine that loads the DLL
```
python tools\patch_portalblock.py "<FPS Creator>\FPSC-Game.exe" build\FPSC-Game_portalblock.exe
```
Put the patched exe in place of the install's `FPSC-Game.exe` (keep the original) and `BlackHelm.dll` in the install
root next to it. Door scripts that use `portalblock` need the patched engine; the stock one does not know the word.
`scripts/` holds the four stock door scripts (`autodoor`, `dooruse`, `doorkey`, `doorremote`) with `portalblock` added: copy them to
`Files\scriptbank`, or add the same three places to your own door scripts. Small changes besides: `autodoor` opens from 100 units instead
of 75, does not hold the player while it opens and closes from 125; the prompts are higher on the screen (`hudy=60`); `dooruse` waits until the use key is let go,
so that holding it does not open and close the door in turn; `doorkey` shows its prompt only to a player without the key.

### 3. The game
```
python tools\fpsc_build.py --elevate --name MyGame --out builds ^
    --level mapbank/mygame/level1.fpm --level mapbank/mygame/level2.fpm ^
    --template tools\templates\slipgate_lightmapped.ini
```
- The engine needs administrator rights, so `--elevate` brings up a UAC prompt.
- The script backs up the install's files before the build and restores them afterwards.
- The built exe gets `gpu_exports`, `patch_leveladv`, `patch_plrstate` and `patch_camfx` (turn the last three off
  with `--no-leveladv`, `--no-plrstate` and `--no-camfx`). `BlackHelm.dll` and `BlackHelm.ini` are put next to the exe.
- `patch_stack` gives each thread 2 MB of address space for its stack instead of 10 (`--no-stack` turns it off): about
  250 MB more free addresses in the 4 GB.
- dgVoodoo is not put into the game. `--dgvoodoo DIR` copies `D3D9.dll` and `dgVoodoo.conf` from that folder: no gain on an
  RTX 5070, 31 FPS against 25 on an integrated Radeon 610M.
- `buildmips`, `buildtex` and `buildvweap` run inside the build when `BlackHelm.dll` is in the install root; what they did is
  in the install's `BlackHelm.log`.
- The template must have a `[GAMEMAKE]` section, otherwise lightmaps are not computed.

More in `notes/06_standalone_build.md`.

A game built in the editor can be brought to the same state by hand: patch its exe with the `tools\patch_*.py` scripts
(`python tools\patch_leveladv.py in.exe out.exe`, the same for the others) and put `BlackHelm.dll` next to it.

The engine disassembly (`disasm/`, `disasm_v35/`) and the unpacked engine files (`extracted/`) are not in the
repository; `tools/parse_virtual.py` and `tools/build_disasm.py` rebuild them from your own copy of the exe,
`tools/dis_stub.py` does the same for the stub
(see `notes/00_exe_format.md`).
