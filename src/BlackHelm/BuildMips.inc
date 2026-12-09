// buildmips (default 1): while the engine builds a standalone game (FPSC-Game.exe -b / -bl<N>), every DDS it copies
// into the build (DBProFileDebug CopyFileA) that lacks a full mip chain gets one: d3dx loads the copy with the top
// level as is (filter NONE) and builds the lower levels (D3DX_DEFAULT mip filter, as the game did at load), and the
// copy is replaced only if the new file has the same size and format, the full chain, and a byte-identical top
// level. Source files are never touched. In the game the texfast path then takes the level it needs from the file.
static int g_buildMips = 1;
static bool g_bmBuild;
typedef BOOL (WINAPI* PCopyFileA)(LPCSTR, LPCSTR, BOOL);
static PCopyFileA g_bmCopyOrig;
typedef HRESULT (WINAPI* PBmInfo)(LPCSTR, void*);
typedef HRESULT (WINAPI* PBmLoad)(void*, LPCSTR, UINT, UINT, UINT, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, void*, void*, void**);
typedef HRESULT (WINAPI* PBmSave)(LPCSTR, DWORD, void*, const void*);
static PBmInfo g_bmInfo; static PBmLoad g_bmLoad; static PBmSave g_bmSave;
static void* g_bmDev; static bool g_bmDevTried;
static LONG g_bmDds, g_bmDone, g_bmHad, g_bmFail; static double g_bmMs; static LONGLONG g_bmBytes;
struct BmInfo { UINT w, h, depth, mips; DWORD fmt, res, imgfmt; };

static void* BmDevice()
{
    if (g_bmDevTried) return g_bmDev;
    g_bmDevTried = true;
    char sys[MAX_PATH]; GetSystemDirectoryA(sys, MAX_PATH); strcat(sys, "\\d3d9.dll");   // system d3d9: a tool device, no wrapper
    HMODULE d9 = LoadLibraryA(sys);
    typedef void* (WINAPI* PCreate9)(UINT);
    PCreate9 c9 = d9 ? (PCreate9)GetProcAddress(d9, "Direct3DCreate9") : 0;
    void* d3d = c9 ? c9(32) : 0;
    if (!d3d) { Log("buildmips: Direct3DCreate9 failed"); return 0; }
    HWND wnd = CreateWindowA("STATIC", "bh_mips", WS_POPUP, 0, 0, 8, 8, 0, 0, 0, 0);
    struct { UINT bw, bh; DWORD bf; UINT bc; DWORD ms, mq, swap; HWND w; BOOL win, ads; DWORD adsf, flags; UINT rate, pi; } pp = { 8, 8, 0, 1, 0, 0, 1 /* DISCARD */, wnd, TRUE, FALSE, 0, 0, 0, 0 };
    void** vt = *(void***)d3d;
    typedef HRESULT (WINAPI* PCreateDev)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
    for (DWORD type = 4 /* NULLREF */; ; type = 1 /* HAL */)
    {
        HRESULT hr = ((PCreateDev)vt[16])(d3d, 0, type, wnd, 0x20 /* SOFTWARE_VERTEXPROCESSING */ | 0x2 /* FPU_PRESERVE */, &pp, &g_bmDev);
        Log("buildmips: tool device %s -> %08X", type == 4 ? "NULLREF" : "HAL", hr);
        if (hr == S_OK || type == 1) break;
    }
    return g_bmDev;
}
static DWORD BmTopBytes(const BYTE* hdr, UINT w, UINT h)
{
    DWORD pfFlags = *(DWORD*)(hdr + 80), four = *(DWORD*)(hdr + 84), bits = *(DWORD*)(hdr + 88);
    if (pfFlags & 4)   // FOURCC
    {
        DWORD blk = four == MAKEFOURCC('D', 'X', 'T', '1') ? 8 : (four == MAKEFOURCC('D', 'X', 'T', '2') || four == MAKEFOURCC('D', 'X', 'T', '3') ||
                    four == MAKEFOURCC('D', 'X', 'T', '4') || four == MAKEFOURCC('D', 'X', 'T', '5')) ? 16 : 0;
        return blk ? ((w + 3) / 4 ? (w + 3) / 4 : 1) * ((h + 3) / 4 ? (h + 3) / 4 : 1) * blk : 0;
    }
    return bits ? w * h * (bits / 8) : 0;
}
static bool BmReadFile(LPCSTR p, BYTE** data, DWORD* n)
{
    HANDLE f = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return false;
    *n = GetFileSize(f, 0); *data = (BYTE*)malloc(*n ? *n : 1); DWORD rd = 0;
    bool ok = *data && ReadFile(f, *data, *n, &rd, 0) && rd == *n; CloseHandle(f);
    if (!ok) { free(*data); *data = 0; }
    return ok;
}
static void BmProcess(LPCSTR dst)
{
    BmInfo fi; memset(&fi, 0, sizeof fi);
    HRESULT ih = g_bmInfo(dst, &fi);
    if (ih != S_OK || fi.imgfmt != 4 || fi.res != 3) { if (ih != S_OK || fi.imgfmt == 4) Log("buildmips: not a plain DDS texture (info %08X, type %u, resource %u): %s", ih, fi.imgfmt, fi.res, dst); return; }
    InterlockedIncrement(&g_bmDds);
    UINT full = 1; for (UINT m = fi.w > fi.h ? fi.w : fi.h; m > 1; m >>= 1) full++;
    if (fi.mips >= full) { g_bmHad++; return; }
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    const char* why = 0;
    void* dev = BmDevice(); void* tex = 0;
    char tmp[MAX_PATH + 8]; _snprintf(tmp, sizeof tmp, "%s.bhmips", dst);
    BYTE *a = 0, *b = 0; DWORD an = 0, bn = 0;
    if (!dev) why = "no device";
    else if (g_bmLoad(dev, dst, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFF, 0, 0, 3 /* SCRATCH */, 1 /* NONE */, 0xFFFFFFFF, 0, 0, 0, &tex) != S_OK || !tex) why = "load";
    else if (g_bmSave(tmp, 4 /* DDS */, tex, 0) != S_OK) why = "save";
    if (tex) ((IUnknown*)tex)->Release();
    if (!why)
    {
        BmInfo ni; memset(&ni, 0, sizeof ni);
        if (g_bmInfo(tmp, &ni) != S_OK || ni.w != fi.w || ni.h != fi.h || ni.fmt != fi.fmt || ni.mips != full) why = "result size/format/levels";
        else if (!BmReadFile(dst, &a, &an) || !BmReadFile(tmp, &b, &bn) || an < 128 || bn < 128) why = "read back";
        else
        {
            DWORD top = BmTopBytes(a, fi.w, fi.h);
            if (!top || an < 128 + top || bn < 128 + top || *(DWORD*)(a + 84) == MAKEFOURCC('D', 'X', '1', '0')) why = "top level size";
            else if (memcmp(a + 128, b + 128, top)) why = "top level differs";
        }
    }
    free(a); free(b);
    if (!why && !MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING)) why = "replace";
    if (why) { DeleteFileA(tmp); g_bmFail++; Log("buildmips: kept as is (%s): %s", why, dst); }
    else { g_bmDone++; g_bmBytes += bn - an; }
    LARGE_INTEGER t1, f; QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f); g_bmMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
    if ((g_bmDone + g_bmFail) % 50 == 0)
        Log("buildmips: %d dds copied, %d got mip chains (+%.0f MB, %.1f s), %d had them, %d kept as is", g_bmDds, g_bmDone, g_bmBytes / 1048576.0, g_bmMs / 1000, g_bmHad, g_bmFail);
}
static BOOL WINAPI BmCopy(LPCSTR src, LPCSTR dst, BOOL failIfExists)
{
    BOOL r = g_bmCopyOrig(src, dst, failIfExists);
    if (r && dst) { const char* d = strrchr(dst, '.'); if (d && !_stricmp(d, ".dds")) BmProcess(dst); }
    // the built game's exe is this (patched) engine, which loads BlackHelm.dll: put the DLL and a default ini beside it
    if (r && src && dst)
    {
        const char* sb = strrchr(src, 0x5C); sb = sb ? sb + 1 : src;
        const char* dd = strrchr(dst, '.');
        if (!_stricmp(sb, "FPSC-Game.exe") && dd && !_stricmp(dd, ".exe"))
        {
            char dir[MAX_PATH]; _snprintf(dir, sizeof dir, "%s", dst); char* e = strrchr(dir, 0x5C); if (e) e[1] = 0; else dir[0] = 0;
            char me[MAX_PATH], to[MAX_PATH], ini[MAX_PATH];
            _snprintf(me, sizeof me, "%sBlackHelm.dll", g_dir); _snprintf(to, sizeof to, "%sBlackHelm.dll", dir); _snprintf(ini, sizeof ini, "%sBlackHelm.ini", dir);
            BOOL okDll = g_bmCopyOrig(me, to, FALSE);
            if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES) WritePrivateProfileStringA("BlackHelm", "log", "1", ini);
            Log("buildmips: game exe %s - BlackHelm.dll put beside it: %s", dst, okDll ? "ok" : "FAILED");
        }
    }
    return r;
}
static void BmReport()
{
    if (g_bmBuild && g_bmCopyOrig)
        Log("buildmips: done - %d dds copied, %d got mip chains (+%.0f MB, %.1f s), %d had them, %d kept as is", g_bmDds, g_bmDone, g_bmBytes / 1048576.0, g_bmMs / 1000, g_bmHad, g_bmFail);
}
static void BmInstall()
{
    const char* cl = GetCommandLineA();
    g_bmBuild = strstr(cl, " -b") != 0;   // -b / -bl<N>: standalone build
    if (!g_bmBuild || !g_buildMips) return;
    HMODULE fm = GetModuleHandleA("DBProFileDebug.dll"), dx = LoadLibraryA("d3dx9_31.dll");
    if (!fm || !dx) { Log("buildmips: DBProFileDebug.dll or d3dx9_31.dll not loaded - off"); return; }
    g_bmInfo = (PBmInfo)GetProcAddress(dx, "D3DXGetImageInfoFromFileA");
    g_bmLoad = (PBmLoad)GetProcAddress(dx, "D3DXCreateTextureFromFileExA");
    g_bmSave = (PBmSave)GetProcAddress(dx, "D3DXSaveTextureToFileA");
    if (!g_bmInfo || !g_bmLoad || !g_bmSave) { Log("buildmips: d3dx exports missing - off"); return; }
    HookIat((BYTE*)fm, "KERNEL32.dll", "CopyFileA", (void*)BmCopy, (void**)&g_bmCopyOrig);
    Log("buildmips: standalone build (%s) - DDS copied into the build get full mip chains", cl);
}
// test entry: rundll32 BlackHelm.dll,BH_MipsTest <folder>  - processes every .dds under that folder (in place, recursive) as the build would
static void BmWalk(const char* folder)
{
    char pat[MAX_PATH]; _snprintf(pat, sizeof pat, "%s\\*", folder);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char p[MAX_PATH]; _snprintf(p, sizeof p, "%s\\%s", folder, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) BmWalk(p);
        else { const char* d = strrchr(fd.cFileName, '.'); if (d && !_stricmp(d, ".dds")) BmProcess(p); }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
extern "C" void CALLBACK BH_MipsTest(HWND, HINSTANCE, LPSTR folder, int)
{
    _snprintf(g_dir, MAX_PATH, "%s\\", folder); g_log = true;
    Log("buildmips: test pass over %s", folder);
    HMODULE dx = LoadLibraryA("d3dx9_31.dll");
    g_bmInfo = (PBmInfo)GetProcAddress(dx, "D3DXGetImageInfoFromFileA");
    g_bmLoad = (PBmLoad)GetProcAddress(dx, "D3DXCreateTextureFromFileExA");
    g_bmSave = (PBmSave)GetProcAddress(dx, "D3DXSaveTextureToFileA");
    g_bmBuild = true; g_bmCopyOrig = CopyFileA;
    BmWalk(folder);
    BmReport();
}
