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
// as soon as it was built (2026-12-09). The DLL must not intercept kernel file calls. Instead (uniread below) one
// engine function, the universe loader, is patched to read its own file once.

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

// ---- universe loader: read its file once (uniread=1) ----
// DBProBasic3DDebug+0x40B40 loads the level's static geometry file: CreateFileA (read only), then 31 call sites
// `call esi` with esi = ReadFile, 4-12 bytes each (hundreds of thousands of kernel calls per load), then CloseHandle.
// Only these three instructions of this one function are changed (bytes checked first): the open reads the whole
// file into memory with one ReadFile, the reads copy from memory, the close frees it. No import table is touched.
static int g_urOn = 1;
static HANDLE g_urH; static BYTE* g_urBuf; static DWORD g_urSize, g_urPos;
static LONG g_urFiles, g_urOns; static double g_urMs; static char g_urName[MAX_PATH];
static const DWORD RVA_UR_OPEN = 0x40B67, RVA_UR_ESI = 0x40B7C, RVA_UR_CLOSE = 0x410D8;
static const DWORD RVA_IMP_CREATEFILEA = 0x62098, RVA_IMP_READFILE = 0x620A0, RVA_IMP_CLOSEHANDLE = 0x62094;

static HANDLE WINAPI UrOpen(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl)
{
    HANDLE h = CreateFileA(name, access, share, sa, disp, flags, tmpl);
    if (h == INVALID_HANDLE_VALUE || g_urH) return h;
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    DWORD size = GetFileSize(h, 0), got = 0;
    if (size != INVALID_FILE_SIZE && size < 0x20000000)
    {
        BYTE* b = (BYTE*)malloc(size ? size : 1);
        if (b && ReadFile(h, b, size, &got, 0) && got == size)
        { g_urH = h; g_urBuf = b; g_urSize = size; g_urPos = 0; _snprintf(g_urName, MAX_PATH, "%s", name ? name : ""); g_urFiles++; }
        else { free(b); SetFilePointer(h, 0, 0, FILE_BEGIN); }   // fall back to the engine's own reads from the start
    }
    QueryPerformanceCounter(&t1); g_urMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart;
    return h;
}
static BOOL WINAPI UrRead(HANDLE h, LPVOID out, DWORD n, LPDWORD rd, LPOVERLAPPED ov)
{
    if (h != g_urH || !g_urBuf || ov) return ReadFile(h, out, n, rd, ov);
    DWORD left = g_urSize - g_urPos, c = n < left ? n : left;
    memcpy(out, g_urBuf + g_urPos, c); g_urPos += c;
    if (rd) *rd = c;
    g_urOns++;
    return TRUE;   // a short read at the end of the file is TRUE with fewer bytes, as ReadFile does
}
static BOOL WINAPI UrClose(HANDLE h)
{
    if (h && h == g_urH)
    {
        Log("uniread: %s - %u bytes read once, %d engine reads served from memory", g_urName, g_urSize, g_urOns);
        free(g_urBuf); g_urBuf = 0; g_urH = 0;
    }
    return CloseHandle(h);
}

static void UrInstall(BYTE* b3)
{
    if (!g_urOn || !b3) return;
    BYTE* o = b3 + RVA_UR_OPEN; BYTE* e = b3 + RVA_UR_ESI; BYTE* c = b3 + RVA_UR_CLOSE;
    bool ok = o[0] == 0xFF && o[1] == 0x15 && *(DWORD*)(o + 2) == (DWORD)(b3 + RVA_IMP_CREATEFILEA)
           && e[0] == 0x8B && e[1] == 0x35 && *(DWORD*)(e + 2) == (DWORD)(b3 + RVA_IMP_READFILE)
           && c[0] == 0xFF && c[1] == 0x15 && *(DWORD*)(c + 2) == (DWORD)(b3 + RVA_IMP_CLOSEHANDLE);
    if (!ok) { Log("uniread: universe loader bytes differ - off"); return; }
    BYTE p[6];
    p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)UrOpen - (o + 5)); p[5] = 0x90; WriteCode(o, p, 6);
    p[0] = 0xBE; *(DWORD*)(p + 1) = (DWORD)UrRead; p[5] = 0x90; WriteCode(e, p, 6);
    p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)UrClose - (c + 5)); p[5] = 0x90; WriteCode(c, p, 6);
    Log("uniread: universe loader reads its file once");
}
