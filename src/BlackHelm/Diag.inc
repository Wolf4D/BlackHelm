static void RenderReport(double sec, LONG frames);
// Diag.inc - per-frame cost diagnostics (diag=1): how often the engine pumps Windows messages and which files it
// opens while the game runs. Every 5 s: "diag: PeekMessage N/s (M per frame) ... | files opened: name xN ...".

#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
static bool g_diag = false;
typedef BOOL (WINAPI* PPeek)(LPMSG, HWND, UINT, UINT, UINT);
typedef HANDLE (WINAPI* PCreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static PPeek g_peekOrig = 0;
static PCreateFileA g_cfCore = 0, g_cfFile = 0;
static volatile LONG g_peekN = 0, g_peekMsgs = 0, g_cfN = 0, g_peekSkipped = 0, g_ecHits = 0;
static LONG g_diagFrames0 = 0;
static CRITICAL_SECTION g_diagCs;
struct DFile { char name[96]; DWORD n; };
static DFile g_dFiles[32]; static int g_dFileN = 0;

static void DiagReport()
{
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (!last) { last = now; g_diagFrames0 = g_frameTotal; return; }
    if (now - last < 5000) return;
    double sec = (now - last) / 1000.0;
    LONG frames = g_frameTotal - g_diagFrames0;
    char line[1024]; int k = _snprintf(line, sizeof line, "diag: PeekMessage %.0f/s (%.1f per frame, %.1f messages/s, skipped %.0f/s), CreateFileA %.0f/s, exist checks from cache %.0f/s | files:",
        g_peekN / sec, frames ? (double)g_peekN / frames : 0.0, g_peekMsgs / sec, g_peekSkipped / sec, g_cfN / sec, g_ecHits / sec);
    g_peekSkipped = 0; g_ecHits = 0;
    EnterCriticalSection(&g_diagCs);
    for (int i = 0; i < g_dFileN && k < (int)sizeof line - 120; i++)
        k += _snprintf(line + k, sizeof line - k, " %s x%u;", g_dFiles[i].name, g_dFiles[i].n);
    g_dFileN = 0;
    LeaveCriticalSection(&g_diagCs);
    Log("%s", line);
    RenderReport(sec, frames);
    DiagDrawReport(frames);
    // engine object list (DBProBasic3DDebug: count [+0xBBBFC], ids [+0xBBBF8], objects by id [+0xBBC00]; obj+4 = mesh count)
    if (g_base)
    {
        int n = *(int*)(g_base + 0xBBBFC);
        int* ids = *(int**)(g_base + 0xBBBF8);
        BYTE** objs = *(BYTE***)(g_base + 0xBBC00);
        long meshes = 0, maxId = 0, flagged = 0;
        if (n > 0 && n < 1000000 && ids && objs)
            for (int i = 0; i < n; i++)
            {
                int id = ids[i]; if (id > maxId) maxId = id;
                BYTE* o = objs[id];
                if (!o) continue;
                meshes += *(int*)o;
                if (*(BYTE*)(o + 0x49A) == 1) flagged++;
            }
        long vis = 0, uvis = 0, both = 0, once = 0, lVis = 0, lBoth = 0, lMesh = 0;
        if (n > 0 && n < 1000000 && ids && objs)
            for (int i = 0; i < n; i++)
            {
                BYTE* o = objs[ids[i]]; if (!o) continue;
                bool v = o[0x488] != 0, u = o[0x489] != 0;
                vis += v; uvis += u; both += v && u; once += o[0x139] != 0;
            }
        BYTE* mgr = g_base + 0xBBF00;
        int ln = *(int*)(mgr + 0x3C); BYTE** lst = *(BYTE***)(mgr + 0x48);
        if (ln > 0 && ln < 1000000 && lst)
            for (int i = 0; i < ln; i++)
            {
                BYTE* o = lst[i]; if (!o) continue;
                lVis += o[0x488] != 0; if (o[0x488] && o[0x489]) { lBoth++; lMesh += *(int*)o; }
            }
        Log("diag: engine object list %d objects, %ld meshes | +0x488 set %ld, +0x489 set %ld, both %ld, +0x139 set %ld | manager list %d objects, both flags %ld (%ld meshes)",
            n, meshes, vis, uvis, both, once, ln, lBoth, lMesh);
    }
    g_peekN = g_peekMsgs = g_cfN = 0; g_diagFrames0 = g_frameTotal; last = now;
}

// The engine pumps messages ~2000 times per frame (dbprocore+0x10B0, called from many commands) while only ~50
// messages per second arrive; every pump is a PeekMessage syscall (~13% of the frame). peekthrottle (us, default
// 1000): after PeekMessage found the queue empty, further pumps within that time answer "no message" without the
// syscall. Input waits at most that long. 0 = off.
// message statistics (always on, cheap): every 5 s "input: ..." - real PeekMessage calls, their time, messages by id
static LONG g_scpCalls, g_scpSkips; static LONG g_exN; static LONGLONG g_exT; static LONG g_ehHits;
static LONG g_msgPeeks; static LONGLONG g_msgPeekT, g_msgLast;
static UINT g_msgId[24]; static LONG g_msgN[24]; static LONG g_msgOther;
static void MsgCount(UINT id)
{
    for (int i = 0; i < 24; i++) { if (g_msgId[i] == id && g_msgN[i]) { g_msgN[i]++; return; } if (!g_msgN[i]) { g_msgId[i] = id; g_msgN[i] = 1; return; } }
    g_msgOther++;
}
static void MsgReport(LONGLONG now)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    if (!g_msgLast) { g_msgLast = now; return; }
    if (now - g_msgLast < f.QuadPart * 5) return;
    double sec = (double)(now - g_msgLast) / f.QuadPart;
    char line[900]; int k = _snprintf(line, sizeof line, "input: real PeekMessage %.0f/s, %.2f ms/s inside, SetCursorPos %.0f/s (skipped same point %.0f/s) | messages/s:", g_msgPeeks / sec, g_msgPeekT * 1000.0 / f.QuadPart / sec, g_scpCalls / sec, g_scpSkips / sec);
    g_scpCalls = g_scpSkips = 0;
    k += _snprintf(line + k, sizeof line - k, " | file exist checks %.0f/s (from memory %.0f/s), %.2f ms/s", g_exN / sec, g_ehHits / sec, g_exT * 1000.0 / f.QuadPart / sec); g_exN = 0; g_exT = 0; g_ehHits = 0;
    for (int i = 0; i < 24 && g_msgN[i]; i++) k += _snprintf(line + k, sizeof line - k, " 0x%X %.0f;", g_msgId[i], g_msgN[i] / sec);
    if (g_msgOther) k += _snprintf(line + k, sizeof line - k, " other %.0f", g_msgOther / sec);
    Log("%s", line);
    memset(g_msgN, 0, sizeof g_msgN); g_msgOther = 0; g_msgPeeks = 0; g_msgPeekT = 0; g_msgLast = now;
}
// samecursor (ini, default 1): the game recentres the cursor with PositionMouse (SetCursorPos) every frame, even when
// it is already there; each call makes Windows post a mouse move, and the next PeekMessage that sees it costs
// ~0.5 ms here (hit test and window messages). Skip SetCursorPos when the cursor is already at that point.
typedef BOOL (WINAPI *PSetCursorPos)(int, int);
static PSetCursorPos g_scpOrig = 0; static int g_sameCursor = 1;
static BOOL WINAPI SameCursorPos(int x, int y)
{
    g_scpCalls++;
    POINT p;
    if (g_sameCursor && g_optOn && GetCursorPos(&p) && p.x == x && p.y == y) { g_scpSkips++; return TRUE; }
    return g_scpOrig(x, y);
}
static int g_peekThrottleUs = 1000;
static LONGLONG g_peekEmptyAt = 0, g_peekGap = 0, g_peekGap16 = 0; static LONG g_peekEmptyFrame = -1; static int g_peekFrame = 1;
static BOOL WINAPI DiagPeek(LPMSG m, HWND h, UINT a, UINT b, UINT r)
{
    if (g_peekGap && g_optOn && !h && !a && !b && GetCurrentThreadId() == g_mainTid)
    {
        LARGE_INTEGER t; QueryPerformanceCounter(&t);
        if (g_peekEmptyAt && t.QuadPart - g_peekEmptyAt < g_peekGap) { InterlockedIncrement(&g_peekSkipped); return FALSE; }
        // peekframe: after the queue was found empty, do not look again until the next frame (or 16 ms). Mouse moves
        // are merged by Windows until read, so they are read once per frame instead of 2-3 times; each read costs
        // ~0.7 ms of kernel time on this machine.
        if (g_peekFrame && g_peekEmptyAt && g_peekEmptyFrame == g_frameTotal && t.QuadPart - g_peekEmptyAt < g_peekGap16) { InterlockedIncrement(&g_peekSkipped); return FALSE; }
    }
    LARGE_INTEGER p0; QueryPerformanceCounter(&p0);
    BOOL ok = g_peekOrig(m, h, a, b, r);
    LARGE_INTEGER p1; QueryPerformanceCounter(&p1); g_msgPeekT += p1.QuadPart - p0.QuadPart; g_msgPeeks++;
    InterlockedIncrement(&g_peekN);
    if (ok) { InterlockedIncrement(&g_peekMsgs); MsgCount(m->message); }
    MsgReport(p1.QuadPart);
    if (g_peekGap)
    {
        if (ok) g_peekEmptyAt = 0;
        else { LARGE_INTEGER t; QueryPerformanceCounter(&t); g_peekEmptyAt = t.QuadPart; g_peekEmptyFrame = g_frameTotal; }
    }
    if (g_diag && GetCurrentThreadId() == g_mainTid) DiagReport();
    return ok;
}

static void DiagNoteFile(LPCSTR name)
{
    InterlockedIncrement(&g_cfN);
    if (!name) return;
    const char* b = name;
    for (const char* s = name; *s; s++) if (*s == '\\' || *s == '/') b = s + 1;
    EnterCriticalSection(&g_diagCs);
    int i = 0;
    for (; i < g_dFileN; i++) if (!_stricmp(g_dFiles[i].name, b)) break;
    if (i < g_dFileN) g_dFiles[i].n++;
    else if (g_dFileN < 32) { _snprintf(g_dFiles[g_dFileN].name, sizeof g_dFiles[0].name, "%s", b); g_dFiles[g_dFileN].n = 1; g_dFileN++; }
    LeaveCriticalSection(&g_diagCs);
}
// File-existence checks: dbprocore DoesFileExist (+0x20F0) and DBProFileDebug DB_FileExist (+0x13C0) open the file
// with CreateFileA and close it at once. The game asks every frame for the same files (post-depthoffield.fx, which
// does not exist, and water\Bubble.png). existcache (ms, default 0 = off): the answer for a path is reused for that long.
// "Exists" is answered with a fake handle that the CloseHandle hooks of the same two modules swallow.
static int g_existCacheMs = 0;   // off by default: a stale answer broke the game (Runtime Error 8204 File is not open)
static HANDLE const kFakeExist = (HANDLE)0x0B1AC4E0;
struct ECache { char path[MAX_PATH]; DWORD at; bool exists; };
static ECache g_ec[64]; static int g_ecNext = 0;
typedef BOOL (WINAPI* PCloseHandle)(HANDLE);
static PCloseHandle g_chCore = 0, g_chFile = 0;
static DWORD g_existRetCore = 0, g_existRetFile = 0;   // return addresses right after those CreateFileA calls

// existfast (ini, default 1): answer the same question without opening the file - GetFileAttributesA is one
// attribute query (no open/close, no antivirus scan on open) and always fresh, so a file created a moment ago is
// seen at once (unlike the cache). A directory or a missing path gives "no", as CreateFileA would.
static int g_existFast = 1;
static HANDLE ExistFast(LPCSTR n)
{
    DWORD at = GetFileAttributesA(n);
    if (at == INVALID_FILE_ATTRIBUTES) return INVALID_HANDLE_VALUE;           // last error already set
    if (at & FILE_ATTRIBUTE_DIRECTORY) { SetLastError(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE; }
    return kFakeExist;
}
static HANDLE ExistCheckCached(PCreateFileA, LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
// existhot (ini, default 100): a path asked that many times in a row with the same answer is answered from
// memory from then on (the game asks for the same two files every frame; they never change while it runs).
// A file the script has just created and checks once never gets there, unlike the old time-based cache.
static int g_existHot = 100;
struct EHot { char path[MAX_PATH]; int n; bool exists; bool fixed; };
static EHot g_eh[32]; static int g_ehNext;
static HANDLE ExistHot(PCreateFileA orig, LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    int slot = -1;
    for (int i = 0; i < 32; i++) if (g_eh[i].path[0] && !_stricmp(g_eh[i].path, n)) { slot = i; break; }
    if (slot >= 0 && g_eh[slot].fixed)
    {
        g_ehHits++;
        if (g_eh[slot].exists) return kFakeExist;
        SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE;
    }
    HANDLE r = g_existFast ? ExistFast(n) : orig(n, a, s, sa, c, f, t);
    DWORD e = GetLastError();
    bool ex = r != INVALID_HANDLE_VALUE;
    if (!ex && e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) { SetLastError(e); return r; }   // odd errors: never cache
    if (r != kFakeExist && ex) { CloseHandle(r); r = kFakeExist; }   // a real handle from orig: answer with the fake one (closed by the hooks)
    if (slot < 0 && strlen(n) < MAX_PATH) { slot = g_ehNext; g_ehNext = (g_ehNext + 1) & 31; strcpy(g_eh[slot].path, n); g_eh[slot].n = 0; g_eh[slot].fixed = false; g_eh[slot].exists = ex; }
    if (slot >= 0)
    {
        if (g_eh[slot].exists != ex) { g_eh[slot].exists = ex; g_eh[slot].n = 0; }
        else if (++g_eh[slot].n >= g_existHot) { g_eh[slot].fixed = true; Log("files: %s is always %s - answered from memory from now on", n, ex ? "present" : "missing"); }
    }
    SetLastError(e);
    return r;
}
static HANDLE ExistCheck(PCreateFileA orig, LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    LARGE_INTEGER q0, q1; QueryPerformanceCounter(&q0);
    HANDLE r;
    if (!g_optOn) r = orig(n, a, s, sa, c, f, t);
    else if (g_existCacheMs <= 0 && g_existHot > 0) r = ExistHot(orig, n, a, s, sa, c, f, t);
    else if (g_existCacheMs <= 0) r = g_existFast ? ExistFast(n) : orig(n, a, s, sa, c, f, t);
    else r = ExistCheckCached(orig, n, a, s, sa, c, f, t);
    DWORD e = GetLastError(); QueryPerformanceCounter(&q1); g_exN++; g_exT += q1.QuadPart - q0.QuadPart; SetLastError(e);
    return r;
}
static HANDLE ExistCheckCached(PCreateFileA orig, LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    DWORD now = GetTickCount();
    EnterCriticalSection(&g_diagCs);
    for (int i = 0; i < 64; i++)
        if (g_ec[i].path[0] && now - g_ec[i].at < (DWORD)g_existCacheMs && !_stricmp(g_ec[i].path, n))
        {
            bool ex = g_ec[i].exists;
            LeaveCriticalSection(&g_diagCs);
            InterlockedIncrement(&g_ecHits);
            if (ex) return kFakeExist;
            SetLastError(ERROR_FILE_NOT_FOUND);
            return INVALID_HANDLE_VALUE;
        }
    LeaveCriticalSection(&g_diagCs);
    HANDLE h = orig(n, a, s, sa, c, f, t);
    DWORD err = GetLastError();
    if (strlen(n) < MAX_PATH)
    {
        EnterCriticalSection(&g_diagCs);
        int slot = -1;
        for (int i = 0; i < 64 && slot < 0; i++) if (!_stricmp(g_ec[i].path, n)) slot = i;
        if (slot < 0) { slot = g_ecNext; g_ecNext = (g_ecNext + 1) & 63; strcpy(g_ec[slot].path, n); }
        g_ec[slot].at = now; g_ec[slot].exists = h != INVALID_HANDLE_VALUE;
        LeaveCriticalSection(&g_diagCs);
    }
    SetLastError(err);
    return h;
}
static bool IsExistCall(DWORD ret, DWORD site, LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    return (g_existCacheMs > 0 || g_existFast || g_existHot > 0 || g_diag) && site && ret == site && n && a == GENERIC_READ && s == FILE_SHARE_READ && !sa &&
           c == OPEN_EXISTING && f == FILE_ATTRIBUTE_NORMAL && !t;
}
static HANDLE WINAPI DiagCfCore(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    if (g_diag) DiagNoteFile(n);
    if (IsExistCall((DWORD)_ReturnAddress(), g_existRetCore, n, a, s, sa, c, f, t)) return ExistCheck(g_cfCore, n, a, s, sa, c, f, t);
    return g_cfCore(n, a, s, sa, c, f, t);
}
static HANDLE WINAPI DiagCfFile(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    if (g_diag) DiagNoteFile(n);
    if (IsExistCall((DWORD)_ReturnAddress(), g_existRetFile, n, a, s, sa, c, f, t)) return ExistCheck(g_cfFile, n, a, s, sa, c, f, t);
    return g_cfFile(n, a, s, sa, c, f, t);
}
static BOOL WINAPI DiagChCore(HANDLE h) { return h == kFakeExist ? TRUE : g_chCore(h); }
static BOOL WINAPI DiagChFile(HANDLE h) { return h == kFakeExist ? TRUE : g_chFile(h); }

// the expected call site: "call dword ptr [IAT CreateFileA]" (FF 15 addr) right before the return address
static DWORD ExistSite(HMODULE m, DWORD rvaCall)
{
    BYTE* p = (BYTE*)m + rvaCall;
    return p[0] == 0xFF && p[1] == 0x15 ? (DWORD)(p + 6) : 0;
}

static void DiagInstall()
{
    InitializeCriticalSection(&g_diagCs);
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    g_peekGap = g_peekThrottleUs > 0 ? f.QuadPart * g_peekThrottleUs / 1000000 : 0;
    g_peekGap16 = f.QuadPart * 16 / 1000;
    HMODULE core = GetModuleHandleA("dbprocore.dll");
    HMODULE fm = GetModuleHandleA("DBProFileDebug.dll");
    if (core && (g_diag || g_peekGap))
        HookIat((BYTE*)core, "USER32.dll", "PeekMessageA", (void*)DiagPeek, (void**)&g_peekOrig);
    if (g_sameCursor) { HMODULE im = GetModuleHandleA("DBProInputDebug.dll"); if (im) HookIat((BYTE*)im, "USER32.dll", "SetCursorPos", (void*)SameCursorPos, (void**)&g_scpOrig); Log("diag: samecursor %s", im && g_scpOrig ? "on" : "- DBProInputDebug.dll not loaded"); }
    if (g_existCacheMs > 0 || g_existFast || g_existHot > 0 || g_diag)
    {
        if (core) g_existRetCore = ExistSite(core, 0x2110);      // DoesFileExist
        if (fm) g_existRetFile = ExistSite(fm, 0x1433);          // DB_FileExist
    }
    // CloseHandle first, so a fake handle never reaches the real CloseHandle
    if (core && g_existRetCore) HookIat((BYTE*)core, "KERNEL32.dll", "CloseHandle", (void*)DiagChCore, (void**)&g_chCore);
    if (fm && g_existRetFile) HookIat((BYTE*)fm, "KERNEL32.dll", "CloseHandle", (void*)DiagChFile, (void**)&g_chFile);
    if (!g_chCore) g_existRetCore = 0;
    if (!g_chFile) g_existRetFile = 0;
    if (core && (g_diag || g_existRetCore)) HookIat((BYTE*)core, "KERNEL32.dll", "CreateFileA", (void*)DiagCfCore, (void**)&g_cfCore);
    if (fm && (g_diag || g_existRetFile)) HookIat((BYTE*)fm, "KERNEL32.dll", "CreateFileA", (void*)DiagCfFile, (void**)&g_cfFile);
    Log("diag: %s | message pump throttle %d us | file-exist cache %d ms, existfast %d (core %s, file plugin %s)",
        g_diag ? "counting pumps and file opens" : "counters off", g_peekThrottleUs, g_existCacheMs, g_existFast,
        g_existRetCore ? "on" : "off", g_existRetFile ? "on" : "off");
}
