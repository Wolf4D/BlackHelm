// ---- statefilter: skip device state calls that set the value already set (render/sampler states, textures,
// shaders, shader constants). Shadows are dropped whenever state can change behind our back: state block Apply,
// state block recording, Reset. Step 1 (diag): count how often that happens.
static LONG g_sbApply, g_sbApplySets, g_sbCreate, g_sbBegin, g_sbEnd; static int g_inApply;
static LONG g_sfSetsDuringApplyMark; static LONGLONG g_sbApplyT;
typedef HRESULT (__stdcall *SbApplyFn)(void*);
static SbApplyFn g_sbApplyOrig = 0; static void** g_sbVtbl = 0;
static DWORD g_sbCaller[16]; static LONG g_sbCallerN[16];
static HRESULT __stdcall SbApply(void* sb)
{
    { DWORD r = (DWORD)_ReturnAddress(); for (int i = 0; i < 16; i++) { if (g_sbCaller[i] == r) { g_sbCallerN[i]++; break; } if (!g_sbCaller[i]) { g_sbCaller[i] = r; g_sbCallerN[i] = 1; break; } } }
    g_sbApply++; LONG before = g_scN[SC_RS] + g_scN[SC_SS] + g_scN[SC_TEX] + g_scN[SC_PS] + g_scN[SC_VS];
    LARGE_INTEGER a, b; QueryPerformanceCounter(&a);
    g_inApply++; HRESULT hr = g_sbApplyOrig(sb); g_inApply--;
    QueryPerformanceCounter(&b); g_sbApplyT += b.QuadPart - a.QuadPart;
    g_sbApplySets += g_scN[SC_RS] + g_scN[SC_SS] + g_scN[SC_TEX] + g_scN[SC_PS] + g_scN[SC_VS] - before;
    return hr;
}
static void SbHookVtbl(void* sb)
{
    if (!sb || g_sbVtbl) return;
    void** vt = *(void***)sb; void* o = OvPatch(vt, 5, (void*)SbApply);
    if (o) { g_sbApplyOrig = (SbApplyFn)o; g_sbVtbl = vt; Log("statefilter: state block vtable %p hooked", vt); }
}
typedef HRESULT (__stdcall *CreateSbFn)(IDirect3DDevice9*, D3DSTATEBLOCKTYPE, IDirect3DStateBlock9**);
typedef HRESULT (__stdcall *BeginSbFn)(IDirect3DDevice9*);
typedef HRESULT (__stdcall *EndSbFn)(IDirect3DDevice9*, IDirect3DStateBlock9**);
static CreateSbFn g_oCreateSb; static BeginSbFn g_oBeginSb; static EndSbFn g_oEndSb;
static HRESULT __stdcall HkCreateSb(IDirect3DDevice9* d, D3DSTATEBLOCKTYPE t, IDirect3DStateBlock9** pp)
{ g_sbCreate++; HRESULT hr = g_oCreateSb(d, t, pp); if (SUCCEEDED(hr) && pp) SbHookVtbl(*pp); return hr; }
static HRESULT __stdcall HkBeginSb(IDirect3DDevice9* d) { g_sbBegin++; return g_oBeginSb(d); }
static HRESULT __stdcall HkEndSb(IDirect3DDevice9* d, IDirect3DStateBlock9** pp)
{ g_sbEnd++; HRESULT hr = g_oEndSb(d, pp); if (SUCCEEDED(hr) && pp) SbHookVtbl(*pp); return hr; }
static void SfInstall(void** vt)
{
    void* o;
    if (g_ovDev) { IDirect3DStateBlock9* sb = 0; if (SUCCEEDED(g_ovDev->CreateStateBlock(D3DSBT_PIXELSTATE, &sb)) && sb) { SbHookVtbl(sb); sb->Release(); } }
    if ((o = OvPatch(vt, 59, (void*)HkCreateSb)) != 0) g_oCreateSb = (CreateSbFn)o;
    if ((o = OvPatch(vt, 60, (void*)HkBeginSb)) != 0) g_oBeginSb = (BeginSbFn)o;
    if ((o = OvPatch(vt, 61, (void*)HkEndSb)) != 0) g_oEndSb = (EndSbFn)o;
}
static void SmReport(LONG frames);
static void SfReport(LONG frames)
{
    if (frames <= 0) return;
    Log("statefilter: per frame state block Apply %.1f (device state calls seen inside Apply %.1f), CreateStateBlock %.1f, Begin/EndStateBlock %.1f/%.1f",
        (double)g_sbApply / frames, (double)g_sbApplySets / frames, (double)g_sbCreate / frames, (double)g_sbBegin / frames, (double)g_sbEnd / frames);
    SmReport(frames);
    { char l[700]; int k = _snprintf(l, sizeof l, "statefilter: Apply callers per frame:");
      for (int i = 0; i < 16 && g_sbCaller[i]; i++) { HMODULE m = 0; char mn[64] = "?"; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)g_sbCaller[i], &m); if (m) { GetModuleFileNameA(m, mn, 64); } const char* b = strrchr(mn, 0x5C); k += _snprintf(l + k, sizeof l - k, " %s+0x%X %.0f;", b ? b + 1 : mn, g_sbCaller[i] - (DWORD)m, (double)g_sbCallerN[i] / frames); }
      Log("%s", l); memset(g_sbCaller, 0, sizeof g_sbCaller); memset(g_sbCallerN, 0, sizeof g_sbCallerN); }
    g_sbApply = g_sbApplySets = g_sbCreate = g_sbBegin = g_sbEnd = 0; g_sbApplyT = 0;
}

// ---- statemgr (ini, test): an ID3DXEffectStateManager that forwards to the device, set on every effect at Begin.
// With a state manager d3dx sends pass states through it instead of applying its own state blocks.
static int g_stateMgr = 0, g_fxNoSave = 4;
static int g_uniSort = 0, g_frOn = 0, g_usLive = 1;   // FxReuse.inc; g_usLive: F11 turns sorting off and on in play
static void FrRecord(int k, DWORD a, DWORD b, DWORD v); static bool FrBegin(void* fx, UINT* passes, HRESULT* hr); static void FrBegun(void* fx, UINT* passes, HRESULT hr);
static LONG g_smCalls[20];
struct SfMgr
{
    void** vt;
};
static IDirect3DDevice9* SmDev() { return g_ovDev ? g_ovDev : *(IDirect3DDevice9**)(g_base + 0xBBC54); }
static HRESULT __stdcall SmQI(SfMgr* s, REFIID, void** p) { *p = s; return S_OK; }
static ULONG __stdcall SmAddRef(SfMgr*) { return 2; }
static ULONG __stdcall SmRelease(SfMgr*) { return 1; }
static HRESULT __stdcall SmSetTransform(SfMgr*, D3DTRANSFORMSTATETYPE a, const D3DMATRIX* m) { g_smCalls[3]++; FrRecord(-1,0,0,0); return SmDev()->SetTransform(a, m); }
static HRESULT __stdcall SmSetMaterial(SfMgr*, const D3DMATERIAL9* m) { g_smCalls[4]++; FrRecord(-1,0,0,0); return SmDev()->SetMaterial(m); }
static HRESULT __stdcall SmSetLight(SfMgr*, DWORD i, const D3DLIGHT9* l) { g_smCalls[5]++; FrRecord(-1,0,0,0); return SmDev()->SetLight(i, l); }
static HRESULT __stdcall SmLightEnable(SfMgr*, DWORD i, BOOL e) { g_smCalls[6]++; FrRecord(-1,0,0,0); return SmDev()->LightEnable(i, e); }
static HRESULT __stdcall SmSetRS(SfMgr*, D3DRENDERSTATETYPE s, DWORD v) { g_smCalls[7]++; FrRecord(0,s,0,v); return SmDev()->SetRenderState(s, v); }
static HRESULT __stdcall SmSetTex(SfMgr*, DWORD s, IDirect3DBaseTexture9* t) { g_smCalls[8]++; FrRecord(3,s,0,(DWORD)t); return SmDev()->SetTexture(s, t); }
static HRESULT __stdcall SmSetTSS(SfMgr*, DWORD s, D3DTEXTURESTAGESTATETYPE a, DWORD v) { g_smCalls[9]++; FrRecord(2,s,a,v); return SmDev()->SetTextureStageState(s, a, v); }
static HRESULT __stdcall SmSetSS(SfMgr*, DWORD s, D3DSAMPLERSTATETYPE a, DWORD v) { g_smCalls[10]++; FrRecord(1,s,a,v); return SmDev()->SetSamplerState(s, a, v); }
static HRESULT __stdcall SmSetNPatch(SfMgr*, FLOAT n) { g_smCalls[11]++; FrRecord(-1,0,0,0); return SmDev()->SetNPatchMode(n); }
static HRESULT __stdcall SmSetFVF(SfMgr*, DWORD f) { g_smCalls[12]++; FrRecord(6,0,0,f); return SmDev()->SetFVF(f); }
static HRESULT __stdcall SmSetVS(SfMgr*, IDirect3DVertexShader9* v) { g_smCalls[13]++; FrRecord(4,0,0,(DWORD)v); return SmDev()->SetVertexShader(v); }
static HRESULT __stdcall SmSetVSCF(SfMgr*, UINT r, const FLOAT* p, UINT n) { g_smCalls[14]++; return SmDev()->SetVertexShaderConstantF(r, p, n); }
static HRESULT __stdcall SmSetVSCI(SfMgr*, UINT r, const INT* p, UINT n) { g_smCalls[15]++; return SmDev()->SetVertexShaderConstantI(r, p, n); }
static HRESULT __stdcall SmSetVSCB(SfMgr*, UINT r, const BOOL* p, UINT n) { g_smCalls[16]++; return SmDev()->SetVertexShaderConstantB(r, p, n); }
static HRESULT __stdcall SmSetPS(SfMgr*, IDirect3DPixelShader9* v) { g_smCalls[17]++; FrRecord(5,0,0,(DWORD)v); return SmDev()->SetPixelShader(v); }
static HRESULT __stdcall SmSetPSCF(SfMgr*, UINT r, const FLOAT* p, UINT n) { g_smCalls[18]++; return SmDev()->SetPixelShaderConstantF(r, p, n); }
static HRESULT __stdcall SmSetPSCI(SfMgr*, UINT r, const INT* p, UINT n) { g_smCalls[19]++; return SmDev()->SetPixelShaderConstantI(r, p, n); }
static HRESULT __stdcall SmSetPSCB(SfMgr*, UINT r, const BOOL* p, UINT n) { g_smCalls[19]++; return SmDev()->SetPixelShaderConstantB(r, p, n); }
static void* g_smVt[] = { SmQI, SmAddRef, SmRelease, SmSetTransform, SmSetMaterial, SmSetLight, SmLightEnable, SmSetRS, SmSetTex, SmSetTSS,
    SmSetSS, SmSetNPatch, SmSetFVF, SmSetVS, SmSetVSCF, SmSetVSCI, SmSetVSCB, SmSetPS, SmSetPSCF, SmSetPSCI, SmSetPSCB };
static SfMgr g_smObj = { g_smVt };
// effect Begin (slot 63) wrapper: make sure the effect uses our manager (GetStateManager slot 72, SetStateManager 71)
typedef HRESULT (__stdcall *FxBeginFn)(void*, UINT*, DWORD);
static FxBeginFn g_smBeginOrig; static LONG g_smSet;
static HRESULT __stdcall SmBegin(void* fx, UINT* passes, DWORD flags)
{
    { HRESULT hr; if (FrBegin(fx, passes, &hr)) return hr; }
    if (g_stateMgr || g_frOn)
    {
        void** vt = *(void***)fx; void* cur = 0;
        ((HRESULT (__stdcall*)(void*, void**))vt[72])(fx, &cur);
        if (cur != &g_smObj) { ((HRESULT (__stdcall*)(void*, void*))vt[71])(fx, &g_smObj); g_smSet++; }
    }
    if (g_fxNoSave && g_optOn) flags |= g_fxNoSave;   // D3DXFX_DONOTSAVESTATE 1, ..SHADERSTATE 2, ..SAMPLERSTATE 4
    HRESULT hr = g_smBeginOrig(fx, passes, flags);
    FrBegun(fx, passes, hr);
    return hr;
}
static void SmHookEffectVtbl(void** vt)
{
    if ((!g_stateMgr && !g_fxNoSave && !g_frOn) || g_smBeginOrig || !vt) return;
    void* o = OvPatch(vt, 63, (void*)SmBegin);
    if (o) { g_smBeginOrig = (FxBeginFn)o; Log("statefilter: effect Begin hooked (vtable %p): state manager %d, no-save flags %d", vt, g_stateMgr, g_fxNoSave); }
}
static void SmReport(LONG frames)
{
    if (!g_stateMgr || frames <= 0) return;
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    Log("statefilter: manager per frame: RS %.0f, tex %.0f, TSS %.0f, SS %.0f, VS %.0f, PS %.0f, VSC %.0f, PSC %.0f, other %.0f | effects given the manager %ld | state block Apply %.2f ms",
        (double)g_smCalls[7] / frames, (double)g_smCalls[8] / frames, (double)g_smCalls[9] / frames, (double)g_smCalls[10] / frames, (double)g_smCalls[13] / frames,
        (double)g_smCalls[17] / frames, (double)g_smCalls[14] / frames, (double)g_smCalls[18] / frames,
        (double)(g_smCalls[3] + g_smCalls[4] + g_smCalls[5] + g_smCalls[6] + g_smCalls[11] + g_smCalls[12] + g_smCalls[15] + g_smCalls[16] + g_smCalls[19]) / frames, g_smSet,
        g_sbApplyT * 1000.0 / f.QuadPart / frames);
    memset(g_smCalls, 0, sizeof g_smCalls);
}
