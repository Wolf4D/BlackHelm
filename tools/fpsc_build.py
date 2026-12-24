"""
fpsc_build.py — headless standalone build for FPS Creator / BIMA.

Does what the editor's "Build Game" dialog does, without FPSCreator.exe:
  1. backs up install-root build.ini / buildsetup.ini / buildfiles.ini / setup.ini
     and Files\\levelbank (the build overwrites them);
  2. writes buildsetup.ini (template = current buildsetup.ini, or --template)
     with the requested level list, and build.ini with output path + exe name;
  3. emulates the editor side of the IPC (named file maps FPSBUILDGAME,
     FPSEXCHANGE, FPSTESTGAMEDIALOG: map + MUTEX_<n> + EVENT_<n>, 8-byte header)
     so `FPSC-Game.exe -b` does not hang at the "ready with build game engine"
     handshake (it loops while FPSBUILDGAME dword 44 == 1);
  4. runs FPSC-Game.exe -b in the install root and waits until every
     FPSC-Game.exe has exited (the engine relaunches itself with -bl<N> per level);
  5. restores the backed-up files and reports the result.

Usage (forward slashes are fine):
  python fpsc_build.py --name DoorTest --out C:/BlackHelm/builds \
      --level mapbank/BlackHelm/doortest.fpm [--level mapbank/x.fpm ...] \
      [--fpi languagebank/english/gamebank/mygame/loadingpage1.fpi] \
      [--set GAMEPROFILE.title=...] [--set GAMERUN.producelogfiles=1] \
      [--install "C:/Program Files (x86)/The Game Creators/FPS Creator"] \
      [--timeout 1800] [--keep-files]

Result: <out>/<name>/<name>.exe + Files/ + setup.ini.
"""
import argparse, ctypes, ctypes.wintypes as wt, datetime, os, re, shutil, subprocess, sys, threading, time

DEFAULT_INSTALL = r"C:\Program Files (x86)\The Game Creators\FPS Creator"
BACKUP_ROOT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build_backup")   # <repo>\build_backup
HDR = 8                      # sizeof(tInterData) — data offsets start after it
MAPSIZE = 1024 * 64          # big enough for every client (FPSEXCHANGE uses ~1.5K)
MAPS = ["FPSBUILDGAME", "FPSEXCHANGE", "FPSTESTGAMEDIALOG"]

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.CreateFileMappingW.restype = wt.HANDLE
k32.CreateFileMappingW.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD, wt.DWORD, wt.DWORD, wt.LPCWSTR]
k32.MapViewOfFile.restype = ctypes.c_void_p
k32.MapViewOfFile.argtypes = [wt.HANDLE, wt.DWORD, wt.DWORD, wt.DWORD, ctypes.c_size_t]
k32.CreateMutexW.restype = wt.HANDLE
k32.CreateMutexW.argtypes = [ctypes.c_void_p, wt.BOOL, wt.LPCWSTR]
k32.CreateEventW.restype = wt.HANDLE
k32.CreateEventW.argtypes = [ctypes.c_void_p, wt.BOOL, wt.BOOL, wt.LPCWSTR]
k32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
k32.SetEvent.argtypes = [wt.HANDLE]
k32.ReleaseMutex.argtypes = [wt.HANDLE]
INVALID = wt.HANDLE(-1).value


class Ipc:
    def __init__(self, name):
        self.name = name
        self.hmap = k32.CreateFileMappingW(INVALID, None, 0x04, 0, MAPSIZE + HDR, name)
        if not self.hmap:
            raise OSError(f"CreateFileMapping {name}: {ctypes.get_last_error()}")
        self.view = k32.MapViewOfFile(self.hmap, 0xF001F, 0, 0, 0)
        self.mutex = k32.CreateMutexW(None, False, "MUTEX_" + name)
        # manual reset, initially signalled = "interface idle"; the game
        # ResetEvent()s it and waits (5 s timeout) — we answer with SetEvent.
        self.event = k32.CreateEventW(None, True, True, "EVENT_" + name)

    def dword(self, off):
        return ctypes.c_uint32.from_address(self.view + HDR + off).value

    def set_dword(self, off, v):
        k32.WaitForSingleObject(self.mutex, 1000)
        ctypes.c_uint32.from_address(self.view + HDR + off).value = v
        k32.ReleaseMutex(self.mutex)

    def string(self, off):
        return ctypes.string_at(self.view + HDR + off, 255).split(b"\0")[0].decode("cp1251", "replace")

    def waiting(self):
        return k32.WaitForSingleObject(self.event, 0) != 0   # not signalled -> game waits

    def release(self):
        k32.SetEvent(self.event)


class Host(threading.Thread):
    """Plays the editor side. Logs every distinct status string the game posts."""
    def __init__(self, log):
        super().__init__(daemon=True)
        self.ipc = {n: Ipc(n) for n in MAPS}
        self.log = log
        self.stop = False
        self.finished = False     # FPSBUILDGAME dword 24 = 1 posted at the very end
        self.last = {}

    def run(self):
        while not self.stop:
            for n, c in self.ipc.items():
                if not c.waiting():
                    continue
                s = c.string(1000)
                if s and self.last.get(n) != s:
                    self.last[n] = s
                    self.log(f"[{n}] {s}")
                if n == "FPSBUILDGAME":
                    if c.dword(44) == 1:
                        c.set_dword(44, 0)          # "dialog ready" handshake
                    if c.dword(24) == 1:
                        self.finished = True
                if n == "FPSTESTGAMEDIALOG" and c.dword(12) == 1:
                    c.set_dword(12, 0)
                if n == "FPSEXCHANGE" and c.dword(924) == 1:
                    self.log("[FPSEXCHANGE] game asks to relaunch map editor -> ignored")
                    c.set_dword(924, 0)
                c.release()
            time.sleep(0.01)


def fpsc_game_running():
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq FPSC-Game.exe", "/NH"],
                         capture_output=True, text=True).stdout
    return "FPSC-Game.exe" in out


def make_buildsetup(template, levels, fpis, sets):
    text = open(template, encoding="cp1251", errors="replace").read().rstrip()
    lines = [l for l in text.splitlines()]
    # drop old level lines from GAMEPROFILE
    lines = [l for l in lines if not re.match(r"\s*(levelmax|levelfpm\d+|levelfpi\d+)\s*=", l, re.I)]
    # cut trailing empties
    while lines and not lines[-1].strip():
        lines.pop()
    out, sec = [], None
    for l in lines:
        m = re.match(r"\s*\[(\w+)\]", l)
        if m:
            sec = m.group(1).upper()
        else:
            k = l.split("=", 1)[0].strip().lower()
            key = f"{sec}.{k}"
            if key in sets:
                l = f"{l.split('=', 1)[0]}= {sets.pop(key)}"
        out.append(l)
    for key, v in list(sets.items()):    # new keys -> append to their section
        s, k = key.split(".", 1)
        idx = next((i for i, l in enumerate(out) if l.strip().upper() == f"[{s}]"), None)
        if idx is None:
            out += ["", f"[{s}]", f"{k}={v}"]
        else:
            j = idx + 1
            while j < len(out) and out[j].strip() and not out[j].strip().startswith("["):
                j += 1
            out.insert(j, f"{k}={v}")
    out.append(f"levelmax={len(levels)}")
    for i, lv in enumerate(levels, 1):
        out.append(f"levelfpm{i}      = {lv}")
        out.append(f"levelfpi{i}      = {fpis[min(i - 1, len(fpis) - 1)]}")
    return "\r\n".join(out) + "\r\n"


def relaunch_elevated(a):
    """ShellExecuteEx(runas) this script with the same args + --log, wait, echo the log."""
    os.makedirs(BACKUP_ROOT, exist_ok=True)
    logp = os.path.join(BACKUP_ROOT, f"elevated_{os.getpid()}.log")   # same path for both tokens
    args = [x for x in sys.argv[1:] if x != "--elevate"] + ["--log", logp]
    params = subprocess.list2cmdline([os.path.abspath(__file__)] + args)

    class SEI(ctypes.Structure):
        _fields_ = [("cbSize", wt.DWORD), ("fMask", ctypes.c_ulong), ("hwnd", wt.HWND),
                    ("lpVerb", wt.LPCWSTR), ("lpFile", wt.LPCWSTR), ("lpParameters", wt.LPCWSTR),
                    ("lpDirectory", wt.LPCWSTR), ("nShow", ctypes.c_int), ("hInstApp", wt.HINSTANCE),
                    ("lpIDList", ctypes.c_void_p), ("lpClass", wt.LPCWSTR), ("hkeyClass", wt.HKEY),
                    ("dwHotKey", wt.DWORD), ("hIcon", wt.HANDLE), ("hProcess", wt.HANDLE)]
    sei = SEI(cbSize=ctypes.sizeof(SEI), fMask=0x40, lpVerb="runas", lpFile=sys.executable,
              lpParameters=params, lpDirectory=os.getcwd(), nShow=7)   # relative --out/--template mean the caller's folder
    if not ctypes.windll.shell32.ShellExecuteExW(ctypes.byref(sei)):
        print("UAC elevation refused or failed"); return 3
    print("elevated build started; waiting...", flush=True)
    pos = 0
    while True:
        done = k32.WaitForSingleObject(sei.hProcess, 1000) == 0
        if os.path.exists(logp):
            with open(logp, encoding="utf-8", errors="replace") as fh:
                fh.seek(pos); chunk = fh.read(); pos = fh.tell()
            if chunk:
                print(chunk, end="", flush=True)
        if done:
            break
    code = wt.DWORD()
    k32.GetExitCodeProcess(sei.hProcess, ctypes.byref(code))
    try:
        os.remove(logp)
    except OSError:
        pass
    return code.value


DGVOODOO_FILES = ("D3D9.dll", "dgVoodoo.conf")


def dgvoodoo_missing(folder):
    return [n for n in DGVOODOO_FILES if not os.path.isfile(os.path.join(folder, n))]


def put_dgvoodoo(folder, game_dir):
    for n in DGVOODOO_FILES:
        shutil.copy2(os.path.join(folder, n), os.path.join(game_dir, n))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", required=True, help="game/exe name without .exe")
    ap.add_argument("--out", required=True, help="output parent folder")
    ap.add_argument("--level", action="append", required=True, help="fpm relative to Files\\ (mapbank\\...)")
    ap.add_argument("--fpi", action="append", help="loading-page fpi per level (last one repeats)")
    ap.add_argument("--template", help="buildsetup.ini template (default: current install buildsetup.ini)")
    ap.add_argument("--set", action="append", default=[], help="SECTION.key=value override")
    ap.add_argument("--install", default=DEFAULT_INSTALL)
    ap.add_argument("--timeout", type=int, default=1800)
    ap.add_argument("--keep-files", action="store_true", help="do not restore install files afterwards")
    ap.add_argument("--elevate", action="store_true",
                    help="re-run this script as administrator via UAC (needed: the engine rewrites "
                         "entity .bin caches that earlier elevated builds made admin-only)")
    ap.add_argument("--no-leveladv", action="store_true", help="do not apply patch_leveladv.py to the built exe")
    ap.add_argument("--no-plrstate", action="store_true", help="do not apply patch_plrstate.py to the built exe")
    ap.add_argument("--no-camfx", action="store_true", help="do not apply patch_camfx.py to the built exe")
    ap.add_argument("--no-gpu-exports", action="store_true",
                    help="do not add NvOptimusEnablement/AmdPowerXpressRequestHighPerformance to the exe")
    ap.add_argument("--no-stack", action="store_true",
                    help="keep the engine's 10 MB of address space per thread stack (default: 2 MB, patch_stack.py)")
    ap.add_argument("--dgvoodoo", metavar="DIR",
                    help="put dgVoodoo (D3D9.dll + dgVoodoo.conf from DIR) beside the exe; off by default: no gain on "
                         "an RTX, about 20%% more FPS on an integrated AMD")
    ap.add_argument("--log", help=argparse.SUPPRESS)
    a = ap.parse_args()
    if a.elevate and not ctypes.windll.shell32.IsUserAnAdmin():
        sys.exit(relaunch_elevated(a))

    if a.dgvoodoo and dgvoodoo_missing(a.dgvoodoo):
        sys.exit(f"--dgvoodoo: not in {a.dgvoodoo}: {', '.join(dgvoodoo_missing(a.dgvoodoo))}")
    inst = os.path.abspath(a.install)
    files = os.path.join(inst, "Files")
    levels = [l.replace("/", "\\") for l in a.level]
    for lv in levels:
        if not os.path.isfile(os.path.join(files, lv)):
            sys.exit(f"level not found: {os.path.join(files, lv)}")
    fpis = [f.replace("/", "\\") for f in (a.fpi or [r"languagebank\english\gamebank\mygame\loadingpage1.fpi"])]
    sets = {}
    for s in a.set:
        k, v = s.split("=", 1)
        sec, key = k.split(".", 1)
        sets[f"{sec.upper()}.{key.lower()}"] = v
    if fpsc_game_running():
        sys.exit("FPSC-Game.exe is already running — close it first")
    if not ctypes.windll.shell32.IsUserAnAdmin():
        print("WARNING: not elevated — the engine may fail with 'Runtime Error 8204 File is not open' "
              "when it rewrites admin-owned entitybank .bin files; use --elevate")

    out_parent = os.path.abspath(a.out)
    os.makedirs(out_parent, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    bdir = os.path.join(BACKUP_ROOT, stamp)
    os.makedirs(bdir)
    logf = open(os.path.join(bdir, "build_log.txt"), "w", encoding="utf-8")
    t0 = time.time()

    extra = open(a.log, "w", encoding="utf-8") if a.log else None   # echoed by the non-elevated parent

    def log(msg):
        line = f"{time.time() - t0:7.1f}s {msg}"
        print(line, flush=True)
        for fh in (logf, extra):
            if fh:
                fh.write(line + "\n"); fh.flush()

    root_files = ["build.ini", "buildsetup.ini", "buildfiles.ini", "setup.ini"]
    for f in root_files:
        p = os.path.join(inst, f)
        if os.path.exists(p):
            shutil.copy2(p, bdir)
            if os.path.getsize(p) == 0:   # left empty by a failed run: back up the last non-empty copy instead
                for old in sorted(os.listdir(BACKUP_ROOT), reverse=True):
                    q = os.path.join(BACKUP_ROOT, old, f)
                    if old != stamp and os.path.isfile(q) and os.path.getsize(q) > 0:
                        shutil.copy2(q, bdir)
                        print(f"note: install {f} was empty - backup taken from {q}")
                        break
    # files the user cannot write (seen: buildfiles.ini without a user ACE after
    # an elevated build) are deleted so the engine can recreate them; backup exists
    for f in root_files:
        p = os.path.join(inst, f)
        if os.path.exists(p):
            try:
                open(p, "r+b").close()
            except PermissionError:
                os.remove(p)
                print(f"note: {f} not writable -> removed (backup kept)")
    lb = os.path.join(files, "levelbank")
    shutil.copytree(lb, os.path.join(bdir, "levelbank"))
    log(f"backup -> {bdir}")

    template = a.template or os.path.join(bdir, "buildsetup.ini")
    setup_text = make_buildsetup(template, levels, fpis, sets)   # before opening: a bad template must not empty the install file
    with open(os.path.join(inst, "buildsetup.ini"), "w", encoding="cp1251", newline="") as f:
        f.write(setup_text)
    with open(os.path.join(inst, "build.ini"), "w", encoding="cp1251", newline="") as f:
        f.write(f"[BUILD]\r\npath={out_parent}\\\r\nname={a.name}.exe\r\n\r\n")
    log(f"buildsetup.ini: {len(levels)} level(s); build.ini -> {out_parent}\\{a.name}.exe")

    bh_log_path = os.path.join(inst, "BlackHelm.log")
    bh_log_start = len(open(bh_log_path, encoding="cp1251", errors="replace").read().splitlines()) if os.path.isfile(bh_log_path) else 0
    host = Host(log)
    host.start()
    rc = 1
    try:
        env = dict(os.environ, __COMPAT_LAYER="RunAsInvoker")   # manifest asks for admin
        subprocess.Popen([os.path.join(inst, "FPSC-Game.exe"), "-b"], cwd=inst, env=env)
        log("FPSC-Game.exe -b started (RunAsInvoker)")
        time.sleep(3)
        while time.time() - t0 < a.timeout:
            if not fpsc_game_running():
                time.sleep(2)               # gap between -bl<N> relaunches
                if not fpsc_game_running():
                    break
            time.sleep(1)
        else:
            log("TIMEOUT — FPSC-Game.exe still running (left alive for inspection)")
        host.stop = True
        exe = os.path.join(out_parent, a.name, a.name + ".exe")
        ok = os.path.isfile(exe) and host.finished
        log(f"engine reported finish: {host.finished}; exe exists: {os.path.isfile(exe)}")
        if ok and not a.no_gpu_exports:
            # hybrid laptops: NvOptimusEnablement / AmdPowerXpressRequestHighPerformance make the game use the discrete GPU
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            import gpu_exports
            try:
                gpu_exports.patch(exe, exe)
                log("discrete-GPU exports added to the exe")
            except (SystemExit, Exception) as e:
                log(f"WARNING discrete-GPU exports not added: {e}")
        if ok and not a.no_leveladv:
            # one exe for all levels, restarted by a launcher: start level number = setup.ini leveladv (patch_leveladv.py)
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            try:
                import dbpro_exe, patch_leveladv
                ex = dbpro_exe.read_exe(exe); ent = dbpro_exe.get_entry(ex, '_virtual.dat'); vd = dbpro_exe.parse_virtual(ent[1])
                if patch_leveladv.patch(vd) is not None:
                    ent[1] = dbpro_exe.write_virtual(vd); dbpro_exe.write_exe(ex, exe)
                log("leveladv patch: start level number = setup.ini leveladv")
            except (SystemExit, Exception) as e:
                log(f"WARNING leveladv patch not applied: {e}")
        if ok and not a.no_plrstate:
            # FPI saveplrstate / loadplrstate + carried guns loaded with the level (patch_plrstate.py, needs portalblock)
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            try:
                import dbpro_exe, patch_plrstate
                ex = dbpro_exe.read_exe(exe); ent = dbpro_exe.get_entry(ex, '_virtual.dat'); vd = dbpro_exe.parse_virtual(ent[1])
                if patch_plrstate.patch(vd) is not None:
                    ent[1] = dbpro_exe.write_virtual(vd); dbpro_exe.write_exe(ex, exe)
                log("plrstate patch: FPI saveplrstate / loadplrstate")
            except (SystemExit, Exception) as e:
                log(f"WARNING plrstate patch not applied: {e}")
        if ok and not a.no_camfx:
            # FPI camfx=1 / camfx=0: camera motion on and off from a script (patch_camfx.py, needs portalblock)
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            try:
                import dbpro_exe, patch_camfx
                ex = dbpro_exe.read_exe(exe); ent = dbpro_exe.get_entry(ex, '_virtual.dat'); vd = dbpro_exe.parse_virtual(ent[1])
                if patch_camfx.patch(vd) is not None:
                    ent[1] = dbpro_exe.write_virtual(vd); dbpro_exe.write_exe(ex, exe)
                log("camfx patch: FPI camfx")
            except (SystemExit, Exception) as e:
                log(f"WARNING camfx patch not applied: {e}")
        if ok and not a.no_stack:
            # last change of the exe: 2 MB of address space per thread stack instead of 10 (patch_stack.py)
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            try:
                import patch_stack
                log("stack patch: %d -> %d KB of address space per thread" % patch_stack.patch_file(exe))
            except (SystemExit, Exception) as e:
                log(f"WARNING stack patch not applied: {e}")
        # patched engine (portalblock / BlackHelm) in the install: the built exe loads BlackHelm.dll - put it beside
        bh_dll = os.path.join(inst, "BlackHelm.dll")
        if ok and os.path.isfile(bh_dll):
            gdir = os.path.join(out_parent, a.name)
            shutil.copy2(bh_dll, gdir)
            gini = os.path.join(gdir, "BlackHelm.ini")
            if not os.path.exists(gini):
                with open(gini, "w", encoding="ascii", newline="") as fh:
                    fh.write("[BlackHelm]\r\nlog=1\r\n")
            log("BlackHelm.dll (+ BlackHelm.ini) put beside the game exe")
        if ok and a.dgvoodoo:
            put_dgvoodoo(a.dgvoodoo, os.path.join(out_parent, a.name))
            log("dgVoodoo (D3D9.dll + dgVoodoo.conf) put beside the game exe")
        bh_log = os.path.join(inst, "BlackHelm.log")
        if os.path.isfile(bh_log):
            for line in open(bh_log, encoding="cp1251", errors="replace").read().splitlines()[bh_log_start:]:
                if "buildmips:" in line or "buildvweap:" in line:
                    log("  " + line[13:])
        rc = 0 if ok else 2
    finally:
        if not a.keep_files:
            for f in root_files:
                src, dst = os.path.join(bdir, f), os.path.join(inst, f)
                if not os.path.exists(src):
                    continue
                try:
                    if os.path.exists(dst) and open(src, "rb").read() == open(dst, "rb").read():
                        continue
                    if os.path.exists(dst):
                        os.remove(dst)
                    shutil.copy2(src, dst)
                except OSError as e:
                    log(f"WARNING restore {f}: {e} (copy is in {bdir})")
            shutil.rmtree(lb, ignore_errors=True)
            shutil.copytree(os.path.join(bdir, "levelbank"), lb)
            log("install files restored")
        logf.close()
        if extra:
            extra.close()
    sys.exit(rc)


if __name__ == "__main__":
    main()
