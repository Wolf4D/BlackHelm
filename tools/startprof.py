# startprof.py - sample where a 32-bit DBPro game's main thread is during startup, from outside.
# Launches the exe (RunAsInvoker), then every ~1 ms suspends the main thread, reads EIP and the top of its stack
# (Wow64GetThreadContext / ReadProcessMemory) and resumes it. Stops when the given module (default BlackHelm.dll)
# is loaded, or after --sec seconds. Reports a timeline (window, module loads) and where the samples fall:
# leaf module!nearest export, and the first stack word that points into a DBPro plugin (the command running).
# Usage: python -I startprof.py <exe> [--sec 12] [--until BlackHelm.dll] [--ms 1]
import ctypes, ctypes.wintypes as wt, os, sys, time, subprocess, argparse, collections, struct

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
u32 = ctypes.WinDLL("user32", use_last_error=True)

class WOW64_CONTEXT(ctypes.Structure):
    _fields_ = [("ContextFlags", wt.DWORD), ("Dr", wt.DWORD * 6), ("FloatSave", ctypes.c_byte * 112),
                ("SegGs", wt.DWORD), ("SegFs", wt.DWORD), ("SegEs", wt.DWORD), ("SegDs", wt.DWORD),
                ("Edi", wt.DWORD), ("Esi", wt.DWORD), ("Ebx", wt.DWORD), ("Edx", wt.DWORD), ("Ecx", wt.DWORD), ("Eax", wt.DWORD),
                ("Ebp", wt.DWORD), ("Eip", wt.DWORD), ("SegCs", wt.DWORD), ("EFlags", wt.DWORD), ("Esp", wt.DWORD), ("SegSs", wt.DWORD),
                ("ExtendedRegisters", ctypes.c_byte * 512)]
WOW64_CONTEXT_CONTROL = 0x00010001
class THREADENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD), ("th32OwnerProcessID", wt.DWORD),
                ("tpBasePri", ctypes.c_long), ("tpDeltaPri", ctypes.c_long), ("dwFlags", wt.DWORD)]
class MODULEINFO(ctypes.Structure):
    _fields_ = [("lpBaseOfDll", ctypes.c_void_p), ("SizeOfImage", wt.DWORD), ("EntryPoint", ctypes.c_void_p)]

k32.OpenThread.restype = wt.HANDLE
k32.OpenProcess.restype = wt.HANDLE
k32.CreateToolhelp32Snapshot.restype = wt.HANDLE

def main_thread(pid):
    snap = k32.CreateToolhelp32Snapshot(4, 0)
    te = THREADENTRY32(); te.dwSize = ctypes.sizeof(te); first = None
    ok = k32.Thread32First(snap, ctypes.byref(te))
    while ok:
        if te.th32OwnerProcessID == pid:
            first = te.th32ThreadID; break
        ok = k32.Thread32Next(snap, ctypes.byref(te))
    k32.CloseHandle(snap)
    return first

def modules(hp):
    arr = (ctypes.c_void_p * 1024)(); need = wt.DWORD()
    if not psapi.EnumProcessModulesEx(hp, arr, ctypes.sizeof(arr), ctypes.byref(need), 3):
        return []
    out = []
    for i in range(need.value // ctypes.sizeof(ctypes.c_void_p)):
        h = arr[i]; name = ctypes.create_unicode_buffer(520); mi = MODULEINFO()
        psapi.GetModuleFileNameExW(hp, ctypes.c_void_p(h), name, 520)
        psapi.GetModuleInformation(hp, ctypes.c_void_p(h), ctypes.byref(mi), ctypes.sizeof(mi))
        out.append((h or 0, mi.SizeOfImage, name.value))
    return out

_exports = {}
def nearest_export(path, rva):
    low = path.lower()
    if "\\windows\\system32\\" in low:   # a 32-bit process: its system DLLs are the SysWOW64 ones
        i = low.index("\\system32\\"); path = path[:i] + "\\SysWOW64\\" + path[i + 10:]
    if path not in _exports:
        lst = []
        try:
            import pefile
            pe = pefile.PE(path, fast_load=True)
            pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"]])
            for e in getattr(pe, "DIRECTORY_ENTRY_EXPORT", None).symbols if hasattr(pe, "DIRECTORY_ENTRY_EXPORT") else []:
                if e.name: lst.append((e.address, e.name.decode(errors="replace")))
        except Exception:
            pass
        lst.sort(); _exports[path] = lst
    lst = _exports[path]; best = None
    for a, n in lst:
        if a <= rva: best = (a, n)
        else: break
    return f"{best[1]}+0x{rva - best[0]:X}" if best and rva - best[0] < 0x20000 else f"+0x{rva:X}"

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("exe"); ap.add_argument("--sec", type=float, default=12)
    ap.add_argument("--until", default="BlackHelm.dll"); ap.add_argument("--ms", type=float, default=1.0)
    a = ap.parse_args()
    env = dict(os.environ, __COMPAT_LAYER="RunAsInvoker")
    exe0 = os.path.abspath(a.exe); _lp = os.path.join(os.path.dirname(exe0), "BlackHelm.log")
    LOG_LINES0 = len(open(_lp, encoding="cp1251", errors="replace").read().splitlines()) if os.path.isfile(_lp) else 0
    t0 = time.perf_counter()
    exe = os.path.abspath(a.exe); p = subprocess.Popen([exe], cwd=os.path.dirname(exe), env=env)
    hp = k32.OpenProcess(0x0410 | 0x0008 | 0x0010, False, p.pid)   # query + vm read
    tid = None
    while tid is None and time.perf_counter() - t0 < 5: tid = main_thread(p.pid)
    ht = k32.OpenThread(0x0002 | 0x0008 | 0x0010 | 0x0040, False, tid)  # suspend/resume, get context, query
    events = []; seen = set(); mods = []; win_seen = False
    samples = []   # (t, eip, stackwords)
    STRS = os.environ.get("SP_STRS") == "1"; strcache = {}; names = {}
    ctx = WOW64_CONTEXT(); buf = (ctypes.c_uint32 * 512)(); rd = ctypes.c_size_t()
    last_mod = 0; stop = False
    while not stop and time.perf_counter() - t0 < a.sec:
        t = time.perf_counter() - t0
        if t - last_mod > 0.02:
            last_mod = t; mods = modules(hp)
            for b, s, n in mods:
                bn = os.path.basename(n).lower()
                if bn not in seen:
                    seen.add(bn); events.append((t, "module " + os.path.basename(n)))
                    if bn == a.until.lower(): stop = True
            if not win_seen:
                found = []
                @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
                def cb(h, l):
                    pid = wt.DWORD(); u32.GetWindowThreadProcessId(h, ctypes.byref(pid))
                    if pid.value == p.pid and u32.IsWindowVisible(h): found.append(h)
                    return True
                u32.EnumWindows(cb, 0)
                if found: win_seen = True; events.append((t, "window visible"))
            if p.poll() is not None: events.append((t, "process exited")); break
        if k32.SuspendThread(ht) == 0xFFFFFFFF: break
        ctx.ContextFlags = WOW64_CONTEXT_CONTROL
        ok = k32.Wow64GetThreadContext(ht, ctypes.byref(ctx))
        eip, esp = ctx.Eip, ctx.Esp
        n = 0
        if ok and k32.ReadProcessMemory(hp, ctypes.c_void_p(esp), buf, 2048, ctypes.byref(rd)): n = rd.value // 4
        k32.ResumeThread(ht)
        if ok: samples.append((t, eip, list(buf[:n])))
        if ok and STRS:   # look for file names on the stack (pointers to strings ending in a sound/media extension)
            for w in set(buf[:min(n, 128)]):
                if w < 0x10000 or w in strcache: continue
                sb = ctypes.create_string_buffer(200); r2 = ctypes.c_size_t()
                s = b""
                if k32.ReadProcessMemory(hp, ctypes.c_void_p(w), sb, 200, ctypes.byref(r2)): s = sb.raw[:r2.value].split(b"\x00")[0]
                strcache[w] = None
                low = s.lower()
                if low.endswith((b".wav", b".ogg")) and all(32 <= c < 127 for c in s):
                    key = s.decode()
                    if key not in names: names[key] = t
        time.sleep(a.ms / 1000)
    tend = time.perf_counter() - t0
    # never kill the game during its startup: it rewrites setup.ini around the time BlackHelm.dll loads, and a
    # kill then truncates it (Runtime Error 118 on the next launch). Wait for the first frame in BlackHelm.log.
    logp = os.path.join(os.path.dirname(exe), "BlackHelm.log")
    n0 = LOG_LINES0
    deadline = time.perf_counter() + 120
    while p.poll() is None and time.perf_counter() < deadline:
        try:
            with open(logp, encoding="cp1251", errors="replace") as fh: lines = fh.read().splitlines()[n0:]
            if any("Present hooked" in l for l in lines): time.sleep(1); break
        except OSError: pass
        time.sleep(0.25)
    p.kill()
    # attribution
    mods = sorted(mods)
    def where(addr):
        for b, s, n in mods:
            if b <= addr < b + s: return n, addr - b
        return None, addr
    plugin = lambda n: n and os.path.basename(n).lower().startswith(("dbpro", "enhancements")) or (n and "dbpdata" in n.lower() and n.lower().endswith(".dll"))
    print(f"sampled {len(samples)} times over {tend:.2f} s (main thread {tid})")
    if STRS:
        print(f"sound file names seen on the stack: {len(names)}")
        for k, v in sorted(names.items(), key=lambda x: x[1]): print(f"  {v:6.2f} s  {k}")
    print("timeline:")
    for t, e in events:
        if not e.startswith("module ") or any(x in e.lower() for x in ("d3d9", "dgvoodoo", "d3d11", "dxgi", "dbpro", "enhancements", "blackhelm", "d3dx", "dsound", "dinput", "xinput", "opengl")):
            print(f"  {t:6.2f} s  {e}")
    # phases: bucket samples per 0.25 s by leaf module
    print("leaf module per 0.5 s:")
    buckets = collections.defaultdict(collections.Counter)
    for t, eip, st in samples:
        n, r = where(eip); buckets[int(t * 2)][os.path.basename(n) if n else "?"] += 1
    for b in sorted(buckets):
        c = buckets[b]; tot = sum(c.values())
        print(f"  {b/2:5.1f}-{b/2+0.5:4.1f}s  " + ", ".join(f"{m} {100*v//tot}%" for m, v in c.most_common(4)))
    lo = float(os.environ.get("SP_FROM", "0")); hi = float(os.environ.get("SP_TO", "1e9"))
    sel = [s for s in samples if lo <= s[0] <= hi]
    print(f"window {lo}-{hi} s: {len(sel)} samples")
    leaf = collections.Counter(); cmd = collections.Counter(); modc = collections.Counter()
    for t, eip, st in sel:
        n, r = where(eip)
        modc[os.path.basename(n) if n else "?"] += 1
        leaf[(os.path.basename(n) + "!" + nearest_export(n, r)) if n else f"?{eip:08X}"] += 1
        c = None
        for w in st:
            wn, wr = where(w)
            if plugin(wn): c = os.path.basename(wn) + "!" + nearest_export(wn, wr); break
        cmd[c or "(no plugin frame)"] += 1
    tot = max(1, len(sel))
    print("by leaf module:"); [print(f"  {100*v/tot:5.1f}%  {k}") for k, v in modc.most_common(12)]
    print("by leaf function:"); [print(f"  {100*v/tot:5.1f}%  {k}") for k, v in leaf.most_common(25)]
    print("by first plugin frame on the stack (approx. DBPro command):"); [print(f"  {100*v/tot:5.1f}%  {k}") for k, v in cmd.most_common(25)]
    chains = collections.Counter()
    for t, eip, st in sel:
        n, r = where(eip); ch = [(os.path.basename(n) + "!" + nearest_export(n, r)) if n else "?"]
        for w in st:
            wn, wr = where(w)
            if wn and not wn.lower().endswith(("ntdll.dll", "kernelbase.dll", "kernel32.dll")):
                s = os.path.basename(wn) + "!" + nearest_export(wn, wr)
                if s != ch[-1]: ch.append(s)
            if len(ch) >= 7: break
        chains[" <- ".join(ch)] += 1
    print("stack chains (leaf <- callers, heuristic):"); [print(f"  {100*v/tot:5.1f}%  {k}") for k, v in chains.most_common(15)]
    focus = os.environ.get("SP_FOCUS")   # comma list of module names: chain of frames in those modules only
    if focus:
        fm = [x.strip().lower() for x in focus.split(",")]; fc = collections.Counter()
        for t, eip, st in sel:
            ch = []
            for w in [eip] + st:
                wn, wr = where(w)
                if wn and os.path.basename(wn).lower() in fm:
                    s = os.path.basename(wn) + "!" + nearest_export(wn, wr)
                    if not ch or s != ch[-1]: ch.append(s)
                if len(ch) >= 6: break
            fc[" <- ".join(ch) or "(none)"] += 1
        print(f"frames in {focus}:"); [print(f"  {100*v/tot:5.1f}%  {k}") for k, v in fc.most_common(20)]

main()
