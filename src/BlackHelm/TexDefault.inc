// texdefault (default 1): the engine loads its textures in the MANAGED pool, for which dgVoodoo keeps a copy in system
// memory beside the driver's own. With texdefault=1 textures loaded from files are created in the DEFAULT pool instead.
// Such a texture cannot be locked, so LockRect / UnlockRect are answered here: the file is loaded again, with the same
// arguments, into a SYSTEMMEM texture, and that one is locked. After a write lock it is copied to the texture
// (UpdateTexture) and kept, as the file no longer holds the contents; after a read-only lock it is freed.
static int g_texDefault = 0;
struct TdefE { void* tex; void* sys; char path[MAX_PATH]; UINT w, h, mips; DWORD fmt, filt, mfilt, ck; int locks; bool written; };
static TdefE** g_td; static int g_tdN, g_tdCap; static void* g_tdDev; static void* g_tdVt;
static CRITICAL_SECTION g_tdCs;
static LONG g_tdMade, g_tdFell, g_tdRead, g_tdWrite, g_tdLockFail, g_tdFreed;
typedef HRESULT (__stdcall* TdLockFn)(void*, UINT, void*, const RECT*, DWORD); typedef HRESULT (__stdcall* TdUnlockFn)(void*, UINT);
typedef ULONG (__stdcall* TdRelFn)(void*); typedef HRESULT (__stdcall* TdResetFn)(void*, void*); typedef HRESULT (__stdcall* TdUpdFn)(void*, void*, void*);
static TdLockFn g_tdLock; static TdUnlockFn g_tdUnlock; static TdRelFn g_tdRel; static TdResetFn g_tdReset;
static int TdFind(void* t) { for (int i = 0; i < g_tdN; i++) if (g_td[i]->tex == t) return i; return -1; }
static void TdDrop(int i)
{
    TdefE* e = g_td[i]; g_td[i] = g_td[--g_tdN];
    if (e->sys) g_tdRel(e->sys);
    free(e);
}
static HRESULT __stdcall TdLockHook(void* t, UINT lv, void* lr, const RECT* rc, DWORD fl)
{
    EnterCriticalSection(&g_tdCs);
    int i = TdFind(t); HRESULT r;
    if (i < 0) { LeaveCriticalSection(&g_tdCs); return g_tdLock(t, lv, lr, rc, fl); }
    TdefE* e = g_td[i]; r = S_OK;
    if (!e->sys)
    {
        r = g_texFileOrig(g_tdDev, e->path, e->w, e->h, e->mips, 0, e->fmt, 2 /* SYSTEMMEM */, e->filt, e->mfilt, e->ck, 0, 0, &e->sys);
        if (r != S_OK) e->sys = 0;
    }
    if (e->sys) r = g_tdLock(e->sys, lv, lr, rc, fl);
    bool wr = !(fl & 0x10 /* READONLY */);
    if (r == S_OK) { e->locks++; if (wr) { e->written = true; g_tdWrite++; } else g_tdRead++; } else g_tdLockFail++;
    LONG n = g_tdRead + g_tdWrite + g_tdLockFail;
    if (r != S_OK ? n <= 200 : wr || (g_texLog && n <= 40)) Log("texdefault: lock level %u flags %X -> %08X from %p: %s", lv, fl, r, _ReturnAddress(), e->path);
    LeaveCriticalSection(&g_tdCs);
    return r;
}
static HRESULT __stdcall TdUnlockHook(void* t, UINT lv)
{
    EnterCriticalSection(&g_tdCs);
    int i = TdFind(t);
    if (i < 0 || !g_td[i]->sys) { LeaveCriticalSection(&g_tdCs); return g_tdUnlock(t, lv); }
    TdefE* e = g_td[i]; HRESULT r = g_tdUnlock(e->sys, lv);
    if (r == S_OK && e->locks > 0 && --e->locks == 0)
    {
        if (e->written) { HRESULT u = ((TdUpdFn)(*(void***)g_tdDev)[31])(g_tdDev, e->sys, t); if (u != S_OK) Log("texdefault: UpdateTexture %08X: %s", u, e->path); }
        else { g_tdRel(e->sys); e->sys = 0; }
    }
    LeaveCriticalSection(&g_tdCs);
    return r;
}
static ULONG __stdcall TdRelHook(void* t)
{
    EnterCriticalSection(&g_tdCs);   // held over the release: the address may be handed out again at once
    ULONG n = g_tdRel(t);
    if (!n) { int i = TdFind(t); if (i >= 0) { TdDrop(i); g_tdFreed++; } }
    LeaveCriticalSection(&g_tdCs);
    return n;
}
static HRESULT __stdcall TdResetHook(void* dev, void* pp)
{
    HRESULT r = g_tdReset(dev, pp);
    Log("texdefault: device Reset -> %08X (%d DEFAULT textures alive)", r, g_tdN);
    return r;
}
// the load itself; pool: what the engine asked for
static HRESULT WINAPI TdLoad(void* dev, LPCSTR file, UINT w, UINT h, UINT mips, DWORD usage, DWORD fmt, DWORD pool, DWORD filt, DWORD mfilt, DWORD ck, void* info, void* pal, void** out)
{
    char full[MAX_PATH];
    if (!g_texDefault || pool != 1 || usage || pal || !file || !out || !GetFullPathNameA(file, MAX_PATH, full, 0)) return g_texFileOrig(dev, file, w, h, mips, usage, fmt, pool, filt, mfilt, ck, info, pal, out);
    if (!g_tdDev)
    {
        InitializeCriticalSection(&g_tdCs); g_tdDev = dev;
        g_tdReset = (TdResetFn)OvPatch(*(void***)dev, 16, (void*)TdResetHook);
        // a lost full-screen device of the system's Direct3D 9 is Reset only after every DEFAULT texture is released, which
        // the engine would not do; a windowed device is not lost by switching away, and dgVoodoo runs over Direct3D 11
        DWORD pp[14] = { 0 }; void* sc = 0; char sys[MAX_PATH], me[MAX_PATH] = "";
        bool known = ((HRESULT (__stdcall*)(void*, UINT, void**))(*(void***)dev)[14])(dev, 0, &sc) == S_OK && sc;   // GetSwapChain
        if (known) { known = ((HRESULT (__stdcall*)(void*, void*))(*(void***)sc)[9])(sc, pp) == S_OK; ((IUnknown*)sc)->Release(); }   // GetPresentParameters
        HMODULE d9 = 0; GetModuleHandleExA(6, (LPCSTR)(*(void***)dev)[0], &d9); if (d9) GetModuleFileNameA(d9, me, MAX_PATH);
        UINT n = GetSystemWindowsDirectoryA(sys, MAX_PATH); bool own = me[0] && _strnicmp(me, sys, n) != 0, windowed = known && pp[8];
        if (!own && !windowed) g_texDefault = 0;
        Log("texdefault: %s - device %ux%u %s, made by %s; Reset hooked %d", g_texDefault ? "on" : "OFF (full-screen device of the system Direct3D 9)", pp[0], pp[1], !known ? "(mode unknown)" : windowed ? "windowed" : "full screen", me, g_tdReset != 0);
    }
    if (dev != g_tdDev || !g_texDefault) return g_texFileOrig(dev, file, w, h, mips, usage, fmt, pool, filt, mfilt, ck, info, pal, out);
    HRESULT r = g_texFileOrig(dev, file, w, h, mips, 0, fmt, 0 /* DEFAULT */, filt, mfilt, ck, info, 0, out);
    if (r != S_OK && GetFileAttributesA(full) == INVALID_FILE_ATTRIBUTES) return r;   // the engine tries several names: no such file is no such file
    if (r != S_OK || !*out) { if (++g_tdFell <= 20) Log("texdefault: %08X in the DEFAULT pool, loaded as before: %s", r, file); return g_texFileOrig(dev, file, w, h, mips, usage, fmt, pool, filt, mfilt, ck, info, pal, out); }
    void** vt = *(void***)*out;
    if (!g_tdVt)
    {
        g_tdLock = (TdLockFn)vt[19]; g_tdUnlock = (TdUnlockFn)vt[20]; g_tdRel = (TdRelFn)vt[2]; g_tdVt = vt;
        OvPatch(vt, 2, (void*)TdRelHook); OvPatch(vt, 19, (void*)TdLockHook); OvPatch(vt, 20, (void*)TdUnlockHook);
    }
    TdefE* e = vt == g_tdVt ? (TdefE*)calloc(1, sizeof(TdefE)) : 0;
    EnterCriticalSection(&g_tdCs);
    if (e && g_tdN == g_tdCap) { int c = g_tdCap ? g_tdCap * 2 : 512; TdefE** p = (TdefE**)realloc(g_td, c * sizeof(TdefE*)); if (p) { g_td = p; g_tdCap = c; } }
    bool ok = e && g_tdN < g_tdCap;
    if (ok) { e->tex = *out; strcpy(e->path, full); e->w = w; e->h = h; e->mips = mips; e->fmt = fmt; e->filt = filt; e->mfilt = mfilt; e->ck = ck; g_td[g_tdN++] = e; g_tdMade++; }
    LeaveCriticalSection(&g_tdCs);
    if (!ok) { free(e); ((IUnknown*)*out)->Release(); return g_texFileOrig(dev, file, w, h, mips, usage, fmt, pool, filt, mfilt, ck, info, pal, out); }
    return r;
}
static void TdReport(const char* why) { if (g_tdDev) Log("texdefault %s: %d textures without the system copy (%d alive, %d freed), %d loaded as before; locks: %d read, %d write, %d failed", why, g_tdMade, g_tdN, g_tdFreed, g_tdFell, g_tdRead, g_tdWrite, g_tdLockFail); }
