# The BIMA engine (FPS Creator / Black Ice Mod Advanced): what we know

<img src="assets/icon.png" alt="BlackHelm" width="96" align="right">

A summary of everything found while working on Slipgate (December 2026). Details, measurements and evidence are in `notes/01…09`.
This file covers how the engine is built, its pitfalls, and what `BlackHelm.dll` does.

## 1. What a game is made of

### Exe
- Dark Basic Pro runtime (2008). The exe is an x86 PE stub (124 KB, class `CEXEBlock`) plus an overlay at `0x1F000`:
  records `[u32 len][name][u32 size][data]` — `_virtual.dat` (the compiled engine program), 39 plugin DLLs
  (`dbprocore`, `DBPro*Debug`, `Matrix1Util_*`, DarkAI, ODE, PhysX, EnhancementsFREE…) and a few `.fx` files.
- On every start the stub unpacks everything into `%TEMP%\dbpdataN` (~4.5 s) and loads the DLLs from there. If the process
  is killed, the folder stays (we had 39 of them, 1 GB).
- `_virtual.dat` is neither compressed nor encrypted. The format and relocation types (1 plugin function, 2 literal,
  3 variable, 4 constant, 5 rel32, 6 table 8) are in `notes/00_exe_format.md`. `tools/dbpro_exe.py` reads the exe and rebuilds it byte for byte.
- Every statement is preceded by `mov [var_10], N` — the line number in the BIMA source (debug runtime). The v3.4 source
  is ≈ 77,500 lines (the public FPSC-Game.DBA has 64,236).

### Versions
| Where | Engine |
|---|---|
| `C:\Slipgate Build\Data\LevelN\Level.exe` (the author's game) | v3.4, 13/01/2025, every level uses the same exe |
| `FPS Creator\FPSC-Game.exe` (the install) | v3.5, 13/07/2025 |
- Only `_virtual.dat` and the stub differ; all 39 plugin DLLs are identical (including `DBProBasic3DDebug.dll`, md5 `50bcbb4e…`).
- `BlackHelm.dll` hooks in the plugin DLLs work on both versions; the binary patches of the program (`portalblock` and others) target v3.5.

### FPI
- Action keywords are the array `actword$()` (`var_31d`), conditions `var_3a1`; the full v3.5 list with IDs is `notes/keyword_tables_v35.json`.
  IDs match the constants of the public source (`AIACTPASSTOSETUP = 1241`).
- The parser scans `actword$(0..1984)`, so a new word with a free ID is recognised without other changes.
- The action dispatcher is a linear chain of `cmp eax, ID / je handler`.
- A new FPI command can be added by a binary patch: append code to the end of `_virtual.dat` with its own relocations and
  call your own DLL (`load dll` + `call dll`). This is how `portalblock` is done (`tools/patch_portalblock.py`, notes/03).
  Also `tools/patch_plrstate.py`: FPI `saveplrstate` / `loadplrstate` (health, armour, lives, weapons, ammo, collected items → `plrstate.ini`) and preloading of carried guns at level load (notes/02); `fpsc_build.py` applies it to the built exe.
  `tools/patch_camfx.py`: FPI `camfx=1/0` (ID 1904) → `BH_CamFx`; chained onto the same two jumps, so it goes before or after `patch_plrstate.py`; also applied by `fpsc_build.py`.
  Also `tools/patch_leveladv.py`: the level number at start = `setup.ini leveladv` (one exe for all levels, restarted by a launcher, notes/02); `fpsc_build.py` applies it to the built exe.

### Level and map files
- `.fpm` is a ZIP (ZipCrypto, password `mypassword`): `header.dat`, `map.fpmb` (grid of 21 layers × 41 × 41), `map.fpmo/.fpml`
  (overlays), `map.seg`, `map.ent`, `map.ele` (entities, version 218), `map.way`, `cfg.cfg`. Cell format and editor rules — notes/05.
- A built level: `Files\levelbank\levelN.zip` (encrypted ZIP) and the unpacked `levelbank\testlevel`:
  `universe.dbo/.dbu/.eff/.ele/.lgt`, `universephy.dbo`, `mapN.obs`, `lightmaps\N.dds`, a copy of `map.fpmb`.
- A room ceiling is a cell of layer l+1 with ground=2, tile 6. Without it there is no ceiling.

### setup.ini
- **CRLF only.** With LF the engine crashes at start: `Runtime Error 118 at line 45375`. Git Bash `sed -i` silently
  turns CRLF into LF — edit only while keeping `\r\n`.
- Slipgate writes its own state into `setup.ini` (`Loading`, `LevelJump`, `LevelHasStarted`, `Closed`, volume, gamma)
  and `.bin` entity caches into `Files\entitybank`. This is normal.
- In Slipgate F9 is quick save, which in the install's `setuplevel.fpi` landed in the exit state (the game closed).
  Fixed in the install (exit is state 30). BlackHelm debug keys are therefore F6/F7/F8.

## 2. Building a game (Build Game)

- The editor writes `buildsetup.ini` and `build.ini` to the install root and starts `FPSC-Game.exe -b` (`-bl<N>` — start
  from level N; after each level the engine restarts itself to get around the memory limit).
- The engine talks to the editor through the file mapping `FPSBUILDGAME` (+ `FPSEXCHANGE`): it sets dword 44=1 and waits until
  the editor dialog clears it. **Without the editor the build hangs forever** — `tools/fpsc_build.py` emulates that side
  (notes/06). IPC format: the first 8 bytes are PIDs, mutex `MUTEX_<name>`, event `EVENT_<name>`, 5 s wait.
- `FPSC-Game.exe` requires administrator rights (manifest); ~1180 files in `entitybank` are owned by the administrator.
  Without the rights: `Runtime Error 8204 - File is not open at line 42197`. Hence `--elevate` (the user confirms UAC).
- **The `[GAMEMAKE]` section is required.** Without it (for example with a game `setup.ini` as the template) lightmaps are not
  computed, and the level gets whatever is left in the install's `levelbank\testlevel` from the previous build.
  The accepted template for Slipgate is `tools/templates/slipgate_lightmapped.ini` = `Slipgate Build\Data\Level1\setup.ini`
  (title screen skipped) + the editor's lightmap block (`lightmapping=1`, texsize 256, quality 16, ambient 2, boost 4).
- Level build steps: `[200]` segment cloning → `[210]` CSG → `[220]` universe → `[240]` portals →
  `[259]` removal of old lightmaps → `[273–278]` saving effects, universe, ELE/LGT → `[276]` lightmapper
  (multithreaded, "Mapping Object / Calculating Object Light / Saving Textures") → `[280…322]` entities and the rest.
- The build copies only used files (`buildfiles.ini`) with `CopyFileA` from `DBProFileDebug.dll`.
- The install's `CloseContacts.fpm` is older than the revision the author's game was built from (same geometry, different entities).
- The exports `NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance` in the exe stub (`tools/gpu_exports.py`,
  run after every build) make a laptop give the game the discrete GPU. The values must not lie inside the
  export directory range — Windows would treat them as forwarders (notes/07).

## 3. Rendering, physics and the script

### Portals and BSP
- Portals are static: at load, segment limbs are added with `make static limb …, tportalblocker`, then
  `build static portals` (`BuildNodeTreePortals`) runs once. `tportalblocker` comes from the segment's `visportalmode` (0 overlay, 1 normal, 2 solid).
- Traversal: `DBProBasic3DDebug+0x3f11c` (thiscall CUniverse: prevArea, depth, area), depth up to 18, walks all simple
  paths; portal box vs frustum test at `+0x2097e`, frustum narrowing `SetupPortalFrustum` (`+0x2053e`). Meshes are drawn once
  per frame (the mesh stamp is compared with the frame counter `universe+0x15c`).
- `CUniverse*` is the global at `RVA 0xbbc24`; zones are a vector at `+0x1b4`, zone portals a vector at `+0x70`; zone box `+0x00/+0x0c`.
- Doors are dynamic entities and take no part in the portal graph. `disableportal/enableportal` cull nothing,
  `Enable/DisableNodeTreeOcclusion` are empty stubs.
- **BSP does not cut most door openings**: a door is an overlay with `tportalblocker = 0`, and the cell wall is removed.
  In CloseContacts 7 doors out of 28 have an exact portal in the opening. `visportalmode=2` does not change the graph, `=3` walls the opening up.
- So BlackHelm culls by zones from `map.fpmb` (`zones=1`, notes/03 v3): a room graph built from the grid + windows found
  from the engine's portals and zone boxes; closed doors with `portalblock=1` cut cell edges.

### The frame
- The script calls `Sync` once per frame; cameras: 0 renders the scene into the post-processing texture, 3 into the back buffer, then bloom
  and a full-screen composite without depth, which overwrites everything camera 3 drew before it (`skippostuniverse`).
- The game is CPU-bound. ~20 µs of engine work per draw call (the device ~8): effect `Begin/BeginPass/End`, matrices, checks.
  200 → 500 draw calls give 13 → 25 ms. d3dx starts effects with `Begin(0)` → state save/restore through a state block.
- Almost every static piece has its own lightmap: 316 static draw calls use 283 different texture combinations, so
  batching by material is impossible without lightmap atlases.
- 2577 objects / 11,513 meshes, ~420 shown, 2155 hidden with `hide object`, but all of them go through `DrawObject`, which
  computes the world matrix before checking the flag (`skiphidden`).
- Every frame the script sets 22 identical vectors in every effect: 5430 `SetEffectConstantV` calls (`effcache`).
- The DBPro core spins `PeekMessage` ~2100 times per frame; the script centres the cursor every frame (`SetCursorPos`), which
  produces `WM_MOUSEMOVE` (`peekthrottle`, `samecursor`, `peekframe`).
- Every frame the script checks that `water\Bubble.png` and `post-depthoffield.fx` exist (~75 µs per check) — `existhot`.
- dgVoodoo (D3D9 → D3D11): on the RTX no real difference now (78 FPS against 80–82 without it), on the integrated AMD it gives 31 FPS against 25 (heavy view, 2026-12-23). Not put into builds by default; `fpsc_build.py --dgvoodoo DIR` adds it.
- The integrated AMD Radeon 610M is adapter 0, so without the hint exports the game renders on it, not on the RTX.

### Animation and skinning
- Both run on the CPU, inside `Sync`. In a fight animation took 19–24% of `Sync` and skinning 11–13% before the fixes.
- Animation: `DBProBasic3DDebug+0x265CC`; the key of a bone is looked for at `+0x25BC0` from key 0 (keys of 132 bytes, 195 walked on
  average). A start index exists (`anim+0x138`), but the engine never sets it to anything but 0 (`animkey`).
- Skinning: `+0x2F3A4(obj, frame, mesh)`, x87, one matrix multiply per vertex and bone (`skinfast`). Changed meshes get the flag
  `+0x3E9`, and the uploader `+0x1FCC` then locks the whole vertex buffer with flags 0.

### Physics (ODE)
- `DBProODEDebug`: the object array is `+0x7C42C`..`+0x7C430`, 220 bytes per entry (body +4, geom +8, id +0x10, type +0x68). In a body:
  position +0x98, speed +0xE8. The step is at `+0xDE1B`, the contact handler at `+0x6090`.
- The solver is `QuickStep` (`+0x286BF`, 20 iterations, unoptimized build). ODE puts bodies at rest to sleep, but `ODE_SetGravity` wakes
  them on every call, and the script calls it for each object every frame: 86 of 137 bodies in CloseContacts were never asleep (`odesleep`).
  Lifts with things on them, barrels and shot objects have not been tested separately with `odesleep`.
- There is one step per frame, time runs 3x, and the step is clamped below 30 FPS: jumps keep their height but go in slow motion.

### The player
- The player is an ODE sphere, object id 0xFFFE, mass 500, radius ~21. The script sets its velocity every frame (X and Z clamped to 60).
- Its contacts get an ERP of 1.1 and there is no limit on the correcting speed, so an overlap is undone in one step: a body inside the player
  throws him through walls (`plrpush`). ODE's own limit (max correcting velocity) is no cure: he then sticks to walls and cannot jump there.
- A plain jump starts with speed 84 and rises 84–93 units. A player at rest has no contacts at all; while walking he floats 1–2 units above the floor.
- The jump faults are in the script, at 0x686a5a, 0x6872e3 (head bump), 0x686977 (ground test) and 0x684303 (start condition) of the v3.4 listing.
  v3.5 has the same code shifted, so `jumpfix` finds the places by pattern.
- The start condition also reads the state of the jump key (v3.5: var_2b24, 1 = down), not a new press: with the key held the player jumped again on every
  landing. `jumpfix` keeps the condition closed from the start of a jump until the key is let go. "In a jump" is var_20cf, the pause before the next jump var_20d3.
- The script starts the jump sound in the frame of the jump and the landing sound 17–35 ms before the floor contact, with the engine's gravity and with `plrgravity`.

### The camera
- `var_bab/baf/bb3` is the player's place, camera 0 stands there plus the engine's own small bob. The order of the camera angles is X, Y, Z, so **Z turns the view
  around the Z axis of the world**: a roll when looking along Z, a nod when looking along X. A script cannot roll the view properly with `$CAZ`; `camfx` turns the view matrix.
- Walking speed is 150 units/s. The script sets the speed anew every frame: it starts with a short run-up, stops at once and turns at once; in a jump the horizontal speed is frozen.
- **The script's volume cast sticks at floor seams** (lines of the 100-unit grid) when rounding puts the player a thousandth below the floor: it returns the place it started from, though nothing is there. `seamfix` repeats such a cast 0.1, then 0.6 higher; a wall stops these too (notes/08).
- **The volume cast is expensive next to detailed objects.** It slides up to five times (`DBProBasic3DDebug` +0x17BB6, called only at +0x17E1C), and every pass puts all
  triangles collected around the player through the exact test: 7 ms per blocked cast with 2700 triangles. `castfast` leaves 15–30 of them (notes/09).
- The held weapon is an ordinary object placed in the world at the eye, so a camera moved behind the script's back leaves it behind. The sky is object 0xFE63.

### Shots and ray casts
- `IntersectObject` and `GetStaticRayCast` call `D3DXIntersectTri` for every triangle of the objects near the line. The loops are in
  `DBProBasic3DDebug`: `+0x15DDD` (parts of an object, most of the work) and `+0x3B681` (one mesh). One shot cost 44–75 ms (`hitfast`).
- A shotgun shot is 11 separate lines (`iterate` in `gunspec.txt`), one for each pellet.

### Script arrays
- `ReDimCore` in `dbprocore` makes a new array and copies the elements one by one inside nine nested loops. The script makes seven arrays of 17,000
  elements one longer whenever something new appears, up to five times in a frame: 10–15 ms (`dimfast`).
- A one-dimensional array is a table of element pointers with a 0x38-byte header in front (`dim[10]`, count, element size, type).

### Processor, timer, other programs
- The main thread waits in every frame (the call was not found) and with the default timer step wakes up late: seconds with twice the time outside `Sync`
  (`finetimer`).
- On a processor with two chiplets Windows keeps the game on the one where other programs run (`cores`).
- A busy program in the background costs a third of the FPS or more. The cause is mostly memory traffic: one thread copying large arrays takes the game from ~100
  to 33 FPS even from the other chiplet. A higher priority class does not help.

## 4. Level loading

- CloseContacts load time: 31.6 s originally → ~8.7 s now (with `buildtex` in the build).
- On every start the script unpacks `levelbank\levelN.zip` (EnhancementsFREE file block, `ExtractFileFromBlock`) into
  `levelbank\testlevel`: 187 files, 118 MB, ~1 s (fixed by `levelzip`). Loading also deletes 199 entity caches
  `entitybank\*.bin`.
- On every start the exe stub unpacks the engine and 39 DLLs into a new `%TEMP%\dbpdataN` (~0.5 s) and does not delete it
  if the game is killed. The patch `tools/stub_reuse.py` (reuse the folder) works but saves only ~0.2 s: most of the time
  goes to DBPro attaching its plugins (~30 ms per DLL). Kept as an experiment (`test\cc_lm2`, from the second start).
- Textures are loaded by `DBProImageDebug` through `D3DXCreateTextureFromFileExA`. At "half" texture quality the game asks
  for a DDS 2048 as 1024, and d3dx decompresses DXT, downscales and recompresses (~240 ms per file). On top of that the same
  files are loaded again under different path spellings (`\` and `/`, case). 8871 loads, 1383 distinct files.
- Model textures that are not DDS/PNG/TGA (JPG, BMP) are loaded by `GetTextureCore` level by level: `D3DXCreateTexture` (A8R8G8B8,
  full chain), then for each level `D3DXLoadSurfaceFromFileA` from the whole file (level 0 with POINT filter,
  the rest with the default, colour key opaque black). A 1024×1024 JPG takes ~125 ms per load, 11 decodes.
  The FPSC build copies such files as they are; the engine does not pick up a DDS next to them — the texture name is stored inside the `.dbo`
  (fields with codes 0xA1 and 0x8D: code, size, string length, string). Fixed by `surfcache` and `buildtex`.
- The game's D3D device is created without `FPU_PRESERVE`: x87 runs in single precision, and d3dx filtering in the game
  gives pixels off by ±1 compared with a tool running in double precision. To get exactly what the game produces — `_controlfp(_PC_24)`.
- Effects: 235 loads of `D3DXCreateEffectFromFileA` (from `DBProBasic3DDebug`), 45 distinct `.fx` in total, each compiled every time.
- `LoadNodeTreeObjects` (`DBProGameFX`, ~20% of the load) calls the Basic3D universe loader (+0x40B40), which read
  `universe.dbu` with `ReadFile` in 4–12 byte pieces (~349,000 kernel calls, fixed by `uniread`), and checks images with `D3DXGetImageInfoFromFileA`: 26,000 calls,
  23,000 of them for files that do not exist (`GetImageFileExist` tries variants), `GetTextureCore` asks twice in a row.
- Real file I/O is small (~10 k opens, ~0.4 s) — the time goes into d3dx processing and system calls.

### Memory
- Held weapons: for each character the script loads the `vweap.dbo` of every active gun with `load object` (lines 43438–43466),
  no sharing. CloseContacts: 42 sets, 277 MB of it unused animation of `pistol226` (fixed by `buildvweap`).
- Characters themselves share their animation: `CloneShared` keeps one set of keys per model (after a temporary full copy);
  each copy has its own geometry, 0.2–0.3 MB. A key takes 132 bytes (time, matrix, interpolation matrix) per bone and frame.
- Who allocates the memory (CloseContacts, RTX, private 1606 MB): dgVoodoo `D3D9.dll` 368, NVIDIA driver 345 (nearly every texture lies in both),
  Basic3D 275, sound 244 (`dsound` 180, `winmmbase` 55, the plugin 9), the exe with script data 68, `d3d11` 47, `DBProCore` 44, `d3dx9_31` 34.
- d3dx makes a state block (`BeginStateBlock`) for effect passes; each costs 44 KB in dgVoodoo: ~1400 blocks, 60 MB.

## 5. BlackHelm.dll

The DLL (x86, MSVC 2022, `src/BlackHelm`, built with `build.bat`) is loaded by the engine through `load dll` (the `portalblock` patch) and
hooks functions in the plugin DLLs (code patches with byte checks and import table entries). Settings are in
`BlackHelm.ini` next to the exe. Keys and defaults:

| Key | Default | What it does |
|---|---|---|
| `log` | 1 | log `BlackHelm.log`, exceptions with a stack |
| `debugkey`, `togglekey`, `dumpkey`, `dedupekey`, `capturekey` | 0, F7, F8, F6, F9 | debug keys |
| `optkey`, `optauto` | F3, 0 | with `debugkey=1`: the key switches all speed-ups that act while the game runs off and on at once, and `plrinertia`, `plrgravity`, `plrjump`, `camfx` with them (`Switch.inc`); the overlay shows `OPT OFF`, the log the average FPS of each stretch. Loading and memory savings and bug fixes are not touched. `optauto=N` switches by itself every N seconds (works without `debugkey`) |
| `overlay`, `overlayscale` | =debugkey, 3 | FPS and counters over the frame (`Present` hook) |
| `zones` | 1 | portal culling by rooms from `map.fpmb` and closed doors |
| `glassdoors` | 1 | a door whose texture has transparent texels (glass) does not block portals; checked once at level start |
| `leveladvfix` | 1 | at start keeps one `leveladv=` line in `setup.ini` (`nextlevel` appends a new one on every transition) |
| `blocking` | 1 | initial F7 state (door portal blocking); test key |
| `dedupe` | 0 | culling of repeated portal passes (unsafe, experiment only) |
| `peekthrottle`, `samecursor`, `peekframe` | 1000, 1, 1 | fewer `PeekMessage` and `SetCursorPos` calls |
| `existfast`, `existhot` | 1, 100 | file checks through attributes; a path with 100 identical answers is answered from memory |
| `existcache` | 0 | **do not enable**: breaks loading (Runtime Error 8204) |
| `skiphidden` | 1 | hidden objects do not compute matrices |
| `effcache` | 1 | skips unchanged `SetEffectConstantV` |
| `animonce` | 1 | object animation once per frame |
| `skippostuniverse`, `postcamera` | 1, 3 | do not draw static geometry a second time for the post-processing camera |
| `fxnosave` | 4 | effects do not save sampler states (`1` — green screen, do not use) |
| `unisort`, `fxreuse` | 1, 1 | level static geometry is drawn after the portal walk, sorted by effect; neighbouring pieces with the same effect do not restart it (heavy view: `Sync` 5.5 → 5.1 ms) |
| `fxmap` | 0 | diagnostics: an F9 capture labels each draw call with its effect file and object number |
| `statemgr`, `postpass` | 0 | experiments with no gain |
| `d3dxheap`, `d3dxpool` | 128, 96 | memory reserved below 2 GB for d3dx (against out of memory on effects) |
| `texcache` | 1 | loading the same texture again (normalised path) → AddRef of the ready one; reset after 120 frames without loads |
| `texfast` | 1 | for a DDS with a full mip chain the needed level is taken from the file (`D3DX_SKIP_DDS_MIP_LEVELS`) |
| `texdisk` | 1 | slow (>10 ms) textures are saved ready-made to `%LOCALAPPDATA%\BlackHelm\texcache`; a runtime fallback: the main case (DDS without mips) is handled at build time by `buildmips` |
| `fxcache` | 1 | an effect is compiled once (`D3DXCreateEffectCompiler`), then `D3DXCreateEffect` from bytecode: 2.4 → 0.5 s |
| `infocache` | 1 | `D3DXGetImageInfoFromFileA` answers from memory; failures only for the duration of the load: 0.53 → 0.12 s |
| `uniread` | 1 | the `universe.dbu` loader (Basic3D +0x40B40) reads the file in one call instead of 349,000 reads of 4–12 bytes: −0.4 s; a patch of three instructions in that function, not a ReadFile hook |
| `levelzip` | 1 | `levelN.zip` is not unpacked into `testlevel` again if the archive is the same and the files are untouched (marker `bh_levelzip.txt`): −1 s; `2` — call log only |
| `texsame` | 1 | a texture file with the same contents as one already loaded (another name, same arguments) → AddRef of that texture; works while `texcache` is alive |
| `texdefault` | 1 | textures from files go to the DEFAULT pool, without dgVoodoo's system copy (about −380 MB in CloseContacts); locks are answered from the file. The engine's device is windowed (borderless), so minimizing does not lose it, with dgVoodoo or the system D3D9; with a full-screen device of the system D3D9 the option turns itself off |
| `cores` | 1 | processors with several groups of cores and an L3 for each (AMD, two chiplets): the game is kept on the group with the least work of other programs, checked every 5 s (`Cores.inc`) |
| `fastvec` | 1 | `SetVector4` (~5400 calls per frame) in one short function; gain within noise |
| `odesleep` | 1 | `ODE_SetGravity`, called by the script for every physics object in every frame, no longer wakes bodies at rest |
| `plrpush` | 12 | bug fix: the most units physics may move the player sideways in one step; without it a character or object inside the player throws him through walls and out of the map (0 = off) |
| `finetimer` | 1 | Windows timer step of 1 ms for the game (`timeBeginPeriod`): the main thread is no longer woken up late in every frame (notes/09); off in build mode |
| `jumpfix` | 1 | bug fix: jumps are no longer lost or stopped at the start, a jump starts only when a floor is under the player, a held key gives one jump and not a jump on every landing, and the edge of a ledge no longer throws him far above a jump (at most 105 units in tests; a plain jump is 84–93) |
| `seamfix` | 1 | bug fix: the player no longer stands still at the seam between two floor tiles with the key held (`Seam.inc`). `seamlog=1`: test log, number and time of the casts every second; only with it are `seamfix` and `castfast` read again while the game runs |
| `camfx` | 0 | camera motion from the player's real movement, as in Half-Life 1: roll to the side, bob by distance, a dip on landing (`Camera.inc`, notes/08); a design option, so off by default. The start value: FPI `camfx=1/0` overrides it while the game runs, until the line in the file changes |
| `camroll`, `camrollspeed`, `cambob`, `camland`, `camweapon` | 1, 150, 1, 1, 0.4 | with `camfx`: roll in degrees, the speed (units/s) at which it is full, bob in units, strength of the landing dip, share of the bob the weapon gets; read again while the game runs when the file changes. `camlog=1`: test log |
| `plrinertia` | 0 | the player speeds up, slows down and turns as in Half-Life 1, keeps his speed in a jump and can steer a little in the air (`Move.inc`, notes/08); a design option |
| `plraccel`, `plrfriction`, `plrstop`, `plrair` | 10, 4, 45, 15 | with `plrinertia`: acceleration and friction per second (less friction = longer slide), the speed (units/s) below which the braking stays constant, the most speed the keys give in the air. Read again while the game runs |
| `plrgravity`, `plrjump` | 1, 1 | gravity off the floor (1–4) and jump height (0.2–3) as multiples of the engine's. 2.2 = the gravity of Half-Life 1: same height, 0.9 s in the air instead of 1.4, and jumps a third shorter. Work without `plrinertia`; need `jumpfix` or `plrpush`. `plrlog=1`: test log |
| `plrstuck` | 0 | test only: 1 = log what holds the player when a movement key is down and he does not move for half a second, and rises of more than 95 units above the last floor |
| `testslow` | 0 | test only: 1 = frame limiter whose value a test script changes in memory (address in the log) |
| `animkey` | 1 | the matrix key of an animated bone is found by bisection, not by walking all keys from the first (`Anim.inc`); 2 = also compare with the old walk and log differences |
| `skinfast` | 1 | characters' meshes are deformed by their bones with SSE (`Skin.inc`); 2 = run the old and the new one, log the largest difference and both times |
| `hitfast` | 1 | shots: meshes and triangles far from the line of the shot are left out before the engine's exact test (`Hit.inc`, notes/09); 2 = the engine tests all of them as well, wrong rejections are counted; off in build mode |
| `castfast` | 1 | the player's way test (`GetStaticVolumeCast`): triangles outside the box of the movement are left out before the engine's exact test (`Cast.inc`, notes/09); 2 = the engine tests all of them as well, differences are counted; off in build mode |
| `dimfast` | 1 | growing one-dimensional script arrays without the engine's element-by-element copy (`Redim.inc`, notes/09); 2 = every second call by the engine, times compared, elements checked; off in build mode |
| `hitch` | 0 | test only, with `profile=1`: logs what the main thread did in every frame longer than N ms (commands, functions) |
| `shadershare` | 0 | equal shader bytecode → the shader object already made (507 of 592 repeats, only ~14 MB) |
| `surfcache` | 1 | a non-DDS image the engine loads into a surface (`D3DXLoadSurfaceFromFileA`, weapon model JPGs per mip level) is decoded once: −0.4 s; `surfcheck=N` — byte comparison of the first N |
| `modellog` | 0 | diagnostics: time of each `load object` and the textures inside |
| `buildmips` | 1 | during a game build, DDS files without mips get a full chain (hook of `CopyFileA` in `DBProFileDebug`) |
| `buildtex` | 1 | during a build, model textures in JPG/BMP become DDS (next to the model in the build), and the name in the `.dbo` copy changes to `.dds`; pixels are byte-identical to what the engine builds. In-place test: `rundll32 BlackHelm.dll,BH_TexTest <Files folder>` |
| `buildvweap` | 1 | during a build, the unused animation is removed from the copy of each `vweap.dbo` (weapon held by a character) if frame 0 equals the model pose. In-place test: `rundll32 BlackHelm.dll,BH_VweapTest <folder>` |
| `profile`, `profilesec`, `profilems`, `profilefocus` | 0, 3, 1, — | sampling profiler of the main thread; `profilefocus=Module.dll:export` — breakdown inside one command |
| `diag`, `fxlog`, `texlog`, `filestats` | 0 | diagnostics |
| `shot`, `shotname`, `benchcam`, `autocapture`, `autodump`, `dumpraw`, `portallist` | — | frame shots (BMP), test camera, frame capture, graph dumps |

**In build mode** (` -b` on the command line) all runtime speed-ups (`castfast` too), `plrpush`, `jumpfix` and `seamfix` are forced off; only
`buildmips`, `buildtex` and `buildvweap` work. With the texture caches on, the lightmapper produced broken lightmaps (blurry blobs instead of wall textures).

### What the DLL must not do
- **Hook kernel file calls** (`CreateFileA`, `ReadFile`, `SetFilePointer`, `CloseHandle`) in plugin import tables:
  Kaspersky deletes such a DLL right after it is built. A buffer for small `ReadFile` calls worked (350,000 → 482 reads,
  −0.6 s) but was removed. Instead `uniread` patches only the `universe.dbu` loader itself — the antivirus leaves that alone.
- Cache negative file answers for long: scripts create files and check them right away.
- Take any lock while the profiler has the main thread suspended (the first version hung the game).

## 6. Pitfalls and rules

- Build test copies from one set: the author's `levelN.zip` needs `Files` from the same build (otherwise entities silently
  disappear, for example the exit switch).
- Compare FPS only with `profile=0`: the profiler itself slows the game down by up to 2×. It can also hide a problem: it sets a 1 ms timer step,
  so the slow seconds cured by `finetimer` never showed up in a profile.
- Compare FPS within one run, switching the option every few seconds: runs differ by 2–5 FPS, and background programs change the result far more.
- Replacements of engine functions have a check mode (value 2 of `animkey`, `skinfast`, `hitfast`, `castfast`, `dimfast`) that also runs the original and logs the
  differences. Use it after any change to them, not for playing or FPS.
- Before comparing an option within one run, check that it is really read again while the game runs; most are read once at the start. `seamfix` looked harmless in such a test,
  because it had never been switched off.
- A fix that repeats an engine call also repeats its cost: measure it where the call is slowest, not only where the fault was.
- Test jumps both while walking and from a standstill, and at different frame rates (`testslow`).
- `optauto=6` (or F3 with `debugkey=1`) compares the speed-ups with the engine's own code in one run and one place. CloseContacts, start hall and
  (1650, −3300): 127–134 FPS with them, 53–62 without. What was done at load time stays, so this is not the FPS of the engine without the DLL.
- Compare images with shots of the same frame (`shot=N`, `shotname`) and pairs of identical runs — two ordinary
  runs differ by up to 1–5% of pixels (the weapon sways, pickups rotate).
- `C:\Slipgate Build` is the reference, read only.
- Kill the game process after a test and check that the exe does not hold files (otherwise the DLL cannot be replaced).

## 7. Where things are

- `src/BlackHelm/` — the DLL: `BlackHelm.cpp` (core, portal hook, ini), `Zones.inc`, `Dedupe.inc`, `Overlay.inc`,
  `Profiler.inc`, `Render.inc`, `Diag.inc`, `StateFilter.inc`, `D3dxLow.inc`, `TexLoad.inc`, `LoadIo.inc`, `LevelZip.inc`, `ModelLog.inc`, `BuildMips.inc`,
  `FileStats.inc`, `GlassDoor.inc`, `FxReuse.inc`, `LevelAdv.inc`, `PlrState.inc`, `TexDefault.inc`, `Anim.inc` (`animkey`), `Skin.inc` (`skinfast`),
  `Script.inc` (`fastvec`, `odesleep`, `plrpush`, `jumpfix`, `plrstuck`), `Cores.inc` (`cores`), `Camera.inc` (`camfx`), `Move.inc` (`plrinertia`, `plrgravity`, `plrjump`), `Seam.inc` (`seamfix`), `Hit.inc` (`hitfast`), `Cast.inc` (`castfast`), `Redim.inc` (`dimfast`), `Switch.inc` (`optkey`); `test/` — offline occluder test.
- `tools/` — exe parsing and rebuilding, engine patches (`patch_*.py`), building without the editor, test copy preparation, portal and room analysis.
- `scripts/` — the stock door scripts with `portalblock`.
- `notes/` — write-ups by topic, in Russian (00 exe format, 01 portals, 02 level transitions, 03 portalblock and zones, 04 test level, 05 maps,
  06 build, 07 GPU, 08 findings, 09 CPU profile and loading).
