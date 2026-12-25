// Render.inc - work the 3D engine does per object in Sync.
//
// DrawObject (DBProBasic3DDebug+0x3F65, thiscall, arg sObject*, ret 4) is called from 5 draw loops. It first
// computes the object's world matrix (CalcObjectWorld) and only then checks sObject+0x488 (visible flag set by
// "hide object"/"show object"). hidden (ini "skiphidden", default 0): for hidden objects return 1 at once, as the
// original does right after CalcObjectWorld.

static int g_effCache = 1;
static const DWORD RVA_DRAWOBJ = 0x3F65;
static const DWORD kDrawSites[5] = { 0x73D0, 0x75B9, 0x79FC, 0x7AFB, 0x7C11 };
static DWORD g_drawObjOrig = 0;
static int g_skipHidden = 0;
static volatile LONG g_doCalls[5], g_doHidden[5];

static LONGLONG g_doTicks[5], g_doHiddenTicks[5];   // main thread only
typedef char (__fastcall* DrawObjFn)(void* self, void* edx, BYTE* obj);
static int g_camFx = 0; static bool g_cfBuild = false; static bool CfReady(); static bool CfDrawBegin(BYTE* obj); static void CfDrawEnd(); static void CfBefore(); static void CfAfter(); static bool g_cfLogOn(); static int g_cmN = 0;   // Camera.inc
static char DrawObjCall(void* self, void* edx, BYTE* obj)
{
    bool gun = g_cmN && CfDrawBegin(obj); char r = ((DrawObjFn)g_drawObjOrig)(self, edx, obj); if (gun) CfDrawEnd(); return r;
}
template <int I> static char __fastcall DrawObjWrap(void* self, void* edx, BYTE* obj)
{
    if (!obj) return ((DrawObjFn)g_drawObjOrig)(self, edx, obj);
    bool hidden = obj[0x488] == 0;
    if (g_capState == 2 && !hidden) { void* prev = g_capObj; g_capObj = obj; char r = DrawObjCall(self, edx, obj); g_capObj = prev; return r; }
    if (!g_diag) { if (hidden && g_skipHidden && g_optOn) return 1; return hidden ? ((DrawObjFn)g_drawObjOrig)(self, edx, obj) : DrawObjCall(self, edx, obj); }
    g_doCalls[I]++;
    if (hidden) { g_doHidden[I]++; if (g_skipHidden && g_optOn) return 1; }
    if (!hidden) DrawnMark(obj);
    LARGE_INTEGER a, b; QueryPerformanceCounter(&a);
    g_drawCtx++;
    char r = DrawObjCall(self, edx, obj);
    g_drawCtx--;
    QueryPerformanceCounter(&b);
    g_doTicks[I] += b.QuadPart - a.QuadPart;
    if (hidden) g_doHiddenTicks[I] += b.QuadPart - a.QuadPart;
    return r;
}
// last frame an object reached DrawObject while shown (open-addressing map by pointer)
static BYTE* g_dmKey[4096]; static LONG g_dmFrame[4096];
static void DrawnMark(BYTE* o)
{
    DWORD h = ((DWORD)o >> 4) * 2654435761u >> 20;
    for (int i = 0; i < 4096; i++, h = (h + 1) & 4095)
        if (g_dmKey[h] == o || !g_dmKey[h]) { g_dmKey[h] = o; g_dmFrame[h] = g_frameTotal; return; }
}
static LONG DrawnFrame(BYTE* o)
{
    DWORD h = ((DWORD)o >> 4) * 2654435761u >> 20;
    for (int i = 0; i < 4096; i++, h = (h + 1) & 4095)
    { if (g_dmKey[h] == o) return g_dmFrame[h]; if (!g_dmKey[h]) return -1000; }
    return -1000;
}

static int ObjIdOf(void* o)
{
    int n = *(int*)(g_base + 0xBBBFC); int* ids = *(int**)(g_base + 0xBBBF8); BYTE** objs = *(BYTE***)(g_base + 0xBBC00);
    for (int q = 0; q < n && ids && objs; q++) if (objs[ids[q]] == o) return ids[q];
    return -1;
}
static void* const kDrawThunks[5] = { (void*)DrawObjWrap<0>, (void*)DrawObjWrap<1>, (void*)DrawObjWrap<2>, (void*)DrawObjWrap<3>, (void*)DrawObjWrap<4> };
static bool g_drawHooked[5];

// UpdateObjectAnimation (+0x1FDD7, cdecl sObject*) from the animation pass (+0x23E1) at +0x24AE and +0x24BF
static const DWORD RVA_ANIM = 0x1FDD7;
static const DWORD kAnimSites[2] = { 0x24AE, 0x24BF };
static DWORD g_animOrig = 0;
static bool g_animHooked[2];
static LONG g_anCalls, g_anOff; static LONGLONG g_anTicks, g_anOffTicks;
struct AnObj { BYTE* o; LONG n; LONGLONG t; int id, meshes; bool playing, moved; };
static AnObj g_anObj[512]; static int g_anObjN; static LONG g_anPlay; static LONGLONG g_anPlayT;
static LONG g_anByCam[33]; static LONGLONG g_anTByCam[33];
// animonce (ini, default 1): the animation pass runs once per render camera, so an object seen by camera 0 (the
// post-processing image) and camera 3 (the back buffer) - the player's weapon - gets its bones rebuilt twice per
// frame with the same animation frame. Skip the second UpdateObjectAnimation when the object was already updated
// in this frame and its frame value (+0x4D8) is unchanged.
static int g_animOnce = 1;
static BYTE* g_aoKey[1024]; static LONG g_aoFrame[1024]; static float g_aoVal[1024];
static LONG g_aoSkips;
static bool AnimAlreadyDone(BYTE* obj)
{
    float v = *(float*)(obj + 0x4D8);
    DWORD h = ((DWORD)obj >> 4) * 2654435761u >> 22;
    for (int i = 0; i < 1024; i++, h = (h + 1) & 1023)
    {
        if (g_aoKey[h] == obj)
        {
            if (g_aoFrame[h] == g_frameTotal && g_aoVal[h] == v) return true;
            g_aoFrame[h] = g_frameTotal; g_aoVal[h] = v; return false;
        }
        if (!g_aoKey[h]) { g_aoKey[h] = obj; g_aoFrame[h] = g_frameTotal; g_aoVal[h] = v; return false; }
    }
    return false;
}
static void __cdecl AnimWrap(BYTE* obj)
{
    if (g_animOnce && g_optOn && obj && AnimAlreadyDone(obj)) { g_aoSkips++; return; }
    if (!g_diag) { ((void (__cdecl*)(BYTE*))g_animOrig)(obj); return; }
    bool off = obj && g_frameTotal - DrawnFrame(obj) > 2;
    bool playing = obj && ((*(DWORD*)(obj + 0x14) && *(float*)(obj + 0x4EC) != 0.0f) || obj[0x4D6]);
    bool moved = obj && *(float*)(obj + 0x4D8) != *(float*)(obj + 0x4DC);
    LARGE_INTEGER a, b; QueryPerformanceCounter(&a);
    ((void (__cdecl*)(BYTE*))g_animOrig)(obj);
    QueryPerformanceCounter(&b);
    if (playing) { g_anPlay++; g_anPlayT += b.QuadPart - a.QuadPart; }
    { int c = g_getRenderCam ? g_getRenderCam() : 32; if (c < 0 || c > 32) c = 32; g_anByCam[c]++; g_anTByCam[c] += b.QuadPart - a.QuadPart; }
    if (obj)
    {
        int i = 0; for (; i < g_anObjN; i++) if (g_anObj[i].o == obj) break;
        if (i == g_anObjN && i < 512) { g_anObj[i].o = obj; g_anObj[i].n = 0; g_anObj[i].t = 0; g_anObjN++; }
        if (i < 512) { AnObj& r = g_anObj[i]; r.n++; r.t += b.QuadPart - a.QuadPart; r.id = *(int*)obj; r.meshes = *(int*)obj; r.playing = playing; r.moved |= moved; }
    }
    g_anCalls++; g_anTicks += b.QuadPart - a.QuadPart;
    if (off) { g_anOff++; g_anOffTicks += b.QuadPart - a.QuadPart; }
}

static void SecvInstall(BYTE* base); static void SecvRemove(BYTE* base); static void SecvReport(LONG frames);
static void BenchInstall(); static void BenchRemove(); static void UniInstall(BYTE*); static void UniRemove(BYTE*); static void PpInstall(BYTE*); static void PpRemove(BYTE*); static void DmInstall(BYTE*); static void DmRemove(); static void DmReport(LONG); static void TsInstall(BYTE*); static void TsRemove(BYTE*); static void TsReport(LONG); static void TextInstall(); static void TextRemove(); static void TextReport(LONG);
static void RenderInstall(BYTE* base)
{
    BenchInstall();
    UniInstall(base);
    PpInstall(base);
    if (g_diag) { TextInstall(); TsInstall(base); }
    if (g_diag || g_fxNoSave || g_stateMgr || g_frOn) DmInstall(base);
    UsInstall(base);
    if (g_diag || g_effCache) SecvInstall(base);
    // DrawObject hook: needed for skiphidden or for the diag counters; animation timing only with diag=1
    if (!g_skipHidden && !g_diag && !g_animOnce && g_cfBuild) { Log("render: skip hidden objects off, no hooks"); return; }
    g_drawObjOrig = (DWORD)(base + RVA_DRAWOBJ);
    int ok = 0;
    for (int i = 0; i < 5; i++)
    {
        BYTE* at = base + kDrawSites[i];
        if (at[0] != 0xE8 || at + 5 + *(int*)(at + 1) != base + RVA_DRAWOBJ) continue;
        BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)kDrawThunks[i] - (at + 5));
        if (WriteCode(at, p, 5)) { g_drawHooked[i] = true; ok++; }
    }
    g_animOrig = (DWORD)(base + RVA_ANIM);
    for (int i = 0; i < 2 && (g_diag || g_animOnce); i++)
    {
        BYTE* at = base + kAnimSites[i];
        if (at[0] != 0xE8 || at + 5 + *(int*)(at + 1) != base + RVA_ANIM) continue;
        BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)AnimWrap - (at + 5));
        if (WriteCode(at, p, 5)) g_animHooked[i] = true;
    }
    Log("render: animation call sites hooked %d of 2", (int)g_animHooked[0] + (int)g_animHooked[1]);
    Log("render: DrawObject call sites hooked %d of 5, skip hidden objects %s", ok, g_skipHidden ? "ON" : "off");
}

static void RenderRemove(BYTE* base)
{
    BenchRemove();
    UniRemove(base);
    PpRemove(base);
    DmRemove();
    UsRemove(base);
    TsRemove(base);
    TextRemove();
    SecvRemove(base);
    for (int i = 0; i < 2; i++)
        if (g_animHooked[i])
        {
            BYTE* at = base + kAnimSites[i];
            BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)(base + RVA_ANIM - (at + 5));
            WriteCode(at, p, 5); g_animHooked[i] = false;
        }
    for (int i = 0; i < 5; i++)
        if (g_drawHooked[i])
        {
            BYTE* at = base + kDrawSites[i];
            BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)(base + RVA_DRAWOBJ - (at + 5));
            WriteCode(at, p, 5); g_drawHooked[i] = false;
        }
}

static LONG g_uniSkips, g_uniCalls;
static void RenderReport(double sec, LONG frames)
{
    if (!frames) return;
    Log("render: universe renders per frame %.2f, skipped (post camera) %.2f", (double)g_uniCalls / frames, (double)g_uniSkips / frames);
    if (HMODULE vm = GetModuleHandleA("DBProVectorsDebug.dll")) Log("render: vector lists: types %d, data %d", *(int*)((BYTE*)vm + 0x1C1F8 + 8), *(int*)((BYTE*)vm + 0x1C204 + 8));
    g_uniCalls = g_uniSkips = 0;
    DmReport(frames);
    UsReport(frames);
    TsReport(frames);
    char line[600]; int k = _snprintf(line, sizeof line, "render: DrawObject per frame by site:");
    for (int i = 0; i < 5; i++)
    {
        LARGE_INTEGER f; QueryPerformanceFrequency(&f);
        LONG c = InterlockedExchange(&g_doCalls[i], 0), h = InterlockedExchange(&g_doHidden[i], 0);
        double ms = g_doTicks[i] * 1000.0 / f.QuadPart / frames, hms = g_doHiddenTicks[i] * 1000.0 / f.QuadPart / frames;
        g_doTicks[i] = g_doHiddenTicks[i] = 0;
        if (c) k += _snprintf(line + k, sizeof line - k, " %X %.0f calls %.2f ms (hidden %.0f, %.2f ms);", kDrawSites[i], (double)c / frames, ms, (double)h / frames, hms);
    }
    Log("%s", line);
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    Log("render: animation per frame %.1f objects %.2f ms, of them not drawn in the last 2 frames %.1f objects %.2f ms",
        (double)g_anCalls / frames, g_anTicks * 1000.0 / f.QuadPart / frames, (double)g_anOff / frames, g_anOffTicks * 1000.0 / f.QuadPart / frames);
    if (g_anCalls)
    {
        LONG moved = 0; for (int i = 0; i < g_anObjN; i++) moved += g_anObj[i].moved;
        Log("render: animation: playing %.1f objects %.2f ms; distinct objects %d, with frame changing %ld",
            (double)g_anPlay / frames, g_anPlayT * 1000.0 / f.QuadPart / frames, g_anObjN, moved);
        char line[1400]; int k = _snprintf(line, sizeof line, "render: animation top objects:");
        for (int pass = 0; pass < 14; pass++)
        {
            int best = -1; for (int i = 0; i < g_anObjN; i++) if (g_anObj[i].n >= 0 && (best < 0 || g_anObj[i].t > g_anObj[best].t)) best = i;
            if (best < 0) break;
            AnObj& r = g_anObj[best];
            int oid = -1;
            { int n = *(int*)(g_base + 0xBBBFC); int* ids = *(int**)(g_base + 0xBBBF8); BYTE** objs = *(BYTE***)(g_base + 0xBBC00);
              for (int q = 0; q < n && ids && objs; q++) if (objs[ids[q]] == r.o) { oid = ids[q]; break; } }
            k += _snprintf(line + k, sizeof line - k, " obj %d: %d meshes, %.1f calls/frame, playing %d, frame moved %d, %.0f us;", oid, r.meshes, (double)r.n / frames, (int)r.playing, (int)r.moved, r.t * 1e6 / f.QuadPart / frames);
            r.n = -1;
        }
        Log("%s", line);
    }
    { char l2[400]; int k2 = _snprintf(l2, sizeof l2, "render: animation by render camera:");
      for (int c = 0; c < 33; c++) if (g_anByCam[c]) k2 += _snprintf(l2 + k2, sizeof l2 - k2, " cam %d: %.1f calls %.2f ms;", c, (double)g_anByCam[c] / frames, g_anTByCam[c] * 1000.0 / f.QuadPart / frames);
      k2 += _snprintf(l2 + k2, sizeof l2 - k2, " | skipped repeats %.1f", (double)g_aoSkips / frames); g_aoSkips = 0;
      Log("%s", l2); memset(g_anByCam, 0, sizeof g_anByCam); memset(g_anTByCam, 0, sizeof g_anTByCam); }
    g_anObjN = 0; g_anPlay = 0; g_anPlayT = 0;
    SecvReport(frames);
    TextReport(frames);
    g_anCalls = g_anOff = 0; g_anTicks = g_anOffTicks = 0;
}

// ---- SetEffectConstantV (+0xBA4A, cdecl effectId, char* name, vectorId): GetParameterByName by string every call ----
static const DWORD RVA_SECV = 0xBA4A;
static BYTE* g_secvTramp = 0;
static LONG g_secvN; static LONGLONG g_secvT;
struct SecvName { char s[48]; int eff; LONG n; };
static SecvName g_secvNames[64]; static int g_secvNameN;
typedef void (__cdecl* SecvFn)(int, const char*, int);
// effcache (ini, default 1): remember the parameter handle per (effect id, effect pointer, name) instead of
// GetParameterByName on every call, and skip SetVector when the value equals the one this function set last time.
// The whole cache is dropped once a second, so a reloaded effect or a parameter changed by another command is
// picked up within a second.
static BYTE* g_b3d = 0;
struct EcEnt { void* fx; int id; char name[36]; void* h; float v[4]; bool hasV; };
static EcEnt* g_fxc = 0; static const int kEc = 16384;
static DWORD g_ecTick = 0; static LONG g_ecSkip, g_ecSet, g_ecMiss;
typedef float* (__cdecl* GetVecFn)(float*, int);
static void __cdecl SecvFast(int eff, const char* name, int vec)
{
    // fast path only when this exact (effect, name) was already set through the original to the same value:
    // then the original would redo GetParameterByName twice, the engine's "user-set parameter" bookkeeping
    // (+0x1CEBC, idempotent after the first call) and SetVector with an unchanged value.
    if (!name || !g_fxc || (DWORD)(eff - 1) > 0xFFFE) { ((SecvFn)g_secvTramp)(eff, name, vec); return; }
    void** slot = *(void***)(g_b3d + 0x7B970 + eff * 4);
    void* wrap = slot ? *slot : 0;
    if (!wrap) { ((SecvFn)g_secvTramp)(eff, name, vec); return; }
    DWORD now = GetTickCount();
    if (now - g_ecTick > 1000) { memset(g_fxc, 0, sizeof(EcEnt) * kEc); g_ecTick = now; }
    float tmp[16]; float* v = (*(GetVecFn*)(g_b3d + 0xBBAB0))(tmp, vec);
    float val[4]; memcpy(val, v, 16);
    DWORD h = 2166136261u ^ (DWORD)eff ^ ((DWORD)wrap >> 4);
    for (const char* p = name; *p; p++) h = (h ^ (BYTE)*p) * 16777619u;
    for (int i = 0; i < 64; i++)
    {
        EcEnt& e = g_fxc[(h + i) & (kEc - 1)];
        if (e.fx == wrap && e.id == eff && !strncmp(e.name, name, 35))
        {
            if (!memcmp(e.v, val, 16)) { g_ecSkip++; return; }
            memcpy(e.v, val, 16); g_ecSet++;
            ((SecvFn)g_secvTramp)(eff, name, vec);
            return;
        }
        if (!e.fx)
        {
            if (strlen(name) <= 35) { e.fx = wrap; e.id = eff; lstrcpynA(e.name, name, 36); memcpy(e.v, val, 16); g_ecMiss++; }
            break;
        }
    }
    ((SecvFn)g_secvTramp)(eff, name, vec);
}
static void __cdecl SecvHook(int eff, const char* name, int vec)
{
    if (!g_diag) { if (g_optOn) SecvFast(eff, name, vec); else ((SecvFn)g_secvTramp)(eff, name, vec); return; }
    LARGE_INTEGER a, b; QueryPerformanceCounter(&a);
    if (g_effCache && g_optOn) SecvFast(eff, name, vec); else ((SecvFn)g_secvTramp)(eff, name, vec);
    QueryPerformanceCounter(&b);
    g_secvN++; g_secvT += b.QuadPart - a.QuadPart;
    if (name)
    {
        int i = 0;
        for (; i < g_secvNameN; i++) if (g_secvNames[i].eff == eff && !strncmp(g_secvNames[i].s, name, 47)) { g_secvNames[i].n++; break; }
        if (i == g_secvNameN && i < 64) { lstrcpynA(g_secvNames[i].s, name, 48); g_secvNames[i].eff = eff; g_secvNames[i].n = 1; g_secvNameN++; }
    }
}
static void SecvInstall(BYTE* base)
{
    static const BYTE kHead[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24 };
    BYTE* f = base + RVA_SECV;
    if (memcmp(f, kHead, 6)) { Log("render: SetEffectConstantV head differs, not hooked"); return; }
    g_secvTramp = (BYTE*)VirtualAlloc(0, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(g_secvTramp, kHead, 6); g_secvTramp[6] = 0xE9; *(int*)(g_secvTramp + 7) = (int)(f + 6 - (g_secvTramp + 11));
    BYTE p[6]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)SecvHook - (f + 5)); p[5] = 0x90;
    g_b3d = base;
    if (g_effCache) g_fxc = (EcEnt*)VirtualAlloc(0, sizeof(EcEnt) * kEc, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WriteCode(f, p, 6);
    Log("render: SetEffectConstantV hooked (cache %s, diag %d)", g_fxc ? "on" : "off", (int)g_diag);
}
static void SecvRemove(BYTE* base)
{
    static const BYTE kHead[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x24 };
    if (g_secvTramp) WriteCode(base + RVA_SECV, kHead, 6);
}
static void SecvReport(LONG frames)
{
    if (!g_secvTramp || frames <= 0) return;
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    char line[1200]; int k = _snprintf(line, sizeof line, "render: SetEffectConstantV per frame %.1f calls %.2f ms (cache: skipped same value %.0f, set %.0f, lookups %.0f) | effect:name calls/frame:",
        (double)g_secvN / frames, g_secvT * 1000.0 / f.QuadPart / frames, (double)g_ecSkip / frames, (double)g_ecSet / frames, (double)g_ecMiss / frames);
    g_ecSkip = g_ecSet = g_ecMiss = 0;
    for (int i = 0; i < g_secvNameN && i < 6; i++) k += _snprintf(line + k, sizeof line - k, " %d:%s %.1f;", g_secvNames[i].eff, g_secvNames[i].s, (double)g_secvNames[i].n / frames);
    Log("%s", line);
    g_secvN = 0; g_secvT = 0; for (int i = 0; i < g_secvNameN; i++) g_secvNames[i].n = 0;
}

// ---- benchcam (ini "benchcam=x,y,z", default off): before every Sync put camera 0 at that point and turn it
// 10 degrees per second, so a heavy view can be measured without walking there. Game logic still runs at the
// player's place; only the render is from the bench camera. Logs "bench: yaw N" once a second.
static float g_bench[4] = { 0, 0, 0, -1 }; static bool g_benchOn = false;
static BYTE* g_syncTramp = 0; static BYTE* g_syncFn = 0;
static DWORD g_benchT0 = 0, g_benchLast = 0;
typedef void (*PosCamFn)(int, float, float, float);
static PosCamFn g_posCam = 0, g_rotCam = 0;
// benchopen=e,x,y,z (test, with benchcam): every frame lift the portal block of entity e and hide the objects
// standing within 40 units of (x,y,z) - a door shown open without the player going there
float g_benchOpen[4] = { 0, 0, 0, 0 };
extern "C" __declspec(dllexport) void __cdecl BH_PortalBlock(DWORD e, DWORD xb, DWORD yb, DWORD zb, DWORD vb);
static void BenchOpenDoor()
{
    static DWORD (*px)(int) = 0, (*py)(int) = 0, (*pz)(int) = 0; static void (*hide)(int) = 0; static int logged = 0;
    if (!px) { HMODULE m = GetModuleHandleA("DBProBasic3DDebug.dll"); if (!m) return;
        px = (DWORD (*)(int))GetProcAddress(m, "?GetXPositionEx@@YAKH@Z"); py = (DWORD (*)(int))GetProcAddress(m, "?GetYPositionEx@@YAKH@Z");
        pz = (DWORD (*)(int))GetProcAddress(m, "?GetZPositionEx@@YAKH@Z"); hide = (void (*)(int))GetProcAddress(m, "?Hide@@YAXH@Z");
        if (!px || !py || !pz || !hide) { Log("bench: object exports not found"); g_benchOpen[0] = 0; return; } }
    BH_PortalBlock((DWORD)g_benchOpen[0], 0, 0, 0, 0);
    int n = *(int*)(g_base + 0xBBBFC); int* ids = *(int**)(g_base + 0xBBBF8); BYTE** objs = *(BYTE***)(g_base + 0xBBC00);
    static int (*ex)(int) = (int (*)(int))GetProcAddress(GetModuleHandleA("DBProBasic3DDebug.dll"), "?GetExist@@YAHH@Z");
    for (int id = 1; id < 100000 && ex && objs; id++)
    {
        if (!ex(id) || !objs[id]) continue;
        DWORD a = px(id), b = py(id), c = pz(id); float x, y, z; memcpy(&x, &a, 4); memcpy(&y, &b, 4); memcpy(&z, &c, 4);
        if (fabsf(x - g_benchOpen[1]) < 40 && fabsf(y - g_benchOpen[2]) < 80 && fabsf(z - g_benchOpen[3]) < 40)
        { if (objs[id][0x488]) { hide(id); if (logged < 20) { logged++; Log("bench: hid object %d at (%.0f %.0f %.0f)", id, x, y, z); } } }
    }
}
static void SyncHook()
{
    LARGE_INTEGER s0; QueryPerformanceCounter(&s0);
    if (g_benchOn)
    {
    DWORD now = GetTickCount();
    if (!g_benchT0) g_benchT0 = now;
    float yaw = g_bench[3] >= 0 ? g_bench[3] : (float)((now - g_benchT0) / 100 % 360);
    if (now - g_benchLast >= 1000) { g_benchLast = now; Log("bench: yaw %.0f", yaw); }
    g_posCam(0, g_bench[0], g_bench[1], g_bench[2]);
    g_rotCam(0, 0.0f, yaw, 0.0f);
    if (g_benchOpen[0] > 0) BenchOpenDoor();
    }
    if (CfReady() && !g_benchOn) { CfBefore(); if (g_cfLogOn()) { static LONGLONG t = 0; static int n = 0; LARGE_INTEGER e, f; QueryPerformanceCounter(&e); t += e.QuadPart - s0.QuadPart; if (++n == 1000) { QueryPerformanceFrequency(&f); Log("camera: %.1f us per frame before Sync", t * 1e3 / f.QuadPart); t = 0; n = 0; } } }
    ((void (*)())g_syncTramp)();
    if (g_cmN) CfAfter();
    LARGE_INTEGER s1; QueryPerformanceCounter(&s1); g_rSyncT += s1.QuadPart - s0.QuadPart;
}
static void BenchInstall()
{
    HMODULE core = GetModuleHandleA("dbprocore.dll"), cam = GetModuleHandleA("DBProCameraDebug.dll");
    if (!core || !cam) { Log("bench: modules not found"); return; }
    g_syncFn = (BYTE*)GetProcAddress(core, "?Sync@@YAXXZ");
    g_posCam = (PosCamFn)GetProcAddress(cam, "?Position@@YAXHMMM@Z");
    g_rotCam = (PosCamFn)GetProcAddress(cam, "?SetRotate@@YAXHMMM@Z");
    static const BYTE kHead[5] = { 0x55, 0x8B, 0xEC, 0x6A, 0x00 };
    if (!g_syncFn || memcmp(g_syncFn, kHead, 5) || (g_benchOn && (!g_posCam || !g_rotCam))) { Log("render: Sync/camera exports not as expected"); g_benchOn = false; return; }
    g_syncTramp = (BYTE*)VirtualAlloc(0, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(g_syncTramp, kHead, 5); g_syncTramp[5] = 0xE9; *(int*)(g_syncTramp + 6) = (int)(g_syncFn + 5 - (g_syncTramp + 10));
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)SyncHook - (g_syncFn + 5));
    WriteCode(g_syncFn, p, 5);
    if (g_benchOn) Log("bench: camera at %.0f %.0f %.0f, %s", g_bench[0], g_bench[1], g_bench[2], g_bench[3] >= 0 ? "fixed yaw" : "turning 10 deg/s");
    else Log("render: Sync timed");
}
static void BenchRemove()
{
    static const BYTE kHead[5] = { 0x55, 0x8B, 0xEC, 0x6A, 0x00 };
    if (g_syncTramp && g_syncFn) WriteCode(g_syncFn, kHead, 5);
}

// ---- diag: what the game prints with Text (DBProTextDebug ?Text@@YAXHHPAD@Z) - 2 draw calls per call ----
static BYTE* g_textTramp = 0; static BYTE* g_textFn = 0;
struct TxName { char s[40]; LONG n; };
static TxName g_tx[48]; static int g_txN; static LONG g_txCalls;
static void __cdecl TextHook(int x, int y, char* s)
{
    g_txCalls++;
    if (s)
    {
        int i = 0;
        for (; i < g_txN; i++) if (!strncmp(g_tx[i].s, s, 39)) { g_tx[i].n++; break; }
        if (i == g_txN && i < 48) { lstrcpynA(g_tx[i].s, s, 40); g_tx[i].n = 1; g_txN++; }
    }
    ((void (__cdecl*)(int, int, char*))g_textTramp)(x, y, s);
}
static void TextInstall()
{
    static const BYTE kHead[11] = { 0x55, 0x8D, 0x6C, 0x24, 0x94, 0x81, 0xEC, 0xA8, 0x00, 0x00, 0x00 };
    HMODULE m = GetModuleHandleA("DBProTextDebug.dll"); if (!m) return;
    g_textFn = (BYTE*)GetProcAddress(m, "?Text@@YAXHHPAD@Z");
    if (!g_textFn || memcmp(g_textFn, kHead, 11)) { Log("text: export not as expected"); g_textFn = 0; return; }
    g_textTramp = (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(g_textTramp, kHead, 11); g_textTramp[11] = 0xE9; *(int*)(g_textTramp + 12) = (int)(g_textFn + 11 - (g_textTramp + 16));
    BYTE p[11]; memset(p, 0x90, 11); p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)TextHook - (g_textFn + 5));
    WriteCode(g_textFn, p, 11);
}
static void TextRemove()
{
    static const BYTE kHead[11] = { 0x55, 0x8D, 0x6C, 0x24, 0x94, 0x81, 0xEC, 0xA8, 0x00, 0x00, 0x00 };
    if (g_textFn) WriteCode(g_textFn, kHead, 11);
}
static void TextReport(LONG frames)
{
    if (!g_textFn || frames <= 0) return;
    char line[1400]; int k = _snprintf(line, sizeof line, "text: %.1f Text calls per frame:", (double)g_txCalls / frames);
    for (int i = 0; i < g_txN && k < 1300; i++) if (g_tx[i].n) k += _snprintf(line + k, sizeof line - k, " \"%s\" %.1f;", g_tx[i].s, (double)g_tx[i].n / frames);
    Log("%s", line);
    g_txCalls = 0; g_txN = 0;
}

// ---- skippostuniverse (ini, default 0 until checked): BIMA's post-processing renders the scene with camera 0
// into an image, then camera 3 renders to the back buffer: the level again (~100 draws in heavy views), then the
// post chain, then a full-screen opaque composite that overwrites all of it. When the static universe is about to
// be rendered into the back buffer by camera 3 and, in the same frame, it was already rendered into an off-screen
// target of the back buffer's size, skip it. Call site: DBProBasic3DDebug+0x7D3D (call CUniverse::Render 0x402C5).
static const DWORD RVA_UNICALL = 0x7D3D, RVA_UNIRENDER = 0x402C5;
static int g_skipPostUni = 0, g_skipUniCam = 3;
static DWORD g_uniOrig = 0; static bool g_uniHooked = false;
static LONG g_uniSceneFrame = -1;
static bool __cdecl UniShouldSkip()
{
    g_uniCalls++;
    IDirect3DDevice9* d = *(IDirect3DDevice9**)(g_base + 0xBBC54);
    if (!d) return false;
    IDirect3DSurface9 *rt = 0, *bb = 0;
    d->GetRenderTarget(0, &rt); d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    bool skip = false;
    if (rt && bb)
    {
        if (rt != bb)
        {
            D3DSURFACE_DESC a, b; rt->GetDesc(&a); bb->GetDesc(&b);
            if (a.Width == b.Width && a.Height == b.Height) g_uniSceneFrame = g_frameTotal;
        }
        else if (g_skipPostUni && g_optOn && g_uniSceneFrame == g_frameTotal && g_getRenderCam && g_getRenderCam() == g_skipUniCam) skip = true;
    }
    if (rt) rt->Release(); if (bb) bb->Release();
    if (skip) g_uniSkips++;
    return skip;
}
__declspec(naked) static void UniStub()
{
    __asm {
        push ecx
        call UniShouldSkip
        pop ecx
        test al, al
        jnz skip
        jmp g_uniOrig
    skip:
        xor al, al
        ret
    }
}
static void UniInstall(BYTE* base)
{
    if (!g_getRenderCam) { HMODULE m = GetModuleHandleA("DBProCameraDebug.dll"); if (m) g_getRenderCam = (GetRenderCamFn)GetProcAddress(m, "?GetRenderCamera@@YAHXZ"); }
    BYTE* at = base + RVA_UNICALL;
    if (at[0] != 0xE8 || at + 5 + *(int*)(at + 1) != base + RVA_UNIRENDER || !g_getRenderCam) { Log("render: universe call site not as expected"); return; }
    g_uniOrig = (DWORD)(base + RVA_UNIRENDER);
    BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)UniStub - (at + 5));
    if (WriteCode(at, p, 5)) g_uniHooked = true;
    Log("render: universe render hooked, skip for post camera %d: %s", g_skipUniCam, g_skipPostUni ? "ON" : "off (counting only)");
}
static void UniRemove(BYTE* base)
{
    if (!g_uniHooked) return;
    BYTE* at = base + RVA_UNICALL;
    BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)(base + RVA_UNIRENDER - (at + 5));
    WriteCode(at, p, 5); g_uniHooked = false;
}

// ---- postpass (ini, default 1 after check): DBPro's Update (+0x80CF) runs for every camera render and each time
// walks all objects and meshes: 0x5961 (object pass + mesh dirty flags), 0x23E1 (per-object animation keys, world
// matrices, camera distance, bones), 0x5A04 (dirty-flag check of all 11 513 meshes). For the post-processing camera
// (postcamera, 3) nothing changed since camera 0 rendered in the same frame (the script does not run in between),
// so those three passes are skipped for it. The camera's own view/projection/frustum setup still runs.
static int g_postPass = 0;
static const DWORD kPpSite[3] = { 0x80ED, 0x81D2, 0x81DD }, kPpFn[3] = { 0x5961, 0x23E1, 0x5A04 };
static DWORD g_ppOrig[3]; static bool g_ppHooked = false;
static LONG g_ppFrame = -1; static LONG g_ppSkips, g_ppRuns;
static bool __cdecl PpShouldSkip(int site)
{
    int cam = g_getRenderCam ? g_getRenderCam() : 0;
    if (cam != g_skipUniCam) { if (site == 0) { g_ppFrame = g_frameTotal; g_ppRuns++; } return false; }
    if (g_ppFrame != g_frameTotal) return false;
    if (site == 0) g_ppSkips++;
    return true;
}
#define PP_STUB(N) __declspec(naked) static void PpStub##N() { __asm { push ecx } __asm { push N } __asm { call PpShouldSkip } \
    __asm { add esp, 4 } __asm { pop ecx } __asm { test al, al } __asm { jnz skip } __asm { jmp g_ppOrig[N*4] } skip: __asm { mov al, 1 } __asm { ret } }
PP_STUB(0) PP_STUB(1) PP_STUB(2)
static void PpInstall(BYTE* base)
{
    if (!g_postPass || !g_getRenderCam) return;
    void* stubs[3] = { (void*)PpStub0, (void*)PpStub1, (void*)PpStub2 };
    for (int i = 0; i < 3; i++)
    {
        BYTE* at = base + kPpSite[i];
        if (at[0] != 0xE8 || at + 5 + *(int*)(at + 1) != base + kPpFn[i]) { Log("render: postpass site +0x%X not as expected", kPpSite[i]); return; }
    }
    for (int i = 0; i < 3; i++)
    {
        BYTE* at = base + kPpSite[i]; g_ppOrig[i] = (DWORD)(base + kPpFn[i]);
        BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)stubs[i] - (at + 5)); WriteCode(at, p, 5);
    }
    g_ppHooked = true;
    Log("render: postpass on - object/mesh passes skipped for camera %d", g_skipUniCam);
}
static void PpRemove(BYTE* base)
{
    if (!g_ppHooked) return;
    for (int i = 0; i < 3; i++) { BYTE* at = base + kPpSite[i]; BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)(base + kPpFn[i] - (at + 5)); WriteCode(at, p, 5); }
    g_ppHooked = false;
}

// ---- diag: cost of the engine's per-mesh draw (DrawMesh +0x3497, thiscall, 1 arg) and of the d3dx effect calls
// inside it. ID3DXEffect vtable slots (d3dx9_31): 34 SetVector, 38 SetMatrix, 44 SetMatrixTranspose, 52 SetTexture,
// 58 SetTechnique, 63 Begin, 64 BeginPass, 65 CommitChanges, 66 EndPass, 67 End. All effects share one vtable.
static BYTE* g_dmTramp = 0; static BYTE* g_dmFn = 0;
static LONG g_dmN; static LONGLONG g_dmT; static int g_dmDepth;
static BYTE* g_dmPrevFx; static LONG g_dmNoFx, g_dmSameFx, g_dmFxRuns; static BYTE* g_dmFxList[512]; static int g_dmFxListN;
static const int kFxSlots[10] = { 34, 38, 44, 52, 58, 63, 64, 65, 66, 67 };
static const char* kFxNames[10] = { "SetVector", "SetMatrix", "SetMatrixT", "SetTexture", "SetTechnique", "Begin", "BeginPass", "Commit", "EndPass", "End" };
static void* g_fxOrigSlot[10]; static LONG g_fxCnt[10]; static LONGLONG g_fxT[10]; static void** g_fxVtbl = 0;
static LONG g_fxBeginFlags[8];
typedef char (__fastcall *DmFn)(void*, void*, void*);
static void FxHookVtbl(void** vt); static void SmHookEffectVtbl(void** vt); static void FrHookVtbl(void** vt);
static char __fastcall DmHook(void* self, void* edx, void* mesh)
{
    if (!g_fxVtbl && mesh) { BYTE* w = *(BYTE**)((BYTE*)mesh + 0x258); if (w && *(void**)(w + 4)) { SmHookEffectVtbl(**(void****)(w + 4)); FrHookVtbl(**(void****)(w + 4)); if (g_diag) FxHookVtbl(**(void****)(w + 4)); else g_fxVtbl = **(void****)(w + 4); } }
    if (!g_diag) return ((DmFn)g_dmTramp)(self, edx, mesh);
    if (g_dmDepth) return ((DmFn)g_dmTramp)(self, edx, mesh);
    {
        BYTE* w = mesh ? *(BYTE**)((BYTE*)mesh + 0x258) : 0;
        if (!w) { g_dmNoFx++; g_dmPrevFx = 0; }
        else
        {
            if (w == g_dmPrevFx) g_dmSameFx++;
            else { g_dmFxRuns++; bool seen = false; for (int i = 0; i < g_dmFxListN; i++) if (g_dmFxList[i] == w) { seen = true; break; } if (!seen && g_dmFxListN < 512) g_dmFxList[g_dmFxListN++] = w; }
            g_dmPrevFx = w;
        }
    }
    g_dmDepth++;
    LARGE_INTEGER a, b; QueryPerformanceCounter(&a);
    char r = ((DmFn)g_dmTramp)(self, edx, mesh);
    QueryPerformanceCounter(&b); g_dmDepth--;
    g_dmN++; g_dmT += b.QuadPart - a.QuadPart;
    return r;
}
// generic timed effect slot: the effect methods are __stdcall(this, ...); arg counts differ, so each slot gets a
// naked stub that times the call by swapping its return address
static LONGLONG g_fxT0[10]; static DWORD g_fxRet[10];
static void __stdcall FxPre(int i, void** esp)
{
    LARGE_INTEGER t; QueryPerformanceCounter(&t); g_fxT0[i] = t.QuadPart; g_fxCnt[i]++;
    if (i == 5) { DWORD fl = ((DWORD*)esp)[3]; g_fxBeginFlags[fl & 7]++; }   // Begin(this, UINT* passes, DWORD flags)
}
static void __stdcall FxPost(int i) { LARGE_INTEGER t; QueryPerformanceCounter(&t); g_fxT[i] += t.QuadPart - g_fxT0[i]; }
#define FX_STUB(N) __declspec(naked) static void FxStub##N() { __asm { \
    push esp } __asm { push N } __asm { call FxPre } \
    __asm { pop eax } __asm { mov g_fxRet[N*4], eax } __asm { call FxThunk##N } \
    __asm { push eax } __asm { push N } __asm { call FxPost } __asm { pop eax } __asm { jmp g_fxRet[N*4] } }
// FxThunkN: pushes a fake return (the call above) and jumps to the original - stack args are as the caller left them
#define FX_THUNK(N) __declspec(naked) static void FxThunk##N() { __asm { jmp g_fxOrigSlot[N*4] } }
FX_THUNK(0) FX_THUNK(1) FX_THUNK(2) FX_THUNK(3) FX_THUNK(4) FX_THUNK(5) FX_THUNK(6) FX_THUNK(7) FX_THUNK(8) FX_THUNK(9)
FX_STUB(0) FX_STUB(1) FX_STUB(2) FX_STUB(3) FX_STUB(4) FX_STUB(5) FX_STUB(6) FX_STUB(7) FX_STUB(8) FX_STUB(9)
static void FxHookVtbl(void** vt)
{
    if (g_fxVtbl || !vt) return;
    void* stubs[10] = { FxStub0, FxStub1, FxStub2, FxStub3, FxStub4, FxStub5, FxStub6, FxStub7, FxStub8, FxStub9 };
    for (int i = 0; i < 10; i++) { g_fxOrigSlot[i] = vt[kFxSlots[i]]; WriteCode((BYTE*)&vt[kFxSlots[i]], (BYTE*)&stubs[i], 4); }
    g_fxVtbl = vt;
    Log("render: d3dx effect vtable %p timed", vt);
}
static void DmInstall(BYTE* base)
{
    g_dmFn = base + 0x3497;
    static const BYTE kHead[5] = { 0x55, 0x8D, 0x6C, 0x24, 0x8C };
    if (memcmp(g_dmFn, kHead, 5)) { Log("render: DrawMesh prologue not as expected"); g_dmFn = 0; return; }
    g_dmTramp = (BYTE*)VirtualAlloc(0, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(g_dmTramp, kHead, 5); g_dmTramp[5] = 0xE9; *(int*)(g_dmTramp + 6) = (int)(g_dmFn + 5 - (g_dmTramp + 10));
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)DmHook - (g_dmFn + 5));
    WriteCode(g_dmFn, p, 5);
}
static void DmRemove()
{
    static const BYTE kHead[5] = { 0x55, 0x8D, 0x6C, 0x24, 0x8C };
    if (g_dmFn) WriteCode(g_dmFn, kHead, 5);
    if (g_fxVtbl && g_fxOrigSlot[0]) for (int i = 0; i < 10; i++) WriteCode((BYTE*)&g_fxVtbl[kFxSlots[i]], (BYTE*)&g_fxOrigSlot[i], 4);
}
static void DmReport(LONG frames)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    double q = 1e3 / f.QuadPart / frames;
    char line[900]; int k = _snprintf(line, sizeof line, "render: DrawMesh per frame %.0f calls %.2f ms | d3dx effect:", (double)g_dmN / frames, g_dmT * q);
    for (int i = 0; i < 10; i++) if (g_fxCnt[i]) k += _snprintf(line + k, sizeof line - k, " %s %.0f %.2f ms;", kFxNames[i], (double)g_fxCnt[i] / frames, g_fxT[i] * q);
    k += _snprintf(line + k, sizeof line - k, " | Begin flags 0:%ld 1:%ld 2:%ld 4:%ld", g_fxBeginFlags[0], g_fxBeginFlags[1], g_fxBeginFlags[2], g_fxBeginFlags[4]);
    Log("%s", line);
    Log("render: DrawMesh effects per frame: without effect %.0f, same effect as previous mesh %.0f, effect changes %.0f, distinct effects %d",
        (double)g_dmNoFx / frames, (double)g_dmSameFx / frames, (double)g_dmFxRuns / frames, g_dmFxListN);
    g_dmNoFx = g_dmSameFx = g_dmFxRuns = 0; g_dmFxListN = 0;
    g_dmN = 0; g_dmT = 0; memset(g_fxCnt, 0, sizeof g_fxCnt); memset(g_fxT, 0, sizeof g_fxT); memset(g_fxBeginFlags, 0, sizeof g_fxBeginFlags);
}

// ---- diag: where Sync's render time goes. Timers on the Basic3D per-camera entry points (exports UpdateOnce,
// Update, UpdateGhostLayer, UpdateNoZDepth, UpdateAnimationCycle, Stencil*) and on call sites inside them.
// Each timer stub swaps the caller's return address, so it works for any calling convention (not re-entrant
// per site, none of these recurse).
struct TsSite { DWORD rva; bool exp; const char* name; };
static const TsSite kTs[] = {
    { 0x11E7C, true,  "UpdateOnce (per camera: cull + update passes)" },
    { 0x80ED,  false, "  0x5961 object pass + mesh flags" },
    { 0x80FC,  false, "  0x70AE" },
    { 0x81B6,  false, "  SetupFrustum" },
    { 0x81C2,  false, "  0x7DF8 visibility list / sphere checks" },
    { 0x81D2,  false, "  0x23E1 animation pass" },
    { 0x81DD,  false, "  0x5A04 all-mesh flags" },
    { 0x81F8,  false, "  0x4890" },
    { 0x81FF,  false, "  0x2678" },
    { 0x820C,  false, "  0x7CB5 draw list (-1)" },
    { 0x11E86, true,  "Update (per camera: draw)" },
    { 0x7D00,  false, "  0x4890" },
    { 0x7D07,  false, "  0x2678" },
    { 0x7D3D,  false, "  universe (static level)" },
    { 0x7D58,  false, "  draw list A" },
    { 0x7D77,  false, "  draw list B" },
    { 0x7D9E,  false, "  draw list C" },
    { 0x7DDA,  false, "  draw list D" },
    { 0x7DEF,  false, "  draw list E" },
    { 0x11E90, true,  "UpdateGhostLayer" },
    { 0x11E9A, true,  "UpdateNoZDepth" },
    { 0x11E72, true,  "UpdateAnimationCycle" },
    { 0x11EA4, true,  "StencilRenderStart" },
    { 0x11EAE, true,  "StencilRenderEnd" },
};
static const int kTsN = sizeof kTs / sizeof kTs[0];
static DWORD g_tsOrig[32], g_tsRet[32]; static LONGLONG g_tsT0[32], g_tsT[32]; static LONG g_tsN[32];
static BYTE g_tsSave[32][5]; static bool g_tsOn[32];
static LONGLONG g_tsTc3[32]; static bool g_tsC3[32];
static void __stdcall TsPre(int i) { LARGE_INTEGER t; g_tsC3[i] = g_getRenderCam && g_getRenderCam() == g_skipUniCam; QueryPerformanceCounter(&t); g_tsT0[i] = t.QuadPart; g_tsN[i]++; }
static void __stdcall TsPost(int i) { LARGE_INTEGER t; QueryPerformanceCounter(&t); g_tsT[i] += t.QuadPart - g_tsT0[i]; if (g_tsC3[i]) g_tsTc3[i] += t.QuadPart - g_tsT0[i]; }
#define TS_STUB(N) __declspec(naked) static void TsStub##N() { __asm { push ecx } __asm { push edx } __asm { push N } __asm { call TsPre } \
    __asm { pop edx } __asm { pop ecx } __asm { pop eax } __asm { mov g_tsRet[N*4], eax } __asm { call dword ptr g_tsOrig[N*4] } \
    __asm { push eax } __asm { push edx } __asm { push N } __asm { call TsPost } __asm { pop edx } __asm { pop eax } __asm { jmp g_tsRet[N*4] } }
TS_STUB(0) TS_STUB(1) TS_STUB(2) TS_STUB(3) TS_STUB(4) TS_STUB(5) TS_STUB(6) TS_STUB(7) TS_STUB(8) TS_STUB(9) TS_STUB(10) TS_STUB(11)
TS_STUB(12) TS_STUB(13) TS_STUB(14) TS_STUB(15) TS_STUB(16) TS_STUB(17) TS_STUB(18) TS_STUB(19) TS_STUB(20) TS_STUB(21) TS_STUB(22) TS_STUB(23)
static void TsInstall(BYTE* base)
{
    void* stubs[24] = { TsStub0, TsStub1, TsStub2, TsStub3, TsStub4, TsStub5, TsStub6, TsStub7, TsStub8, TsStub9, TsStub10, TsStub11,
                        TsStub12, TsStub13, TsStub14, TsStub15, TsStub16, TsStub17, TsStub18, TsStub19, TsStub20, TsStub21, TsStub22, TsStub23 };
    BYTE* thunks = (BYTE*)VirtualAlloc(0, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    int ok = 0;
    for (int i = 0; i < kTsN && i < 24; i++)
    {
        BYTE* at = base + kTs[i].rva; memcpy(g_tsSave[i], at, 5);
        BYTE p[5]; p[0] = kTs[i].exp ? 0xE9 : 0xE8; *(int*)(p + 1) = (int)((BYTE*)stubs[i] - (at + 5));
        if (kTs[i].exp)
        {   // export: B9 imm32 (mov ecx, mgr); E9 rel32 (jmp body) -> copy into a thunk with the jump fixed
            if (at[0] != 0xB9 || at[5] != 0xE9) { Log("render: timer %s not as expected", kTs[i].name); continue; }
            BYTE* th = thunks + i * 16; memcpy(th, at, 5); th[5] = 0xE9;
            *(int*)(th + 6) = (int)(at + 10 + *(int*)(at + 6) - (th + 10));
            g_tsOrig[i] = (DWORD)th;
        }
        else
        {
            if (at[0] != 0xE8) { Log("render: timer %s not a call", kTs[i].name); continue; }
            g_tsOrig[i] = (DWORD)(at + 5 + *(int*)(at + 1));
        }
        WriteCode(at, p, 5); g_tsOn[i] = true; ok++;
    }
    Log("render: %d Sync timers installed", ok);
}
static void TsRemove(BYTE* base)
{
    for (int i = 0; i < kTsN && i < 24; i++) if (g_tsOn[i]) { WriteCode(base + kTs[i].rva, g_tsSave[i], 5); g_tsOn[i] = false; }
}
static void TsReport(LONG frames)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    for (int i = 0; i < kTsN && i < 24; i++)
        if (g_tsN[i]) Log("render: sync step %-48s %5.1f calls %6.2f ms (camera %d: %.2f ms)", kTs[i].name, (double)g_tsN[i] / frames, g_tsT[i] * 1000.0 / f.QuadPart / frames, g_skipUniCam, g_tsTc3[i] * 1000.0 / f.QuadPart / frames);
    memset(g_tsN, 0, sizeof g_tsN); memset(g_tsT, 0, sizeof g_tsT); memset(g_tsTc3, 0, sizeof g_tsTc3);
}
