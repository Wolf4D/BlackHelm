// Level-load shortcut for image info. Included from BlackHelm.cpp after TexLoad.inc.
//
// infocache=1: D3DXGetImageInfoFromFileA called by DBProImageDebug is answered from memory for a file it was already
//   asked about. GetImageFileExist calls it with info = NULL as a validity check (about 24 000 times per CloseContacts
//   load), GetTextureCore asks twice in a row per texture, LoadFullTex again; each call opens and reads the file.
//   Game files do not change while the game runs. Failed answers ("no such image": 23 000 of the 26 000 calls) are kept
//   only while loading: the whole table is dropped 120 frames after the last call, so a file written in play
//   (a save screenshot) is seen.
//
// Not done here on purpose: buffering Basic3D's tiny ReadFile calls by hooking CreateFileA/ReadFile/SetFilePointer/
// CloseHandle in its import table. It worked (350 000 reads -> 482) but the antivirus (Kaspersky) deleted the DLL
// as soon as it was built (2026-12-09). The DLL must not intercept kernel file calls.

static int g_infoCache = 1;

typedef HRESULT(WINAPI* PInfoFile)(LPCSTR, void*);
static PInfoFile g_infoOrig;
struct InfoEntry { unsigned __int64 key; BYTE info[28]; bool hasInfo; HRESULT hr; };   // D3DXIMAGE_INFO is 7 DWORDs
static const int kInfoN = 16384;
static InfoEntry* g_info;
static CRITICAL_SECTION g_infoCs;
static LONG g_infoAsk, g_infoHit, g_infoNegHit, g_infoFail, g_infoUsed; static double g_infoMs; static volatile LONG g_infoTouched; static int g_infoIdle;

static unsigned __int64 InfoKey(LPCSTR path)
{
    char n[MAX_PATH * 2]; TexNorm(path, n);
    unsigned __int64 h = 1469598103934665603ULL;
    for (const char* p = n; *p; p++) { h ^= (BYTE)*p; h *= 1099511628211ULL; }
    return h ? h : 1;
}
static HRESULT WINAPI InfoHook(LPCSTR path, void* info)
{
    InterlockedIncrement(&g_infoAsk); g_infoTouched = 1;
    if (!path || !g_info) return g_infoOrig(path, info);
    unsigned __int64 k = InfoKey(path);
    DWORD slot = (DWORD)(k ^ (k >> 32)) & (kInfoN - 1);
    EnterCriticalSection(&g_infoCs);
    for (int i = 0; i < 32; i++)
    {
        InfoEntry& e = g_info[(slot + i) & (kInfoN - 1)];
        if (e.key == k)
        {
            if (e.hr != S_OK) { HRESULT r = e.hr; g_infoNegHit++; LeaveCriticalSection(&g_infoCs); return r; }
            if (!info || e.hasInfo) { if (info) memcpy(info, e.info, 28); g_infoHit++; LeaveCriticalSection(&g_infoCs); return S_OK; }
            break;   // known valid, but the caller wants the info and we have none yet
        }
        if (!e.key) break;
    }
    LeaveCriticalSection(&g_infoCs);
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    HRESULT hr = g_infoOrig(path, info);
    QueryPerformanceCounter(&t1); g_infoMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart;
    if (hr != S_OK) g_infoFail++;
    EnterCriticalSection(&g_infoCs);
    for (int i = 0; i < 32; i++)
    {
        InfoEntry& e = g_info[(slot + i) & (kInfoN - 1)];
        if (!e.key || e.key == k)
        {
            if (!e.key) g_infoUsed++;
            e.key = k; e.hr = hr;
            if (hr == S_OK && info && !e.hasInfo) { memcpy(e.info, info, 28); e.hasInfo = true; }
            break;
        }
    }
    LeaveCriticalSection(&g_infoCs);
    return hr;
}

// called every Present: drop the table once loading has been quiet for 120 frames
static void LoadIoFrame()
{
    if (!g_info) return;
    if (g_infoTouched) { g_infoTouched = 0; g_infoIdle = 0; return; }
    if (g_infoUsed && ++g_infoIdle >= 120)
    { EnterCriticalSection(&g_infoCs); memset(g_info, 0, kInfoN * sizeof(InfoEntry)); g_infoUsed = 0; LeaveCriticalSection(&g_infoCs); }
}
static void LoadIoReport()
{
    if (g_infoCache && g_infoOrig)
        Log("loadio: image info asked %d times, %d from memory (+%d known failures), %d read from files (%.0f ms, %d failed)", g_infoAsk, g_infoHit, g_infoNegHit, g_infoAsk - g_infoHit - g_infoNegHit, g_infoMs, g_infoFail);
}

static void LoadIoInstall()
{
    if (!g_infoCache) return;
    HMODULE im = GetModuleHandleA("DBProImageDebug.dll");
    if (!im) return;
    g_info = (InfoEntry*)calloc(kInfoN, sizeof(InfoEntry));
    InitializeCriticalSection(&g_infoCs);
    HookIat((BYTE*)im, "d3dx9_31.dll", "D3DXGetImageInfoFromFileA", (void*)InfoHook, (void**)&g_infoOrig);
    Log("loadio: image info cache on");
}
