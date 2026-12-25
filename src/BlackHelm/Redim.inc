// dimfast (default 1): when something new appears during play, the script makes seven arrays of 17000 elements one longer, up to five times in a
// frame. ReDimCore (dbprocore) creates the array anew and carries the elements over one memcpy at a time inside nine nested loops: together 10-15 ms
// in one frame. For arrays of one dimension the same is done here with a plain loop; creating and deleting stay with the engine.
// 2 = every second call goes to the original, times are compared and the copied elements checked.
typedef DWORD (__cdecl* RdFn)(DWORD old, DWORD type, DWORD n, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
struct RdHead { DWORD dim[10], count, itemSize, itemType, p; };                    // 0x38 bytes in front of the table of element pointers
static_assert(sizeof(RdHead) == 0x38 && offsetof(RdHead, count) == 0x28, "array layout");
static RdFn g_rdOrig = 0, g_rdDim = 0; static void (__cdecl* g_rdDelete)(DWORD) = 0; static BYTE* g_rdFn = 0; static int g_dimFast = 1;
static const BYTE kRdHead[9] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x08, 0x01, 0, 0 }; // push ebp | mov ebp,esp | sub esp,108

static DWORD RdRun(DWORD old, DWORD type, DWORD n, DWORD* copied)
{
    const RdHead* o = (const RdHead*)(old - sizeof(RdHead)); DWORD sz = o->itemSize;
    DWORD res = g_rdDim(old, type, n, 0, 0, 0, 0, 0, 0, 0, 0); if (!res) return 0;
    const RdHead* h = (const RdHead*)(res - sizeof(RdHead)); DWORD c = o->dim[0] < n + 1 ? o->dim[0] : n + 1; if (!c) c = 1;
    if (!o->count || !h->count) c = 0;
    void** from = (void**)old; void** to = (void**)res;
    if (sz == 4) for (DWORD i = 0; i < c; i++) *(DWORD*)to[i] = *(const DWORD*)from[i];
    else for (DWORD i = 0; i < c; i++) memcpy(to[i], from[i], sz);
    *copied = c;
    return res;
}
static DWORD __cdecl RdHook(DWORD old, DWORD type, DWORD n, DWORD d1, DWORD d2, DWORD d3, DWORD d4, DWORD d5, DWORD d6, DWORD d7, DWORD d8)
{
    if (!g_optOn) return g_rdOrig(old, type, n, d1, d2, d3, d4, d5, d6, d7, d8);
    const RdHead* o = (const RdHead*)(old - sizeof(RdHead));
    bool plain = !(d1 | d2 | d3 | d4 | d5 | d6 | d7 | d8) && o->itemSize && o->itemSize <= 0xFA000 && o->itemSize == type >> 12 && o->itemType == (type & 0xFFF);
    if (plain) for (int i = 1; i < 9; i++) if (o->dim[i] && o->dim[i] != o->dim[0]) plain = false;                                 // the old one has more dimensions
    if (g_dimFast != 2 && !plain) return g_rdOrig(old, type, n, d1, d2, d3, d4, d5, d6, d7, d8);
    static DWORD turn = 0; static double t[2]; static DWORD calls[2], bad = 0, checked = 0, last = 0; bool fast = plain && (g_dimFast != 2 || (turn++ & 1));
    if (!fast)
    {
        LARGE_INTEGER a, b; QueryPerformanceCounter(&a); DWORD big = o->count > 1000; DWORD r = g_rdOrig(old, type, n, d1, d2, d3, d4, d5, d6, d7, d8); QueryPerformanceCounter(&b);
        if (big && plain) { t[0] += (double)(b.QuadPart - a.QuadPart); calls[0]++; }
        return r;
    }
    DWORD c = 0;
    if (g_dimFast != 2) { DWORD r = RdRun(old, type, n, &c); if (r) g_rdDelete(old); return r; }
    LARGE_INTEGER a, b, e, f, fr; QueryPerformanceCounter(&a); DWORD r = RdRun(old, type, n, &c); QueryPerformanceCounter(&b); if (!r) return 0;
    for (DWORD i = 0; i < c; i++) { checked++; if (memcmp(((void**)r)[i], ((void**)old)[i], o->itemSize)) bad++; }
    bool big = o->count > 1000; QueryPerformanceCounter(&e); g_rdDelete(old); QueryPerformanceCounter(&f);
    if (big) { t[1] += (double)(b.QuadPart - a.QuadPart + f.QuadPart - e.QuadPart); calls[1]++; }
    if (big && GetTickCount() - last > 3000)
    {
        last = GetTickCount(); QueryPerformanceFrequency(&fr); double k = 1e3 / fr.QuadPart;
        Log("redim: big arrays: engine %u calls, %.3f ms each | new %u calls, %.3f ms each | elements checked %u, different %u", calls[0], calls[0] ? t[0] * k / calls[0] : 0, calls[1], t[1] * k / calls[1], checked, bad);
    }
    return r;
}
static void RedimInstall()
{
    if (!g_dimFast) return;
    HMODULE m = GetModuleHandleA("dbprocore.dll"); BYTE* f = m ? (BYTE*)GetProcAddress(m, "?ReDimCore@@YAKKKKKKKKKKKK@Z") : 0;
    if (m) { g_rdDim = (RdFn)GetProcAddress(m, "?DimCore@@YAKKKKKKKKKKKK@Z"); g_rdDelete = (void (__cdecl*)(DWORD))GetProcAddress(m, "?DeleteArray@@YAXK@Z"); }
    BYTE* t = f && g_rdDim && g_rdDelete && !memcmp(f, kRdHead, 9) ? (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE) : 0;
    if (!t) { Log("redim: function not as expected, left as is"); return; }
    memcpy(t, f, 9); t[9] = 0xE9; *(int*)(t + 10) = (int)(f + 9 - (t + 14)); g_rdOrig = (RdFn)t; g_rdFn = f;
    BYTE p[9]; memset(p, 0x90, 9); p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)RdHook - (f + 5)); WriteCode(f, p, 9);
    Log("redim: growing of arrays replaced%s", g_dimFast == 2 ? " (with check)" : "");
}
static void RedimRemove() { if (g_rdFn) WriteCode(g_rdFn, kRdHead, 9); }
