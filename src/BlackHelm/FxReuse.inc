// FxReuse.inc - draw the level's static pieces grouped by effect, and keep an effect open across neighbours.
//
// unisort=1: the portal walk (CUniverse +0x3F11C, called from CUniverse::Render at +0x40458) draws each visible
// area's mesh lists at once (+0x3D225: DrawMesh at +0x3D2AC / +0x3D309 / +0x3D36E / +0x3D450). These four calls are
// redirected into a list; when the walk returns, the list is drawn sorted by (list, ID3DXEffect, original order).
// The walk sets no device state between areas (frustum tests are CPU only), so only the order changes.
//
// fxreuse=1 (needs unisort): while that sorted list is drawn, a mesh with the same single-pass effect as the one
// before does not restart the effect. EndPass/End of the first mesh are held back; the next mesh's Begin returns
// at once, and its BeginPass re-applies the device states the real BeginPass set (recorded through the state
// manager, StateFilter.inc) except textures, and calls CommitChanges for the parameters set in between. Textures
// are not replayed: the engine sets the mesh's own before BeginPass, and the previous mesh's would replace them
// (24% of the picture wrong in the test). fxreuse=2: only Begin/End are kept open, every pass is real. Anything else (another
// effect, a mesh without effect, end of the list) first finishes the held effect with the real EndPass/End.

static bool g_frActive = false;                 // drawing the sorted list
static void* g_frFx = 0;                        // effect kept open between meshes (its End was held back)
static void* g_frCur = 0; static UINT g_frPasses = 0;   // effect begun for the current mesh, its pass count
static bool g_frPassOpen = false;               // EndPass held back
struct FrSt { BYTE k; DWORD a, b, v; };
static FrSt g_frRecL[256]; static int g_frRecN = 0; static bool g_frRecOk = false; static int g_frRec = 0;
static LONG g_frReused, g_frBegun, g_frNoRec, g_frSorted, g_frLists[4];

static void FrRecord(int k, DWORD a, DWORD b, DWORD v)
{
    if (!g_frRec) return;
    if (k < 0 || g_frRecN >= 256) { g_frRecOk = false; return; }
    FrSt& s = g_frRecL[g_frRecN++]; s.k = (BYTE)k; s.a = a; s.b = b; s.v = v;
}

typedef HRESULT(__stdcall* FxPassFn)(void*, UINT);
typedef HRESULT(__stdcall* FxVoidFn)(void*);
static FxPassFn g_frBeginPassOrig = 0; static FxVoidFn g_frEndPassOrig = 0, g_frEndOrig = 0, g_frCommitOrig = 0;

static void FrFlush()
{
    if (!g_frFx) { if (g_frPassOpen && g_frCur) { g_frEndPassOrig(g_frCur); g_frPassOpen = false; } return; }
    if (g_frPassOpen) g_frEndPassOrig(g_frFx);
    g_frEndOrig(g_frFx);
    g_frFx = 0; g_frPassOpen = false; g_frCur = 0;
}
// called from StateFilter's SmBegin before the real Begin; returns true when the call is answered here
static bool FrBegin(void* fx, UINT* passes, HRESULT* hr)
{
    if (!g_frActive) return false;
    if (g_frFx == fx && g_frPassOpen && g_frPasses == 1 && g_frRecOk) { if (passes) *passes = 1; g_frCur = fx; *hr = S_OK; return true; }
    FrFlush();
    return false;
}
static void FrBegun(void* fx, UINT* passes, HRESULT hr) { if (g_frActive && SUCCEEDED(hr)) { g_frCur = fx; g_frPasses = passes ? *passes : 0; g_frBegun++; } }

static void FrReplay(IDirect3DDevice9* d)
{
    for (int i = 0; i < g_frRecN; i++)
    {
        const FrSt& s = g_frRecL[i];
        switch (s.k)
        {
        case 0: d->SetRenderState((D3DRENDERSTATETYPE)s.a, s.v); break;
        case 1: d->SetSamplerState(s.a, (D3DSAMPLERSTATETYPE)s.b, s.v); break;
        case 2: d->SetTextureStageState(s.a, (D3DTEXTURESTAGESTATETYPE)s.b, s.v); break;
        case 3: break;   // not replayed: the engine has already set this mesh's textures; replaying the previous mesh's breaks it
        case 4: d->SetVertexShader((IDirect3DVertexShader9*)s.v); break;
        case 5: d->SetPixelShader((IDirect3DPixelShader9*)s.v); break;
        case 6: d->SetFVF(s.v); break;
        }
    }
}
static HRESULT __stdcall FrBeginPass(void* fx, UINT pass)
{
    if (g_frActive && g_frFx == fx && g_frPassOpen && pass == 0)
    {   // same effect as the previous mesh: its pass is still on
        g_frPassOpen = false; g_frReused++;
        if (g_frOn == 2) { g_frEndPassOrig(fx); return g_frBeginPassOrig(fx, pass); }   // fxreuse=2: keep only Begin/End open, real passes
        FrReplay(SmDev());
        return g_frCommitOrig(fx);
    }
    if (g_frPassOpen) { g_frEndPassOrig(g_frFx ? g_frFx : fx); g_frPassOpen = false; }
    if (!g_frActive) return g_frBeginPassOrig(fx, pass);
    g_frRec = 1; g_frRecN = 0; g_frRecOk = true;
    HRESULT hr = g_frBeginPassOrig(fx, pass);
    g_frRec = 0;
    if (!g_frRecOk) g_frNoRec++;
    return hr;
}
static HRESULT __stdcall FrEndPass(void* fx)
{
    if (g_frActive && fx == g_frCur && g_frPasses == 1 && g_frRecOk) { g_frPassOpen = true; return S_OK; }
    return g_frEndPassOrig(fx);
}
static HRESULT __stdcall FrEnd(void* fx)
{
    if (g_frActive && fx == g_frCur && g_frPassOpen) { g_frFx = fx; return S_OK; }
    if (g_frPassOpen) { g_frEndPassOrig(fx); g_frPassOpen = false; }
    if (g_frFx == fx) g_frFx = 0;
    return g_frEndOrig(fx);
}
static void FrHookVtbl(void** vt)
{
    if (!g_frOn || g_frEndOrig || !vt) return;
    void* o;
    g_frCommitOrig = (FxVoidFn)vt[65];
    if ((o = OvPatch(vt, 64, (void*)FrBeginPass)) != 0) g_frBeginPassOrig = (FxPassFn)o;
    if ((o = OvPatch(vt, 66, (void*)FrEndPass)) != 0) g_frEndPassOrig = (FxVoidFn)o;
    if ((o = OvPatch(vt, 67, (void*)FrEnd)) != 0) g_frEndOrig = (FxVoidFn)o;
    Log("fxreuse: effect vtable %p hooked (BeginPass %d, EndPass %d, End %d)", vt, g_frBeginPassOrig != 0, g_frEndPassOrig != 0, g_frEndOrig != 0);
}

// ---- unisort: collect the walk's DrawMesh calls, draw them sorted ----
static const DWORD kUsSites[4] = { 0x3D2AC, 0x3D309, 0x3D36E, 0x3D450 };
static const DWORD RVA_DRAWMESH = 0x3497, RVA_WALKCALL = 0x40458, RVA_WALK = 0x3F11C;
static bool g_usHooked[4]; static bool g_usWalkHooked = false;
static BYTE* g_usBase = 0; static int g_usDepth = 0;
struct UsItem { void* self; BYTE* mesh; void* key; int list, idx; };
static UsItem g_us[8192]; static int g_usN = 0;
typedef char(__fastcall* UsDrawFn)(void*, void*, void*);
static void* UsKey(BYTE* mesh) { BYTE* w = mesh ? *(BYTE**)(mesh + 0x258) : 0; return w ? *(void**)(w + 4) : 0; }
template <int L> static char __fastcall UsCollect(void* self, void* edx, BYTE* mesh)
{
    if (!g_usDepth || g_usN >= 8192) return ((UsDrawFn)(g_usBase + RVA_DRAWMESH))(self, edx, mesh);
    UsItem& it = g_us[g_usN]; it.self = self; it.mesh = mesh; it.key = UsKey(mesh); it.list = L; it.idx = g_usN; g_usN++;
    return 1;   // callers ignore the result
}
static void* const kUsThunks[4] = { (void*)UsCollect<0>, (void*)UsCollect<1>, (void*)UsCollect<2>, (void*)UsCollect<3> };
static int UsCmp(const void* a, const void* b)
{
    const UsItem* x = (const UsItem*)a; const UsItem* y = (const UsItem*)b;
    if (x->list != y->list) return x->list - y->list;
    if (x->key != y->key) return (DWORD)x->key < (DWORD)y->key ? -1 : 1;
    return x->idx - y->idx;
}
typedef char(__fastcall* WalkFn)(void*, void*, DWORD, DWORD, DWORD);
static char __fastcall UsWalk(void* self, void* edx, DWORD a, DWORD b, DWORD c)
{
    if (!g_usLive || !g_optOn) return ((WalkFn)(g_usBase + RVA_WALK))(self, edx, a, b, c);
    g_usDepth++; g_usN = 0;
    char r = ((WalkFn)(g_usBase + RVA_WALK))(self, edx, a, b, c);
    g_usDepth--;
    if (g_usN)
    {
        for (int i = 0; i < g_usN; i++) g_frLists[g_us[i].list]++;
        qsort(g_us, g_usN, sizeof(UsItem), UsCmp);
        g_frSorted += g_usN;
        g_frActive = g_frOn && g_frEndOrig;
        UsDrawFn draw = (UsDrawFn)(g_usBase + RVA_DRAWMESH);
        for (int i = 0; i < g_usN; i++)
        {
            if (g_frFx && g_us[i].key != g_frFx) FrFlush();
            draw(g_us[i].self, 0, g_us[i].mesh);
        }
        FrFlush();
        g_frActive = false; g_usN = 0;
    }
    return r;
}
static void UsInstall(BYTE* base)
{
    if (!g_uniSort) return;
    g_usBase = base;
    BYTE* w = base + RVA_WALKCALL;
    if (w[0] != 0xE8 || w + 5 + *(int*)(w + 1) != base + RVA_WALK) { Log("unisort: walk call site not as expected, off"); return; }
    for (int i = 0; i < 4; i++) { BYTE* at = base + kUsSites[i]; if (at[0] != 0xE8 || at + 5 + *(int*)(at + 1) != base + RVA_DRAWMESH) { Log("unisort: draw site +0x%X not as expected, off", kUsSites[i]); return; } }
    int ok = 0;
    for (int i = 0; i < 4; i++)
    {
        BYTE* at = base + kUsSites[i]; BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)kUsThunks[i] - (at + 5));
        if (WriteCode(at, p, 5)) { g_usHooked[i] = true; ok++; }
    }
    BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)UsWalk - (w + 5));
    g_usWalkHooked = WriteCode(w, p, 5);
    Log("unisort: static pieces drawn sorted by effect (draw sites %d of 4, walk %d), fxreuse %d", ok, (int)g_usWalkHooked, g_frOn);
}
static void UsRemove(BYTE* base)
{
    for (int i = 0; i < 4; i++) if (g_usHooked[i]) { BYTE* at = base + kUsSites[i]; BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)(base + RVA_DRAWMESH - (at + 5)); WriteCode(at, p, 5); g_usHooked[i] = false; }
    if (g_usWalkHooked) { BYTE* w = base + RVA_WALKCALL; BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)(base + RVA_WALK - (w + 5)); WriteCode(w, p, 5); g_usWalkHooked = false; }
}
static void UsReport(LONG frames)
{
    if (!g_uniSort || frames <= 0) return;
    Log("unisort: per frame %.0f static pieces sorted (lists %.0f/%.0f/%.0f/%.0f) | fxreuse: effects begun %.0f, kept open for the next piece %.0f, passes not recordable %.0f",
        (double)g_frSorted / frames, (double)g_frLists[0] / frames, (double)g_frLists[1] / frames, (double)g_frLists[2] / frames, (double)g_frLists[3] / frames,
        (double)g_frBegun / frames, (double)g_frReused / frames, (double)g_frNoRec / frames);
    g_frSorted = g_frBegun = g_frReused = g_frNoRec = 0; memset(g_frLists, 0, sizeof g_frLists);
}
