# 08. Notable findings

Things in BIMA / FPS Creator / Slipgate that are not obvious and that cost time or changed a decision. Details and
evidence are in the linked notes. New findings go at the end of their section.

## Portals and doors

### The BSP does not split along most doorways (2026-12-09)
- **Fact (CloseContacts):**
  - The map has 28 door entities. Altitude Editor sees 24 rooms and 31 openings between them, 14 of them doors (`AltitudeEditor-cli --dump-viszones`).
  - The engine (F8 dump of the built level: 172 areas, 894 portal records) has an exact 100×100 portal in the doorway at only **7 doors**: 74, 210, 120, 26, 34, 186, and Door1 at the start. Two more doors have a coplanar portal wider than the doorway; the rest have none.
- **Why:**
  - A BSP split plane is taken only from polygons of segments that cut the BSP (`tportalblocker` ≠ 0).
  - A door is an overlay segment with `tportalblocker = 0`, and the editor removes the room wall in that cell edge. So the doorway has no polygon of its own in its plane.
  - The plane can only arrive as the continuation of a coplanar neighbouring wall, and only if the BSP picks that wall **before** other planes cut the wall line.
  - Around the doors without a portal the space is already cut by perpendicular planes (door 16: planes along the corridor sides z=−2300 and z=−2400) and horizontal ones (the next storey's floor at y=600). The doorway piece of space has no polygon in the door plane, there is nothing to split on, and both sides of the door end up in **one area**.
- **Consequence:** any portal-based door culling (portalblock v1/v2) only works where the BSP happened to make a doorway portal. In CloseContacts that is 7 of 28 doors.
- **What does not help:**
  - `visportalmode=2` on the door segment: the portal graph is byte-identical.
  - `visportalmode=3`: the doorway becomes solid and the area is sealed. 03 and 04 have the details.
- Tools: `AltitudeEditor-cli --dump-viszones`, `tools/editor_vs_engine_portals.py`, `tools/door_portals.py`. Details in 03.

### A portal "occluder" is only as big as its doorway (2026-12-08)
- portalblock v2 culls a portal only if the whole portal, seen from the eye, lies inside the closed door's rectangle (100×100).
- In practice that is only the portal in the doorway itself. A room-sized portal behind a door projects far beyond the door rectangle.

## Building the game

### The level build depends on `[GAMEMAKE]`, and `setup.ini` does not have it (2026-12-09)
- If you pass the game's `setup.ini` to the build as a template, the level is built with engine defaults: other lightmaps (253 instead of 158) and `universe.dbo` 10.9 MB instead of 19.2 MB.
- In game this shows up as see-through perforated walls.
- With the author's `level1.zip` the walls are fine. The author's real build settings are not on disk.

### The install's CloseContacts is older than the one the author's game is built from (2026-12-09)
- `levelbank\level1.zip` in `C:\Slipgate Build` was built on 2025-03-27.
- `mapbank\Slipgate\Demo\CloseContacts.fpm` in the install has files dated 2025-03-07.
- The geometry is byte-identical, but the entities (`map.ent`) differ.

### The author's game is engine v3.4, the install is v3.5 (2026-12-08)
- `Level.exe` in `C:\Slipgate Build` is BIMA v3.4 (13/01/2025); `FPSC-Game.exe` in the install is v3.5.
- Of 40 overlay files only `_virtual.dat` (the engine program) and the stub differ. All 39 plugin DLLs, including `DBProBasic3DDebug.dll`, are identical.

### A headless build needs administrator rights (2026-12-08)
- `FPSC-Game.exe` has a requireAdministrator manifest, and about 1183 files in `entitybank` are readable only by admins.
- Under RunAsInvoker the build fails with Runtime Error 8204. See 06.

## Runtime

### `setup.ini` must have CRLF line endings (2026-12-09)
- With LF endings the game crashes at startup with `Runtime Error 118 ... at line 45375`.
- Git Bash `sed -i` silently converts files to LF. Edit engine files only in a way that keeps `\r\n`.

### Slipgate writes its state into `setup.ini` (2026-12-09)
- The title page writes `Loading`/`LevelJump`, `setup_glow` writes `LevelHasStarted`, volume and gamma, and quitting through the menu writes `Closed=1`.
- The game also writes its own entity `.bin` caches into `Files\entitybank`. Both are normal.

### F9 in Slipgate is a quicksave that collides with the menu quit (2026-12-08)
- `setuplevel.fpi`: F9 (scancode 67) goes to state 7, which ends in quitgame. That is why the game "crashed" on F9.
- BlackHelm's debug keys moved to F7/F8. The quit in the install's `setuplevel.fpi` is fixed (a separate state 30).

### The game renders on the integrated AMD, not on the RTX (2026-12-08)
- Windows makes AMD Radeon 610M adapter 0, and the game (including dgVoodoo with `Adapters = all`) takes adapter 0.
- The exe has no `NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance` exports. See 07.

### dgVoodoo and the correct level data roughly double FPS at the start (2026-12-09)
- At the CloseContacts start: 40–43 FPS (dgVoodoo + the author's level) against 23–28 (plain D3D9 + our build). Both on the AMD.

## Map editor

### The editor builds a room's ceiling from the cell above (2026-12-08)
- The ceiling is a cell on layer l+1 with ground=2, tile 6, no walls, the same segment. What is drawn is its visroof part (offy −51).
- A map without these cells has no ceilings. See 05.

## Zone culling

### Window openings can be found from the engine BSP alone (2026-12-09)
- map.fpmb has no overlays, so windows are not in it. The engine universe has them.
- Some windows have a portal on the wall line.
- Other windows lie inside one BSP area: the area's box (area+0x00 min, +0x0c max) passes through the wall line.
- These two rules find 68 open wall edges in CloseContacts. With them, the fpmb room model splits no editor zone. See 03, v3.

### Door models with default.fpi stand in windows (2026-12-09)
- In CloseContacts, the Corridor 2 Door 1/1a models (default_suspend.fpi) are decoration placed in window openings.
- A door filter by name or model treats them as doors. Only doors that call portalblock should cut zones.

## Test copies

### The reference level needs the reference Files folder (2026-12-09)
- test/cc_base took the author's level1.zip (2025-03-27), but its Files folder came from our older CC_Base build:
  - 79 files were missing;
  - about 25 scripts and entity profiles differed.
- The exit switch in the lift room of the reference level is `Slipgate\wall furniture
ubilnik.fpe` with `switch3_once.fpi`. Neither file existed in the test copy, so the engine silently skipped the entity: no switch, no way out. F7 (culling off) did not bring it back.
- Fix: copy every missing or different file from `C:\Slipgate Build\Data\Level1\Files` (read only) into test/cc_base/Files. Old versions are in backup/cc_base_files_before_sync. Then add portalblock again to the 9 door scripts.
- Rule: when you use the author's levelN.zip, take the Files folder from the same build.

### Portals cull shown objects; hidden objects skip culling and still cost a world matrix each frame (2026-12-09)
- **Fact (CloseContacts, start position):**
  - The engine object list has 2577 objects (11 513 is the sum of sObject+4, which is not the mesh count: the mesh count is sObject+0, found 2026-12-10). Only 422 are shown; 2155 are hidden with `hide object` (sObject+0x488 = 0, written only by `Hide`/`Show`).
  - Every frame `DrawObject` (DBProBasic3DDebug+0x3F65) is called about 2270 times from the draw loops (+0x73D0, +0x75B9, +0x7AFB). About 2210 of those calls are hidden objects; about 60 are shown ones.
  - So the portal and frustum culling does work: of 422 shown objects only ~60 reach `DrawObject`, and only 204 draw calls are made per frame. Hidden objects, though, are not culled at all and all of them go through `DrawObject`.
- **Why it costs time:** `DrawObject` calls `CalcObjectWorld` (the full world-matrix rebuild with `D3DXMatrixRotation*`) **before** it checks the hide flag. That is ~0.8 ms per frame of matrices for objects that are never drawn.
- **Fix:** `skiphidden=1` in `BlackHelm.ini` (`src/BlackHelm/Render.inc`) returns at once for hidden objects. Start position 14.0 → 13.2 ms per frame, 66 → 70 FPS (two A/B pairs, profiler off).
  - This is safe because `Position`, `Rotate`, `Scale`, `Move`, `Turn*`, `Pitch*`, `Roll*`, `Point` and the world-matrix getters (`GetWorldMatrix`, `GetPositionData`) all call `CalcObjectWorld` themselves.
- **Not waste:** animation (`UpdateObjectAnimation`) already runs only for drawn objects: ~61 objects, 0.6 ms per frame, ~1 of them off-screen.
- **Still there:** the per-frame passes at +0x5961/+0x1E34 and +0x5A04 check dirty flags on all 11 513 meshes, ~1 ms per frame (cache misses). Skipping them needs knowledge of every writer of those flags.
- Details and numbers are in 09.

### The script writes 22 global constants into every effect every frame (2026-12-09)
- **Fact (CloseContacts):** 5430 `SetEffectConstantV` calls per frame, 1.2 ms. The game script loops over all loaded effects (ids 1001…) and sets the same 22 light, fog and flash vectors in each, whether or not they changed. Each call looks the parameter up by name twice.
- **Fix:** `effcache=1` (default) skips a call when the value for that effect and name is unchanged since the last call; a changed value takes the original path. ~5350 of 5430 calls are skipped; 12.86 → 12.22 ms per frame.

### Draw calls are expensive in the engine, not in the device (2026-12-09)
- At the start position, 204 draws per frame: 105 object meshes, 88 static level pieces, 11 sprites.
- All device calls together (~9700 state calls, half of them redundant, plus the draws) take ~1.7 ms. The engine's own work per draw (effect Begin/BeginPass/End, matrices, checks) is roughly 20 µs per draw.
- So frame time grows with the number of draws: 200 → 500 draws gives 13 → 25 ms. A redundant-state filter would save only ~0.3 ms; the lever is fewer draws or less engine work per draw. Options are in 09.

### Level geometry cannot be batched by material: almost every piece has its own lightmap (2026-12-09)
- **Fact (CloseContacts, heavy view at 1532, 659, −3219):** 441 draws, 316 of them static level geometry. Those 316 draws use 283 distinct (tex0, tex1, tex2, shaders) combinations, while the whole frame has only 37 distinct base textures. The difference is the lightmaps (~158 on the level).
- **Consequence:** merging static draws by material would save ~30 draws. Real batching first needs lightmap atlases (repack lightmaps, rewrite the second UV set of the static geometry at load).
- **Also:** rendering alone at that view costs 16–17.5 ms (55–59 FPS, `benchcam`). The player measured 22–27 ms there, so 6–10 ms of the dips is game logic near the player, not rendering. Details in 09.

### BIMA post-processing draws the level twice; the second pass is thrown away (2026-12-09)
- **Fact:** camera 0 renders the scene into a 1920×1080 image for post-processing. Camera 3 then renders into the back buffer: the level and objects again (~100 draws in a heavy view), the bloom chain, and finally a full-screen opaque composite without depth test, which overwrites everything camera 3 drew before it.
- **Fix:** `skippostuniverse=1` skips the static universe for camera 3 when it was already rendered into a back-buffer-sized target in the same frame. Heavy view 441 → 348 draws, 15.4 → 13.8 ms.
- **Also:** the engine's "animation" step visits every visible shown object (140–190 per frame), but almost all of them cost 2–5 µs; the real cost is 2–3 objects (the player's weapon, an animated character), ~0.85 ms.

## Measuring

### The sampling profiler itself slows the game by up to 2x (2026-12-09)
- With `profile=1` the main thread is suspended every 1 ms while its stack is walked. After the stack-scan attribution was added, this halved the frame rate (62 → 29 FPS); with the region cache it still costs ~5 ms per frame.
- Compare FPS only with `profile=0`. Use the profiler for shares, not for absolute times.

## Player thrown through the map (2026-12-23)
- Seen in a played session (`test\cc_lm2`, 19:02:52-53): from (931 460 -2778) to (693 396 -1232) within a second, then falling below the level. The user knew the bug from before BlackHelm's speedups.
- The player is an ODE sphere, object 0xFFFE (`var_29c3`), mass 500. The script sets its velocity every frame, X and Z clamped to 60; ODE moves it (time runs 3x, one step per frame).
- In the contact handler (`DBProODEDebug+0x6090`) contacts of object 0xFFFE get their own ERP of 1.1, and the world has no max correcting velocity. A deep overlap is therefore undone in one step, at any speed.
- Reproduced by writing the position of a type 2 body (50 of them, mass 1, probably the characters) into the player: speeds 870-2260, 33-61 units in one step.
- Which body did it in the played session is not known.
- First fix, ODE's own limit (contact max correcting velocity, world +0x44) = 100: stopped the throws, but the user could not jump at walls any more. Dropped.
- Now (`plrpush=12`): a step longer than 12 units sideways (18 up, 48 down) is cut after the solver, and in contacts between the player and a movable body the depth is taken as 5 at most. Walls and floors keep the engine's behaviour. A cut is logged as `player: moved ...`.

## Jumps next to a wall stop at once (2026-12-23)
- An old engine bug: with the engine's own physics about half of the jumps at a wall rose 0-16 units instead of ~46.
- The script compares the height after its volume cast with the wanted one and turns the speed around if it is lower by anything (v3.4: 0x686a5a and 0x6872e3, `y - wanted < 0 and speed > 5`). Next to a wall the cast lowers the player slightly.
- `jumpfix=1` writes -1.5 in place of 0 at both places at run time (found by pattern). At one wall, 8 jumps per series: 4 and 6 good with 0, 8 with -1.5; with the final DLL 15 of 16 (one press did nothing).

## Jump key held: the player bounces like a ball (`jumpfix`, 2026-12-24)
- User report: with the key held and a short jump (head against the ceiling) he jumps again on landing. The script asks whether the key is down (v3.5: var_2b24, from `KeyState`), not whether it was pressed.
- Now one press gives one jump: once a jump has started, the start condition stays closed until the key is let go. A press in the air that is still held on landing does start a jump.
- Same test before / after: key held 2.5 s under a low ceiling 9 jumps / 1; held 3.2 s in the open 4 / 1; three short presses 3 / 3; two jumps with a run 2 / 2.

## Jump and landing sounds seem late (2026-12-24)
- The game starts them in time: `leap.wav` in the frame of the jump, `land.wav` 17-35 ms before the floor contact; `PlaySound` takes 0.02-0.2 ms. The same with the engine's own gravity.
- The rest is outside the game. Wireless headphones: about 205 ms from `PlaySound` to the sound by the time stamps of Windows, the same in a small DirectSound program without the game (which hands the sound over in 31 ms); another output of the same PC: about 90 ms.
- `voices/player/land.wav` itself begins with 119 ms of near silence (`leap.wav`: 16 ms). In `test\cc_lm2` the first 110 ms are cut (original in `before_landwav`): the hit comes 219 ms after `PlaySound` instead of 328 on the same headphones. The FPS Creator install and `C:\Slipgate Build` still have the original.

## Player stuck in the airlock doorway, CC_LM2 (2026-12-23, open)
- Reported by the user at (1645 621 -3504), in the plane of `Airlock_doors` (1650 600 -3501, `airlock_door_remote.fpi`, opened with E at the switch at 1995 652 -3646). Cause not found yet.
- The closed door is a body of its own (ODE id 10286 in these runs, type 2, 4 units thick); it is gone while the door is open, and it was not there when the user stood in the doorway.
- Closed door: a player put inside it is pushed out in every variant. Open door, no enemies: 47 of 48 walks from that very point go through (24 with all changes, 24 with the engine alone); the one miss was a half-second delay.
- With the enemies that come through the doorway (type 1 bodies) the way is blocked with the changes and without them alike.
- `plrstuck=1` logs the cause for the next play test.

## Jumps lost at random, or started in the air (2026-12-23)
- User report: jumps sometimes do nothing, sometimes throw the player up. All of it is in the engine script; `jumpfix` now covers three faults. Addresses below: v3.4 listing; the test exe has the same code shifted, so the DLL finds it by pattern.
- Head bump limit 0 instead of a real distance (section above).
- 0x686977: in the frame a jump starts, the first of two ground tests asks "speed < 0 and floor below" with the speed from before the jump (0 give or take a trifle), clears "jumping" (var_20b3), and 0x68d7fa then cuts the speed from 84 to 10. Now it reads the present speed.
- 0x684303: the start condition is "speed > about -0.1" and no floor is asked for. Walking makes the speed -1..-3, so short presses were lost; at the top of a jump the speed passes 0, so a jump can start in the air. Now: within 4 units of the height of the last floor contact, at most 0.5 s ago.
- Test (60 ms presses while walking in the hall): engine alone 16 presses, 6 without a jump, 4 cut at once; with the fix 44 of 44 good.
- Not a fault: at the start spot no jump works until the player has walked away (var_255d = 128 there, set by the level or the engine).
- The rise to 123 units at (1636 -3478): see the next section.
- The throw test ends with the player pushed under the floor by a heavy object put inside him; it did so before `jumpfix` got its last two parts as well.

## Jumps: frame rate, standing still, the ledge over the airlock (2026-12-24)
- User report: jumps depend on the frame rate. Same jump from flat floor (1650 -3400) with a frame limiter (`testslow=1`): 84-93 units and 1.4 s in the air at 35 FPS and more; slower than 30 FPS the physics clamps its step to 1/30 s, so the jump keeps its height but goes in slow motion (1.6 s at 25 FPS). The engine alone does the same.
- What the user met was a fault of the version of 12-23: a player standing still has no contacts, so after 0.5 s he did not count as standing and could not jump at all (0 of 18). Fixed: also standing when the height has not changed by 0.3 for 0.45 s of physics time (18 of 18). The tests of 12-23 only jumped while walking.
- The wall over the airlock door has a narrow ledge (touch at y 686, z -3490). Pressed against its edge in a jump, the physics turns forward speed into speed up (14 -> 33 -> 52), and the version of 12-23 also took the edge (normal.y 0.66-0.71) for a floor and allowed a second jump: 146 units. Now a floor needs normal.y > 0.8, and in the air the physics may not add more speed up than a plain jump has at that height. Highest at the ledge since: 105.

## Camera motion as in Half-Life 1 (`camfx`, 2026-12-24)
- Before: `plrcamera.fpi` played tables of `$CAZ` angles by a timer while W, A, S or D was down, the same for every direction, and the engine's Z angle is a roll only for a player looking along the world's Z axis (at yaw 90 it nods).
- `camfx=1` (`Camera.inc`): the speed is taken from the player's body; the view is turned and moved right before `Sync` and put back right after it, so the script never sees it. The weapon is drawn with the view matrix of the unmoved camera.
- FPI `camfx=1` / `camfx=0` (`tools/patch_camfx.py`, ID 1904) switches it from a script, smoothly (0.1 s). Checked in the test game: on by `:state=0:camfx=1` with `camfx=0` in the ini, off and on again by keys during play (`scancodekeypressed=`; `scancode=` was true in every frame for both keys). An engine without the patch ignores the word. A `:state=0:` line must stand before the line that sets another state, otherwise it never runs.
- Checked: roll to the correct side at yaw 90 and 222, the weapon stays in place, the pistol's hit mark is at the crosshair; 826 frames with an offset, the camera put back exactly in all; 14-19 us per frame.
- Not checked: cut scenes, water, ladders, lifts, slow motion, a real play.
- In `test\cc_lm2` the script keeps only the kick of a shot and the wider view when running; the old one is in `before_2026-12-24`.

## Inertia, gravity and air control as in Half-Life 1 (`plrinertia`, `plrgravity`, `plrjump`, 2026-12-24)
- Place: v3.5 0x6880c4, `mov eax, [speed x]` right before the volume cast, becomes a call of the DLL (found by pattern in the first physics step, only when an option is on). The other script variables are read by their v3.5 offsets from that address; six of them are checked against the code first.
- Units: the script's speeds are a third of units per second (walking = 50); the physics step gets 3x the time. The physics keeps the speed it is given on an open floor exactly, floor friction does nothing.
- Measured: full speed after ~0.25 s, a stop takes ~0.5 s and 28-32 units at 33, 60 and ~100 FPS.
- Walls: the part of the speed into a wall is taken away as far as the physics took it (contacts with normal.y below 0.5), the rest slides along.
- `plrgravity=2.2`: jump 76-90 units, 0.90-0.94 s (engine: 81-91, 1.3-1.4 s), 135-141 units far instead of 188-199, the same at 33, 60 and ~100 FPS; the last 28 running jumps all good. `plrjump=0.6`: 55 units. Extra gravity stops at a falling speed of 200 so that one step stays shorter than the player. Fall damage goes by height (script 0x688c04), so it does not change.
- As in Half-Life, a key against the flight brakes hard, a key along it adds at most `plrair`.
- Stairs (700..790, -3835): up and down with and without inertia. Not tested: water, ladders, lifts, slow motion, a real play.
- Found on the way: the player sticks at floor seams, with and without inertia. See the next section.

## The player stands still at a floor seam (`seamfix`, 2026-12-24)
- Seen: starts from z = -3200, -3300, -3303 with the key held, the player moves 6 units and stays there, touching nothing.
- The script tests the way with `GetStaticVolumeCast` (Basic3D +0xF2CA, a swept ellipsoid 10 x 30 x 10, last argument 1) from the last good place to body + speed / 4. The ellipsoid of a standing player touches the floor exactly (centre 632.5, floor 602.5).
- Cause: rounding. In a probe inside the loaded level (2560 casts per height at two seams, 8 directions): centre at 632.500, .501, .51, .6: none stopped; at 632.499: 928 returned the start (36%). The way down does not matter. With 0.25 as the last argument it never happens.
- The next cast starts from the same place, so it repeats. When body and start are 6 units apart, the script sees more than 8 units of correction = a wall: it pushes the player back and cuts the run-up to 5. In a jump the same return looks like a head bump.
- `seamfix=1`: a cast that did not move at all is made again 0.1 (then 0.6) higher and without the way down; if it gets on, that way is used and the player is put 0.002 up, out of the bad height. A wall stops the second cast too.
- Results: probe 2784 of 2784 freed. In the game, same 18 starts: 14 stuck without the fix, 0 with it. Jumps started at seams: 5 of 5 good. End points at walls (8 places) the same with and without. Stairs up and down work.
- Not shown: that the airlock door case was this fault. Doors stand on the same grid lines, so it is likely.
- Do not call the cast with random points all over the level: the game stopped answering in such a probe (perhaps a start inside a wall).
