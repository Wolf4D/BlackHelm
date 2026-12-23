// D3dxLow.inc - keep d3dx9_31's memory below 2 GB.
//
// The game exe is 32-bit with LARGE_ADDRESS_AWARE (4 GB of address space). d3dx9_31.dll (2006) is not safe with
// addresses above 2 GB: once its heap blocks or arenas land there, D3DXCreateEffectFromFile returns E_OUTOFMEMORY for
// every following effect, and sometimes crashes inside (d3dx9_31+0xFC0AD). On the Radeon the low 2 GB never ran out
// during loading. On the RTX laptop both drivers live in the process (NVIDIA renders, AMD shows the frame) and use up
// the low 2 GB while textures load, so after ~110 effects d3dx gets high memory.
//
// Fix: at DLL load (about 700 MB below 2 GB are still free then) reserve a low region and route every d3dx allocation
// through it via d3dx's import table:
//   - small blocks (malloc/calloc/realloc/new, HeapAlloc on the process heap) -> a private heap built on the region;
//   - big blocks (> 256 KB) and VirtualAlloc reservations -> 64 KB slots of a second low region (the pool);
//   - file views that land above 2 GB -> copied into a pool slot.
// When the low regions are full the original allocator is used (as before). free/delete/HeapFree/VirtualFree/Unmap
// look at the address to find the owner, so blocks allocated before the hooks or by the fallback still free correctly.
// ini: d3dxheap (MB, default 128), d3dxpool (MB, default 96); 0 disables that part. fxlog=1 logs every effect load.

typedef void* (__cdecl* PMalloc)(size_t);
typedef void* (__cdecl* PCalloc)(size_t, size_t);
typedef void* (__cdecl* PRealloc)(void*, size_t);
typedef void  (__cdecl* PFree)(void*);
typedef LPVOID (WINAPI* PHeapAlloc)(HANDLE, DWORD, SIZE_T);
typedef BOOL   (WINAPI* PHeapFree)(HANDLE, DWORD, LPVOID);
typedef LPVOID (WINAPI* PVAlloc)(LPVOID, SIZE_T, DWORD, DWORD);
typedef BOOL   (WINAPI* PVFree)(LPVOID, SIZE_T, DWORD);
typedef LPVOID (WINAPI* PMapView)(HANDLE, DWORD, DWORD, DWORD, SIZE_T);
typedef BOOL   (WINAPI* PUnmap)(LPCVOID);
typedef PVOID  (NTAPI* PRtlCreateHeap)(ULONG, PVOID, SIZE_T, SIZE_T, PVOID, PVOID);
typedef HRESULT (WINAPI* PFxFromFile)(void*, LPCSTR, const void*, void*, DWORD, void*, void**, void**);

static PMalloc g_mallocOrig, g_newOrig; static PCalloc g_callocOrig; static PRealloc g_reallocOrig;
static PFree g_freeOrig, g_deleteOrig; static PHeapAlloc g_haOrig; static PHeapFree g_hfOrig;
static PVAlloc g_vaOrig; static PVFree g_vfOrig; static PMapView g_mvOrig; static PUnmap g_umOrig;
static PFxFromFile g_fxOrig;

static int g_dxHeapMB = 128, g_dxPoolMB = 96;
static bool g_fxLog = false;

static HANDLE g_lowHeap = 0; static BYTE* g_heapBase = 0; static SIZE_T g_heapSize = 0;
static HANDLE g_procHeap = 0;
static double g_fxLoadMs, g_fxMaxMs, g_fxRepeatMs; static char g_fxMaxName[160]; static DWORD g_fxSeen[1024]; static int g_fxSeenN; static LONG g_fxRepeat;
static LONG g_lowAllocs = 0, g_highAllocs = 0, g_mapCopied = 0, g_fxN = 0, g_fxFail = 0;
static LONG g_fxBinHits, g_fxBinMade, g_fxBinFail;
static void FxLoadReport() { Log("fx: while loading - %d effect loads, %.0f ms; distinct files %d; repeat loads of the same file %d (%.0f ms); slowest %.0f ms %s | bytecode: compiled %d, reused %d, failed %d", g_fxN, g_fxLoadMs, g_fxSeenN, g_fxRepeat, g_fxRepeatMs, g_fxMaxMs, g_fxMaxName, g_fxBinMade, g_fxBinHits, g_fxBinFail); }

static bool g_iatQuiet;
static void HookIat(BYTE* base, const char* dll, const char* func, void* hook, void** orig)
{
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd.VirtualAddress) return;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dd.VirtualAddress); d->Name; d++)
    {
        if (_stricmp((char*)base + d->Name, dll)) continue;
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA* iat = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            if (strcmp((char*)((IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData))->Name, func)) continue;
            DWORD old;
            VirtualProtect(&iat->u1.Function, 4, PAGE_READWRITE, &old);
            if (orig) *orig = (void*)iat->u1.Function;
            iat->u1.Function = (DWORD)hook;
            VirtualProtect(&iat->u1.Function, 4, old, &old);
            return;
        }
    }
    if (!g_iatQuiet) Log("d3dx: import %s!%s not found", dll, func);
}

static void LowVaReport(const char* tag)
{
    MEMORY_BASIC_INFORMATION mi; BYTE* p = (BYTE*)0x10000;
    SIZE_T freeLow = 0, maxLow = 0;
    while ((DWORD)p < 0x80000000u && VirtualQuery(p, &mi, sizeof mi))
    {
        DWORD a = (DWORD)mi.BaseAddress, e = a + (DWORD)mi.RegionSize;
        if (e > 0x80000000u || e < a) e = 0x80000000u;
        if (mi.State == MEM_FREE) { SIZE_T s = e - a; freeLow += s; if (s > maxLow) maxLow = s; }
        if (e <= (DWORD)p) break;
        p = (BYTE*)e;
    }
    Log("d3dx: %s: free below 2 GB %u MB (largest block %u MB)", tag, (unsigned)(freeLow >> 20), (unsigned)(maxLow >> 20));
}

// ---- pool: 64 KB slots of one low reservation ----
static const DWORD kGran = 0x10000;
static const SIZE_T kBig = 256 * 1024;                // heap blocks above this go to the pool
static BYTE* g_pool = 0; static DWORD g_poolGran = 0;
static WORD* g_slotLen = 0; static BYTE* g_used = 0;
static CRITICAL_SECTION g_poolCs;
static DWORD g_poolUse = 0, g_poolPeak = 0;

static BYTE* ReserveLow(SIZE_T& size)                 // largest of size, size/2, ... (>= 16 MB) that fits below 2 GB
{
    for (; size >= (16u << 20); size /= 2)
    {
        BYTE* p = (BYTE*)VirtualAlloc(0, size, MEM_RESERVE, PAGE_READWRITE);
        if (p && (DWORD)p + size <= 0x80000000u) return p;
        if (p) VirtualFree(p, 0, MEM_RELEASE);
    }
    return 0;
}
static BYTE* PoolTake(SIZE_T bytes)
{
    if (!g_pool) return 0;
    DWORD n = (DWORD)((bytes + kGran - 1) / kGran);
    if (!n || n > 0xFFFF) return 0;
    BYTE* r = 0;
    EnterCriticalSection(&g_poolCs);
    for (DWORD i = 0, run = 0; i < g_poolGran; i++)
    {
        run = g_used[i] ? 0 : run + 1;
        if (run == n)
        {
            DWORD s = i + 1 - n;
            memset(g_used + s, 1, n); g_slotLen[s] = (WORD)n;
            g_poolUse += n; if (g_poolUse > g_poolPeak) g_poolPeak = g_poolUse;
            r = g_pool + (SIZE_T)s * kGran;
            break;
        }
    }
    LeaveCriticalSection(&g_poolCs);
    return r;
}
static bool InPool(LPCVOID p) { return g_pool && (BYTE*)p >= g_pool && (BYTE*)p < g_pool + (SIZE_T)g_poolGran * kGran; }
static SIZE_T PoolSlotSize(LPCVOID p)
{
    DWORD off = (DWORD)((BYTE*)p - g_pool);
    return off % kGran ? 0 : (SIZE_T)g_slotLen[off / kGran] * kGran;
}
static bool PoolGive(LPCVOID p)                       // p = slot start: decommit and free the slot
{
    DWORD off = (DWORD)((BYTE*)p - g_pool);
    if (off % kGran) return false;
    DWORD s = off / kGran, n;
    EnterCriticalSection(&g_poolCs);
    n = g_slotLen[s];
    if (n) { g_slotLen[s] = 0; memset(g_used + s, 0, n); g_poolUse -= n; }
    LeaveCriticalSection(&g_poolCs);
    if (n) VirtualFree((LPVOID)p, (SIZE_T)n * kGran, MEM_DECOMMIT);
    return n != 0;
}
static void* PoolAllocCommitted(SIZE_T n)
{
    BYTE* s = PoolTake(n);
    if (s && !VirtualAlloc(s, n, MEM_COMMIT, PAGE_READWRITE)) { PoolGive(s); s = 0; }
    return s;
}

// ---- heap blocks ----
static bool InLowHeap(LPCVOID p) { return g_lowHeap && (BYTE*)p >= g_heapBase && (BYTE*)p < g_heapBase + g_heapSize; }

static void* LowAlloc(SIZE_T n, bool zero)
{
    void* r = 0;
    if (n > kBig) r = PoolAllocCommitted(n);                        // committed pages are zeroed
    else if (g_lowHeap) r = HeapAlloc(g_lowHeap, zero ? HEAP_ZERO_MEMORY : 0, n ? n : 1);
    if (r) g_lowAllocs++;
    return r;
}
static SIZE_T OwnSize(void* p)                                       // 0 = not ours
{
    if (InLowHeap(p)) return HeapSize(g_lowHeap, 0, p);
    if (InPool(p)) return PoolSlotSize(p);
    return 0;
}
static bool LowFree(void* p)                                         // false = not ours
{
    if (InLowHeap(p)) { HeapFree(g_lowHeap, 0, p); return true; }
    if (InPool(p)) { PoolGive(p); return true; }
    return false;
}

static void* __cdecl DxMalloc(size_t n) { void* r = LowAlloc(n, false); if (!r) { g_highAllocs++; r = g_mallocOrig(n); } return r; }
static void* __cdecl DxNew(size_t n)    { void* r = LowAlloc(n, false); if (!r) { g_highAllocs++; r = g_newOrig(n); } return r; }
static void* __cdecl DxCalloc(size_t c, size_t n)
{
    if (n && c > (SIZE_T)-1 / n) return 0;
    void* r = LowAlloc(c * n, true);
    if (!r) { g_highAllocs++; r = g_callocOrig(c, n); }
    return r;
}
static void __cdecl DxFree(void* p)   { if (p && !LowFree(p)) g_freeOrig(p); }
static void __cdecl DxDelete(void* p) { if (p && !LowFree(p)) g_deleteOrig(p); }
static void* __cdecl DxRealloc(void* p, size_t n)
{
    if (!p) return DxMalloc(n);
    if (!n) { DxFree(p); return 0; }
    SIZE_T old = OwnSize(p);
    if (!old) return g_reallocOrig(p, n);                            // the original heap's block stays there
    if (InLowHeap(p) && n <= kBig)
        if (void* r = HeapReAlloc(g_lowHeap, 0, p, n)) return r;
    void* r = DxMalloc(n);
    if (!r) return 0;
    memcpy(r, p, old < n ? old : n);
    LowFree(p);
    return r;
}
static LPVOID WINAPI DxHeapAlloc(HANDLE h, DWORD f, SIZE_T n)
{
    if (h == g_procHeap) if (void* r = LowAlloc(n, (f & HEAP_ZERO_MEMORY) != 0)) return r;
    if (h == g_procHeap) g_highAllocs++;
    return g_haOrig(h, f, n);
}
static BOOL WINAPI DxHeapFree(HANDLE h, DWORD f, LPVOID p)
{
    if (p && LowFree(p)) return TRUE;
    return g_hfOrig(h, f, p);
}

// ---- VirtualAlloc reservations and file views ----
static LPVOID WINAPI DxVAlloc(LPVOID a, SIZE_T sz, DWORD type, DWORD prot)
{
    if (!a && (type & MEM_RESERVE))
        if (BYTE* s = PoolTake(sz))
        {
            if (type & MEM_COMMIT) VirtualAlloc(s, sz, MEM_COMMIT, prot);
            g_lowAllocs++;
            return s;
        }
    return g_vaOrig(a, sz, type, prot);
}
static BOOL WINAPI DxVFree(LPVOID p, SIZE_T sz, DWORD type)
{
    if (InPool(p) && (type & MEM_RELEASE)) { if (PoolGive(p)) return TRUE; SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    return g_vfOrig(p, sz, type);
}
static LPVOID WINAPI DxMap(HANDLE h, DWORD acc, DWORD hi, DWORD lo, SIZE_T sz)
{
    LPVOID r = g_mvOrig(h, acc, hi, lo, sz);
    if (r && (DWORD)r >= 0x80000000u && (acc == FILE_MAP_READ || acc == FILE_MAP_COPY))
    {
        MEMORY_BASIC_INFORMATION mi;
        SIZE_T n = sz ? sz : (VirtualQuery(r, &mi, sizeof mi) ? mi.RegionSize : 0);
        if (void* s = n ? PoolAllocCommitted(n) : 0) { memcpy(s, r, n); g_umOrig(r); g_mapCopied++; return s; }
    }
    return r;
}
static BOOL WINAPI DxUnmap(LPCVOID p)
{
    if (InPool(p)) return PoolGive(p);
    return g_umOrig(p);
}

// ---- effect loads: count failures, summary every 100 ----
// fxcache (default 1): the engine loads the same .fx file many times (one effect per object). The first load of a
// file (+ its macros and flags) is compiled once into effect bytecode (D3DXCreateEffectCompilerFromFile +
// CompileEffect); that load and every repeat create the effect from the bytecode with D3DXCreateEffect - no HLSL
// compile. Any failure falls back to the engine's own D3DXCreateEffectFromFileA.
static int g_fxCache = 1;
typedef HRESULT (WINAPI* PFxCompiler)(LPCSTR, const void*, void*, DWORD, void**, void**);
typedef HRESULT (WINAPI* PFxCreate)(void*, const void*, UINT, const void*, void*, DWORD, void*, void**, void**);
static PFxCompiler g_fxCompiler; static PFxCreate g_fxCreate;
struct FxBin { DWORD h; char key[400]; void* buf; };
static FxBin g_fxBin[256]; static int g_fxBinN;
static bool FxKey(LPCSTR file, const void* defs, DWORD flags, void* pool, char* key, int n)
{
    int k = _snprintf(key, n, "%s|%X|%p", file, flags, pool);
    for (const char* const* d = (const char* const*)defs; d && d[0] && k > 0 && k < n; d += 2)
        k += _snprintf(key + k, n - k, "|%s=%s", d[0], d[1] ? d[1] : "");
    if (k <= 0 || k >= n) return false;
    for (char* p = key; *p; p++) *p = (char)tolower((BYTE)*p);
    return true;
}
static HRESULT FxCachedLoad(void* dev, LPCSTR file, const void* defs, void* inc, DWORD flags, void* pool, void** eff, void** err)
{
    char key[400];
    if (!g_fxCache || !g_fxCompiler || !g_fxCreate || !file || !eff || !FxKey(file, defs, flags, pool, key, sizeof key))
        return g_fxOrig(dev, file, defs, inc, flags, pool, eff, err);
    DWORD h = 2166136261u; for (const char* p = key; *p; p++) h = (h ^ (BYTE)*p) * 16777619u;
    void* buf = 0;
    for (int i = 0; i < g_fxBinN; i++) if (g_fxBin[i].h == h && !strcmp(g_fxBin[i].key, key)) { buf = g_fxBin[i].buf; break; }
    bool made = false;
    if (!buf && g_fxBinN < 256)
    {
        void* comp = 0; void* cerr = 0;
        if (g_fxCompiler(file, defs, inc, flags, &comp, &cerr) == S_OK && comp)
        {
            void** vt = *(void***)comp;   // ID3DXEffectCompiler::CompileEffect = slot 59
            if (((HRESULT (WINAPI*)(void*, DWORD, void**, void**))vt[59])(comp, flags, &buf, 0) != S_OK) buf = 0;
            ((IUnknown*)comp)->Release();
        }
        if (cerr) ((IUnknown*)cerr)->Release();
        if (buf) { FxBin& b = g_fxBin[g_fxBinN++]; b.h = h; strcpy(b.key, key); b.buf = buf; made = true; g_fxBinMade++; }
    }
    if (buf)
    {
        void** bvt = *(void***)buf;   // ID3DXBuffer: GetBufferPointer 3, GetBufferSize 4
        const void* data = ((void* (WINAPI*)(void*))bvt[3])(buf); DWORD size = ((DWORD (WINAPI*)(void*))bvt[4])(buf);
        HRESULT hr = g_fxCreate(dev, data, size, defs, inc, flags, pool, eff, err);
        if (hr == S_OK && *eff) { if (!made) g_fxBinHits++; return hr; }
        g_fxBinFail++;
        if (g_fxBinFail <= 3) Log("fx: created from bytecode failed (%08X), compiling as usual: %s", hr, file);
        if (err && *err) { ((IUnknown*)*err)->Release(); *err = 0; }
    }
    return g_fxOrig(dev, file, defs, inc, flags, pool, eff, err);
}
static HRESULT WINAPI FxFromFileHook(void* dev, LPCSTR file, const void* defs, void* inc, DWORD flags, void* pool, void** eff, void** err)
{
    LARGE_INTEGER t0, t1, qf; QueryPerformanceCounter(&t0);
    ShMapInstall(dev); SsInstall(dev); ShFxBegin(file);
    HRESULT hr = FxCachedLoad(dev, file, defs, inc, flags, pool, eff, err);
    g_shFx = -1;
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&qf);
    LONG n = ++g_fxN;
    {
        double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / qf.QuadPart;
        if (g_frameTotal == 0) { g_fxLoadMs += ms; if (ms > g_fxMaxMs) { g_fxMaxMs = ms; _snprintf(g_fxMaxName, sizeof g_fxMaxName, "%s", file ? file : "?"); } }
        if (file && g_frameTotal == 0)
        {
            DWORD h = 2166136261u; for (const char* p = file; *p; p++) h = (h ^ (BYTE)tolower(*p)) * 16777619u;
            int k = 0; while (k < g_fxSeenN && g_fxSeen[k] != h) k++;
            if (k == g_fxSeenN && g_fxSeenN < 1024) g_fxSeen[g_fxSeenN++] = h; else if (k < g_fxSeenN) { g_fxRepeat++; g_fxRepeatMs += ms; }
        }
    }
    // during play (not level load): every effect load is a shader compile on the main thread - log it with its cost
    if (g_frameTotal > 300) Log("fx: loaded during play: %s -> hr %08X, %.1f ms", file ? file : "(null)", hr, (t1.QuadPart - t0.QuadPart) * 1000.0 / qf.QuadPart);
    if (hr == E_OUTOFMEMORY) g_fxFail++;
    if (g_fxLog || (hr == E_OUTOFMEMORY && g_fxFail <= 3))
        Log("fx: %s -> hr %08X", file ? file : "(null)", hr);
    if (n % 100 == 0 || (hr == E_OUTOFMEMORY && g_fxFail == 1))
        Log("d3dx: %d effects (%d out of memory) | blocks below 2 GB %d, fell back to normal %d, views copied %d | pool %u/%u MB peak, heap %u MB",
            n, g_fxFail, g_lowAllocs, g_highAllocs, g_mapCopied, (g_poolPeak * kGran) >> 20, (g_poolGran * kGran) >> 20, (unsigned)(g_heapSize >> 20));
    return hr;
}

static void DxLowInstall(BYTE* engine)
{
    HookIat(engine, "d3dx9_31.dll", "D3DXCreateEffectFromFileA", (void*)FxFromFileHook, (void**)&g_fxOrig);
    if (HMODULE dxm = GetModuleHandleA("d3dx9_31.dll"))
    {
        g_fxCompiler = (PFxCompiler)GetProcAddress(dxm, "D3DXCreateEffectCompilerFromFileA");
        g_fxCreate = (PFxCreate)GetProcAddress(dxm, "D3DXCreateEffect");
    }
    HMODULE dx = GetModuleHandleA("d3dx9_31.dll");
    if (!dx) { Log("d3dx: d3dx9_31.dll not loaded"); return; }
    LowVaReport("at dll load");
    g_procHeap = GetProcessHeap();
    InitializeCriticalSection(&g_poolCs);
    if (g_dxPoolMB > 0)
    {
        SIZE_T sz = (SIZE_T)g_dxPoolMB << 20;
        if ((g_pool = ReserveLow(sz)) != 0)
        {
            g_poolGran = (DWORD)(sz / kGran);
            g_slotLen = (WORD*)calloc(g_poolGran, sizeof(WORD));
            g_used = (BYTE*)calloc(g_poolGran, 1);
        }
    }
    if (g_dxHeapMB > 0)
    {
        PRtlCreateHeap rch = (PRtlCreateHeap)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlCreateHeap");
        SIZE_T sz = (SIZE_T)g_dxHeapMB << 20;
        BYTE* base = rch ? ReserveLow(sz) : 0;
        if (base)
        {
            g_lowHeap = rch(0, base, sz, 0x10000, 0, 0);               // fixed-size heap on our low region, serialized
            if (g_lowHeap) { g_heapBase = base; g_heapSize = sz; }
            else VirtualFree(base, 0, MEM_RELEASE);
        }
    }
    Log("d3dx: low memory for d3dx9_31: heap %u MB at %p, pool %u MB at %p",
        (unsigned)(g_heapSize >> 20), g_heapBase, (unsigned)((g_poolGran * kGran) >> 20), g_pool);
    if (!g_lowHeap && !g_pool) return;

    // d3dx keeps calling these after DBPro FreeLibrary()s the plugins at exit: never unload this DLL
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&DxFree, &self);

    // release functions first, so a low block never reaches an original release function
    HookIat((BYTE*)dx, "msvcrt.dll", "free", (void*)DxFree, (void**)&g_freeOrig);
    HookIat((BYTE*)dx, "msvcrt.dll", "??3@YAXPAX@Z", (void*)DxDelete, (void**)&g_deleteOrig);
    HookIat((BYTE*)dx, "KERNEL32.dll", "HeapFree", (void*)DxHeapFree, (void**)&g_hfOrig);
    HookIat((BYTE*)dx, "KERNEL32.dll", "VirtualFree", (void*)DxVFree, (void**)&g_vfOrig);
    HookIat((BYTE*)dx, "KERNEL32.dll", "UnmapViewOfFile", (void*)DxUnmap, (void**)&g_umOrig);
    if (!g_freeOrig || !g_deleteOrig || !g_hfOrig || !g_vfOrig || !g_umOrig) { Log("d3dx: release imports missing, allocations left as they are"); return; }
    HookIat((BYTE*)dx, "msvcrt.dll", "realloc", (void*)DxRealloc, (void**)&g_reallocOrig);
    HookIat((BYTE*)dx, "msvcrt.dll", "malloc", (void*)DxMalloc, (void**)&g_mallocOrig);
    HookIat((BYTE*)dx, "msvcrt.dll", "calloc", (void*)DxCalloc, (void**)&g_callocOrig);
    HookIat((BYTE*)dx, "msvcrt.dll", "??2@YAPAXI@Z", (void*)DxNew, (void**)&g_newOrig);
    HookIat((BYTE*)dx, "KERNEL32.dll", "HeapAlloc", (void*)DxHeapAlloc, (void**)&g_haOrig);
    HookIat((BYTE*)dx, "KERNEL32.dll", "VirtualAlloc", (void*)DxVAlloc, (void**)&g_vaOrig);
    HookIat((BYTE*)dx, "KERNEL32.dll", "MapViewOfFile", (void*)DxMap, (void**)&g_mvOrig);
}
