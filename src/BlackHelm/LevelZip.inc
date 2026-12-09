// ---- level archive: unpack levelN.zip into levelbank\testlevel only when it changed (levelzip=1) ----
// Every level start the game deletes the files of levelbank\testlevel (DBPro `delete file`, DBProFileDebug) and
// unpacks levelN.zip into it again (EnhancementsFREE OpenFileBlock / ExtractFileFromBlock): 187 files, 118 MB,
// ~1 s for CloseContacts. (Measured: the script itself deletes nothing in testlevel; it opens the block, extracts
// each file into levelbank	estlevel\ and closes it.) These are DBPro command exports, not kernel calls: the EnhancementsFREE exports are
// incremental-link thunks (jmp rel32) whose target is redirected; DeleteFileA gets a 5-byte jump with a trampoline.
// levelzip=2: only log the calls.
static int g_lzMode = 1;
typedef void (__cdecl* tOpenBlk2)(DWORD path, int n);
typedef void (__cdecl* tOpenBlk3)(DWORD path, int n, DWORD key);
typedef void (__cdecl* tExtract)(int n, DWORD name, DWORD dest);
typedef void (__cdecl* tCloseBlk)(int n);
typedef void (__cdecl* tDelFile)(DWORD path);
static tOpenBlk2 g_lzOpen2; static tOpenBlk3 g_lzOpen3; static tExtract g_lzExtract; static tCloseBlk g_lzClose; static tDelFile g_lzDel;
static LONG g_lzLogN;
static const char* LzS(DWORD p) { return p ? (const char*)p : "(null)"; }
static void LzLog(const char* fmt, ...)
{
    if (g_lzLogN++ > 400) return;
    char b[700]; va_list a; va_start(a, fmt); _vsnprintf(b, sizeof b - 1, fmt, a); va_end(a); b[sizeof b - 1] = 0;
    Log("levelzip: %s", b);
}
// State of the open archive. The marker <dest>\bh_levelzip.txt holds the archive's signature (full path, size,
// write time) and, per extracted file, its size and write time after extraction. A file is skipped only when the
// archive signature matches and the file on disk still has exactly that size and time; anything else is extracted.
static const char kLzMark[] = "bh_levelzip.txt";
struct LzFile { char name[96]; DWORD size; FILETIME t; };
static int g_lzBlock = -1; static char g_lzSig[600]; static char g_lzDest[MAX_PATH];
static bool g_lzDecided, g_lzSigOk; static LzFile* g_lzOld; static int g_lzOldN; static LzFile* g_lzNew; static int g_lzNewN, g_lzNewCap;
static LONG g_lzSkipped, g_lzDone; static double g_lzMs;

static void LzSigOf(DWORD path)
{
    g_lzSig[0] = 0;
    char full[MAX_PATH]; WIN32_FILE_ATTRIBUTE_DATA a;
    if (!path || !GetFullPathNameA((const char*)path, MAX_PATH, full, 0) || !GetFileAttributesExA(full, GetFileExInfoStandard, &a)) return;
    _snprintf(g_lzSig, sizeof g_lzSig - 1, "zip|%s|%lu|%08lx%08lx", full, a.nFileSizeLow, a.ftLastWriteTime.dwHighDateTime, a.ftLastWriteTime.dwLowDateTime);
}
static void LzReset() { free(g_lzOld); free(g_lzNew); g_lzOld = g_lzNew = 0; g_lzOldN = g_lzNewN = g_lzNewCap = 0; g_lzDecided = g_lzSigOk = false; g_lzDest[0] = 0; }
static void LzReadMarker()
{
    char p[MAX_PATH]; _snprintf(p, MAX_PATH, "%s%s", g_lzDest, kLzMark);
    FILE* f = fopen(p, "rb"); if (!f) return;
    char line[700];
    if (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; g_lzSigOk = g_lzSig[0] && !strcmp(line, g_lzSig); }
    int cap = 0;
    while (g_lzSigOk && fgets(line, sizeof line, f))
    {
        LzFile e; unsigned long s, hi, lo; char* bar = strrchr(line, '|'); if (!bar) continue;
        if (sscanf(bar + 1, "%lu,%lx,%lx", &s, &hi, &lo) != 3) continue;
        *bar = 0; _snprintf(e.name, sizeof e.name, "%s", line); e.size = s; e.t.dwHighDateTime = hi; e.t.dwLowDateTime = lo;
        if (g_lzOldN == cap) { cap = cap ? cap * 2 : 256; g_lzOld = (LzFile*)realloc(g_lzOld, cap * sizeof(LzFile)); }
        g_lzOld[g_lzOldN++] = e;
    }
    fclose(f);
}
static bool LzStat(const char* name, DWORD* size, FILETIME* t)
{
    char p[MAX_PATH]; _snprintf(p, MAX_PATH, "%s%s", g_lzDest, name);
    WIN32_FILE_ATTRIBUTE_DATA a; if (!GetFileAttributesExA(p, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    *size = a.nFileSizeLow; *t = a.ftLastWriteTime; return true;
}
static void LzRemember(const char* name)
{
    LzFile e; _snprintf(e.name, sizeof e.name, "%s", name);
    if (!LzStat(name, &e.size, &e.t)) return;
    if (g_lzNewN == g_lzNewCap) { g_lzNewCap = g_lzNewCap ? g_lzNewCap * 2 : 256; g_lzNew = (LzFile*)realloc(g_lzNew, g_lzNewCap * sizeof(LzFile)); }
    g_lzNew[g_lzNewN++] = e;
}

static void __cdecl LzOpen2(DWORD path, int n) { if (g_lzMode == 2) LzLog("open block %d %s", n, LzS(path)); g_lzOpen2(path, n); }
static void __cdecl LzOpen3(DWORD path, int n, DWORD key)
{
    if (g_lzMode == 2) LzLog("open block %d %s (key)", n, LzS(path));
    LzReset(); g_lzBlock = n; LzSigOf(path); g_lzSkipped = g_lzDone = 0; g_lzMs = 0;
    g_lzOpen3(path, n, key);
}
static void __cdecl LzExtract(int n, DWORD name, DWORD dest)
{
    if (g_lzMode == 2) LzLog("extract %d %s -> %s", n, LzS(name), LzS(dest));
    if (g_lzMode != 1 || n != g_lzBlock || !g_lzSig[0] || !name || !dest || strlen((const char*)name) >= 96) { g_lzExtract(n, name, dest); return; }
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    if (!g_lzDecided)
    {
        g_lzDecided = true; _snprintf(g_lzDest, MAX_PATH, "%s", (const char*)dest);
        LzReadMarker();
        if (!g_lzSigOk) { char p[MAX_PATH]; _snprintf(p, MAX_PATH, "%s%s", g_lzDest, kLzMark); DeleteFileA(p); }
    }
    const char* nm = (const char*)name; bool skip = false;
    if (g_lzSigOk && !_stricmp((const char*)dest, g_lzDest))
    {
        DWORD s; FILETIME t;
        for (int i = 0; i < g_lzOldN; i++)
            if (!_stricmp(g_lzOld[i].name, nm)) { skip = LzStat(nm, &s, &t) && s == g_lzOld[i].size && !CompareFileTime(&t, &g_lzOld[i].t); break; }
    }
    if (skip) g_lzSkipped++; else { g_lzExtract(n, name, dest); g_lzDone++; }
    if (!_stricmp((const char*)dest, g_lzDest)) LzRemember(nm);
    QueryPerformanceCounter(&t1); g_lzMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart;
}
static void __cdecl LzClose(int n)
{
    if (g_lzMode == 2) LzLog("close block %d", n);
    if (g_lzMode == 1 && n == g_lzBlock && g_lzDecided && g_lzNewN)
    {
        char p[MAX_PATH]; _snprintf(p, MAX_PATH, "%s%s", g_lzDest, kLzMark);
        FILE* f = fopen(p, "wb");
        if (f)
        {
            fprintf(f, "%s\r\n", g_lzSig);
            for (int i = 0; i < g_lzNewN; i++) fprintf(f, "%s|%lu,%lx,%lx\r\n", g_lzNew[i].name, g_lzNew[i].size, g_lzNew[i].t.dwHighDateTime, g_lzNew[i].t.dwLowDateTime);
            fclose(f);
        }
        Log("levelzip: %s - %d files kept from the last unpack, %d unpacked (%.0f ms)", g_lzSig + 4, g_lzSkipped, g_lzDone, g_lzMs);
    }
    if (n == g_lzBlock) { LzReset(); g_lzBlock = -1; }
    g_lzClose(n);
}
static void __cdecl LzDel(DWORD path) { if (g_lzMode == 2) LzLog("delete %s", LzS(path)); g_lzDel(path); }

static BYTE g_lzDelTramp[16];
static bool LzThunk(HMODULE m, const char* exp, void* hook, void** orig)
{
    BYTE* p = (BYTE*)GetProcAddress(m, exp);
    if (!p || p[0] != 0xE9) { Log("levelzip: %s is not a jump thunk - off", exp); return false; }
    *orig = p + 5 + *(int*)(p + 1);
    BYTE j[5]; j[0] = 0xE9; *(int*)(j + 1) = (int)((BYTE*)hook - (p + 5));
    return WriteCode(p, j, 5);
}
static void LevelZipInstall()
{
    if (!g_lzMode) return;
    HMODULE e = GetModuleHandleA("EnhancementsFREE.dll"), f = GetModuleHandleA("DBProFileDebug.dll");
    if (!e || !f) { Log("levelzip: plugins not loaded - off"); return; }
    BYTE* d = (BYTE*)GetProcAddress(f, "?DeleteFileA@@YAXK@Z");
    static const BYTE kDel[] = { 0x56, 0x8B, 0x74, 0x24, 0x08 };   // push esi; mov esi, [esp+8]
    if (!d || memcmp(d, kDel, 5)) { Log("levelzip: DeleteFileA bytes differ - off"); return; }
    if (!LzThunk(e, "?OpenFileBlock@@YAXKH@Z", LzOpen2, (void**)&g_lzOpen2) || !LzThunk(e, "?OpenFileBlock@@YAXKHK@Z", LzOpen3, (void**)&g_lzOpen3)
        || !LzThunk(e, "?ExtractFileFromBlock@@YAXHKK@Z", LzExtract, (void**)&g_lzExtract) || !LzThunk(e, "?CloseFileBlock@@YAXH@Z", LzClose, (void**)&g_lzClose)) return;
    DWORD old; VirtualProtect(g_lzDelTramp, sizeof g_lzDelTramp, PAGE_EXECUTE_READWRITE, &old);
    memcpy(g_lzDelTramp, kDel, 5); g_lzDelTramp[5] = 0xE9; *(int*)(g_lzDelTramp + 6) = (int)((d + 5) - (g_lzDelTramp + 10));
    g_lzDel = (tDelFile)(void*)g_lzDelTramp;
    BYTE j[5]; j[0] = 0xE9; *(int*)(j + 1) = (int)((BYTE*)LzDel - (d + 5)); WriteCode(d, j, 5);
    Log("levelzip: hooked (%s)", g_lzMode == 2 ? "log only" : "skip unchanged archive");
}
