// filestats=1 (diag): CreateFileA/W and GetFileAttributesA/W of every non-system module are counted and timed
// while the level loads (found / not found, by calling module, slowest folders); report when the first frame is drawn.
extern "C" IMAGE_DOS_HEADER __ImageBase;
static int g_fileStats = 0;
typedef HANDLE (WINAPI* PCfA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE (WINAPI* PCfW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef DWORD (WINAPI* PGfaA)(LPCSTR); typedef DWORD (WINAPI* PGfaW)(LPCWSTR);
static PCfA g_fsCfA; static PCfW g_fsCfW; static PGfaA g_fsGaA; static PGfaW g_fsGaW;
struct FsMod { HMODULE m; char name[40]; LONG ok, miss; double okMs, missMs; };
static FsMod g_fsMod[64]; static int g_fsModN;
struct FsDir { DWORD h; char dir[96]; LONG ok, miss; double ms; };
static FsDir g_fsDir[512]; static int g_fsDirN;
static LONG g_fsOk, g_fsMiss, g_fsAttr, g_fsAttrMiss, g_fsWrite; static double g_fsOkMs, g_fsMissMs, g_fsAttrMs, g_fsWriteMs;
static CRITICAL_SECTION g_fsCs; static bool g_fsDone;
static double FsNow() { LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); return q.QuadPart * 1000.0 / f.QuadPart; }
static void FsNote(void* ret, const char* path, bool ok, double ms, int kind)   // kind 0 open-read, 1 attributes, 2 open for writing
{
    if (g_fsDone) return;
    EnterCriticalSection(&g_fsCs);
    if (kind == 1) { g_fsAttr++; if (!ok) g_fsAttrMiss++; g_fsAttrMs += ms; }
    else if (kind == 2) { g_fsWrite++; g_fsWriteMs += ms; }
    else if (ok) { g_fsOk++; g_fsOkMs += ms; } else { g_fsMiss++; g_fsMissMs += ms; }
    HMODULE m = 0; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &m);
    int i = 0; while (i < g_fsModN && g_fsMod[i].m != m) i++;
    if (i == g_fsModN && g_fsModN < 64) { g_fsMod[i].m = m; char f[MAX_PATH] = "(program)"; if (m) GetModuleFileNameA(m, f, MAX_PATH); const char* b = strrchr(f, 0x5C); _snprintf(g_fsMod[i].name, 40, "%s", b ? b + 1 : f); g_fsModN++; }
    if (i < g_fsModN) { if (ok) { g_fsMod[i].ok++; g_fsMod[i].okMs += ms; } else { g_fsMod[i].miss++; g_fsMod[i].missMs += ms; } }
    if (path)
    {
        char d[MAX_PATH]; _snprintf(d, sizeof d, "%s", path); char* e = strrchr(d, 0x5C); if (e) *e = 0; else strcpy(d, ".");
        size_t L = strlen(d); const char* tail = L > 95 ? d + L - 95 : d;
        DWORD h = 2166136261u; for (const char* p = tail; *p; p++) h = (h ^ (BYTE)tolower(*p)) * 16777619u;
        int k = 0; while (k < g_fsDirN && g_fsDir[k].h != h) k++;
        if (k == g_fsDirN && g_fsDirN < 512) { g_fsDir[k].h = h; _snprintf(g_fsDir[k].dir, 96, "%s", tail); g_fsDirN++; }
        if (k < g_fsDirN) { if (ok) g_fsDir[k].ok++; else g_fsDir[k].miss++; g_fsDir[k].ms += ms; }
    }
    LeaveCriticalSection(&g_fsCs);
}
static HANDLE WINAPI FsCfA(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    double t0 = FsNow(); HANDLE h = g_fsCfA(n, a, s, sa, c, f, t); DWORD e = GetLastError();
    FsNote(_ReturnAddress(), n, h != INVALID_HANDLE_VALUE, FsNow() - t0, (a & GENERIC_WRITE) ? 2 : 0); SetLastError(e); return h;
}
static HANDLE WINAPI FsCfW(LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    double t0 = FsNow(); HANDLE h = g_fsCfW(n, a, s, sa, c, f, t); DWORD e = GetLastError();
    char p[MAX_PATH] = ""; if (n) WideCharToMultiByte(CP_ACP, 0, n, -1, p, MAX_PATH, 0, 0);
    FsNote(_ReturnAddress(), p, h != INVALID_HANDLE_VALUE, FsNow() - t0, (a & GENERIC_WRITE) ? 2 : 0); SetLastError(e); return h;
}
static DWORD WINAPI FsGaA(LPCSTR n)
{
    double t0 = FsNow(); DWORD r = g_fsGaA(n); DWORD e = GetLastError();
    FsNote(_ReturnAddress(), n, r != INVALID_FILE_ATTRIBUTES, FsNow() - t0, 1); SetLastError(e); return r;
}
static DWORD WINAPI FsGaW(LPCWSTR n)
{
    double t0 = FsNow(); DWORD r = g_fsGaW(n); DWORD e = GetLastError();
    char p[MAX_PATH] = ""; if (n) WideCharToMultiByte(CP_ACP, 0, n, -1, p, MAX_PATH, 0, 0);
    FsNote(_ReturnAddress(), p, r != INVALID_FILE_ATTRIBUTES, FsNow() - t0, 1); SetLastError(e); return r;
}
static void FsHookModule(BYTE* base)
{
    __try {
    // chained: an IAT entry already pointing at another hook of ours stays (orig pointers are per function, first wins)
    void* o;
    o = 0; HookIat(base, "KERNEL32.dll", "CreateFileA", (void*)FsCfA, &o); if (o && !g_fsCfA) g_fsCfA = (PCfA)o;
    o = 0; HookIat(base, "KERNEL32.dll", "CreateFileW", (void*)FsCfW, &o); if (o && !g_fsCfW) g_fsCfW = (PCfW)o;
    o = 0; HookIat(base, "KERNEL32.dll", "GetFileAttributesA", (void*)FsGaA, &o); if (o && !g_fsGaA) g_fsGaA = (PGfaA)o;
    o = 0; HookIat(base, "KERNEL32.dll", "GetFileAttributesW", (void*)FsGaW, &o); if (o && !g_fsGaW) g_fsGaW = (PGfaW)o;
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("files: module at %p skipped (bad import table)", base); }
}
static int FsCmp(const void* a, const void* b) { double d = ((const FsDir*)b)->ms - ((const FsDir*)a)->ms; return d > 0 ? 1 : d < 0 ? -1 : 0; }
static void FsReport()
{
    if (!g_fileStats || g_fsDone) return;
    g_fsDone = true;
    EnterCriticalSection(&g_fsCs);
    Log("files: while loading - opens found %d (%.0f ms), not found %d (%.0f ms), opened for writing %d (%.0f ms), attribute queries %d (%d missing, %.0f ms)",
        g_fsOk, g_fsOkMs, g_fsMiss, g_fsMissMs, g_fsWrite, g_fsWriteMs, g_fsAttr, g_fsAttrMiss, g_fsAttrMs);
    for (int i = 0; i < g_fsModN; i++)
        if (g_fsMod[i].ok + g_fsMod[i].miss > 20)
            Log("files:   %-24s found %6d (%6.0f ms) not found %6d (%6.0f ms)", g_fsMod[i].name, g_fsMod[i].ok, g_fsMod[i].okMs, g_fsMod[i].miss, g_fsMod[i].missMs);
    qsort(g_fsDir, g_fsDirN, sizeof(FsDir), FsCmp);
    for (int i = 0; i < 14 && i < g_fsDirN; i++)
        Log("files:   %6.0f ms  found %5d not found %5d  %s", g_fsDir[i].ms, g_fsDir[i].ok, g_fsDir[i].miss, g_fsDir[i].dir);
    LeaveCriticalSection(&g_fsCs);
}
static void FsInstall()
{
    if (!g_fileStats) return;
    InitializeCriticalSection(&g_fsCs);
    HMODULE mods[256]; DWORD need = 0;
    typedef BOOL(WINAPI* EnumFn)(HANDLE, HMODULE*, DWORD, LPDWORD);
    EnumFn en = (EnumFn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32EnumProcessModules");
    if (!en || !en(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    char win[MAX_PATH]; GetWindowsDirectoryA(win, MAX_PATH); size_t wl = strlen(win);
    int n = 0;
    for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 256; i++)
    {
        char f[MAX_PATH]; GetModuleFileNameA(mods[i], f, MAX_PATH);
        if (!_strnicmp(f, win, wl) || mods[i] == (HMODULE)&__ImageBase) continue;   // system DLLs and BlackHelm itself
        g_iatQuiet = true; FsHookModule((BYTE*)mods[i]); g_iatQuiet = false; n++;
    }
    Log("files: open/attribute counting on in %d modules", n);
}
