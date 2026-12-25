// On-screen overlay (overlay=1, default on when debugkey=1): FPS and BlackHelm counters, drawn at Present with
// IDirect3DDevice9::Clear rectangles (3x5 pixel font) - no D3DX, no render state changes except viewport/scissor/RT,
// which are restored. Device from DBProSetupDebug.dll ?GetDirect3DDevice; Present = vtable slot 17.
#include <d3d9.h>
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)

static bool g_overlay = false;
static bool g_frameHook = true;    // count frames (Present hook) without the overlay too: the load caches, glass doors and per-frame shortcuts need it; off in build mode
static bool g_drawHooks = false;   // draw call counters: only for the overlay, the frame capture and diag
static volatile DWORD g_mainTid = 0;   // render thread (Present caller), used by Profiler.inc
static int g_ovScale = 3;
typedef HRESULT(__stdcall* PresentFn)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
static PresentFn g_origPresent = 0;
static void** g_ovVtbl = 0; static IDirect3DDevice9* g_ovDev = 0;
static volatile LONG g_ovFrames = 0, g_ovTests = 0, g_ovZone = 0;
static void TexFirstFrame(); static void TexFramePublic();
static volatile LONG g_frameTotal = 0;   // Present calls since start (never reset)
static int g_ovFps = 0, g_ovTestsS = 0, g_ovZoneS = 0, g_ovLostS = 0;
static DWORD g_ovTick = 0;

// render counters (per second, reset in OvDraw)
static volatile LONG g_rDraws = 0, g_rSmall = 0, g_rRT = 0, g_rMaxPrims = 0;
static volatile LONGLONG g_rPrims = 0, g_rPresentT = 0, g_rFrameT = 0, g_rSyncT = 0, g_rWorstT = 0;
static LONGLONG g_rLastPresent = 0;
static int g_rsDC = 0, g_rsTri = 0, g_rsRT = 0, g_rsSmall = 0, g_rsMax = 0; static float g_rsCpu = 0, g_rsGpu = 0;
typedef HRESULT(__stdcall* DPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT(__stdcall* DIPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef HRESULT(__stdcall* DPUPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT(__stdcall* DIPUPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
typedef HRESULT(__stdcall* SRTFn)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
static DPFn g_oDP = 0; static DIPFn g_oDIP = 0; static DPUPFn g_oDPUP = 0; static DIPUPFn g_oDIPUP = 0; static SRTFn g_oSRT = 0;

// ---- fxmap=1 (diag): which effect file each shader came from, and a hash of its bytecode ----
// D3dxLow's D3DXCreateEffectFromFileA hook sets the current file around the load and calls ShMapInstall(dev); the
// device's CreateVertexShader (91) / CreatePixelShader (106) record (shader, file, bytecode hash). F9 prints them.
static void* OvPatch(void** vt, int slot, void* fn);
static int g_fxMap = 0;
static const char* g_shFxName[2048]; static int g_shFxN = 0;
static int g_shFx = -1;                  // effect file being loaded (index into g_shFxName), -1 = outside effect loads
struct ShRec { void* p; int fx; DWORD hash, size; bool ps; };
static ShRec g_sh[16384]; static int g_shN = 0;
typedef HRESULT(__stdcall* CrShFn)(IDirect3DDevice9*, const DWORD*, void**);
static CrShFn g_oCrVS = 0, g_oCrPS = 0;
typedef UINT(WINAPI* ShSizeFn)(const DWORD*);
static ShSizeFn g_shSize = 0;
static void ShAdd(const DWORD* fn, void* p, bool ps)
{
    if (!p || g_shN >= 16384) return;
    UINT n = g_shSize && fn ? g_shSize(fn) : 0;
    DWORD h = 2166136261u; for (UINT i = 0; i < n; i++) h = (h ^ ((const BYTE*)fn)[i]) * 16777619u;
    ShRec& r = g_sh[g_shN++]; r.p = p; r.fx = g_shFx; r.hash = h; r.size = n; r.ps = ps;
}
static HRESULT __stdcall HkCrVS(IDirect3DDevice9* d, const DWORD* fn, void** out) { HRESULT h = g_oCrVS(d, fn, out); if (h == S_OK && out) ShAdd(fn, *out, false); return h; }
static HRESULT __stdcall HkCrPS(IDirect3DDevice9* d, const DWORD* fn, void** out) { HRESULT h = g_oCrPS(d, fn, out); if (h == S_OK && out) ShAdd(fn, *out, true); return h; }
static void ShMapInstall(void* dev)
{
    if (!g_fxMap || !dev || g_oCrVS) return;
    if (HMODULE m = GetModuleHandleA("d3dx9_31.dll")) g_shSize = (ShSizeFn)GetProcAddress(m, "D3DXGetShaderSize");
    void** vt = *(void***)dev; void* o;
    if ((o = OvPatch(vt, 91, (void*)HkCrVS)) != 0) g_oCrVS = (CrShFn)o;
    if ((o = OvPatch(vt, 106, (void*)HkCrPS)) != 0) g_oCrPS = (CrShFn)o;
    Log("fxmap: shader creation hooked (vs %d, ps %d, size fn %d)", g_oCrVS != 0, g_oCrPS != 0, g_shSize != 0);
}
static void ShFxBegin(const char* file)
{
    if (!g_fxMap) return;
    const char* b = file ? file : "?";
    for (int i = 0; i < g_shFxN; i++) if (!_stricmp(g_shFxName[i], b)) { g_shFx = i; return; }
    if (g_shFxN < 2048) { g_shFxName[g_shFxN] = _strdup(b); g_shFx = g_shFxN++; } else g_shFx = -1;
}
// shadershare (default 0; 1 = on): every effect copy makes its own shader objects from the same bytecode (235 effects from 45 files in
// CloseContacts), and the layers below (dgVoodoo, the driver) keep memory for each. Shaders cannot be changed after
// creation, so a second CreateVertexShader / CreatePixelShader with equal bytecode returns the first object (AddRef).
// One reference per distinct shader is kept while the device lives.
struct SsE { DWORD hash, size; void* p; DWORD* code; };
static int g_shShare = 0; static SsE* g_ss[2]; static int g_ssN[2], g_ssCap[2]; static LONG g_ssHits[2]; static void* g_ssDev; static CrShFn g_ssOrig[2];
static HRESULT SsCreate(IDirect3DDevice9* d, const DWORD* fn, void** out, int k)
{
    UINT n = fn && out && d == g_ssDev ? g_shSize(fn) : 0;
    if (!n) return g_ssOrig[k](d, fn, out);
    DWORD h = 2166136261u; for (UINT i = 0; i < n / 4; i++) h = (h ^ fn[i]) * 16777619u;
    for (int i = 0; i < g_ssN[k]; i++)
    {
        SsE& e = g_ss[k][i];
        if (e.hash == h && e.size == n && !memcmp(e.code, fn, n)) { ((IUnknown*)e.p)->AddRef(); *out = e.p; g_ssHits[k]++; return S_OK; }
    }
    HRESULT r = g_ssOrig[k](d, fn, out);
    if (r != S_OK || !*out) return r;
    if (g_ssN[k] == g_ssCap[k]) { int c = g_ssCap[k] ? g_ssCap[k] * 2 : 256; SsE* p = (SsE*)realloc(g_ss[k], c * sizeof(SsE)); if (!p) return r; g_ss[k] = p; g_ssCap[k] = c; }
    SsE e = { h, n, *out, (DWORD*)malloc(n) }; if (!e.code) return r;
    memcpy(e.code, fn, n); ((IUnknown*)e.p)->AddRef(); g_ss[k][g_ssN[k]++] = e;
    return r;
}
static HRESULT __stdcall SsCrVS(IDirect3DDevice9* d, const DWORD* fn, void** out) { return SsCreate(d, fn, out, 0); }
static HRESULT __stdcall SsCrPS(IDirect3DDevice9* d, const DWORD* fn, void** out) { return SsCreate(d, fn, out, 1); }
static void SsInstall(void* dev)
{
    if (!g_shShare || !dev || g_ssDev) return;
    if (HMODULE m = GetModuleHandleA("d3dx9_31.dll")) g_shSize = (ShSizeFn)GetProcAddress(m, "D3DXGetShaderSize");
    if (!g_shSize) return;
    void** vt = *(void***)dev; g_ssOrig[0] = (CrShFn)vt[91]; g_ssOrig[1] = (CrShFn)vt[106]; g_ssDev = dev;
    void* a = OvPatch(vt, 91, (void*)SsCrVS); void* b = OvPatch(vt, 106, (void*)SsCrPS);
    Log("shadershare: shader creation hooked (vs %d, ps %d)", a != 0, b != 0);
}
static void SsReport() { if (g_ssDev) Log("shadershare: vertex shaders %d distinct, %d repeats shared; pixel shaders %d distinct, %d repeats shared", g_ssN[0], g_ssHits[0], g_ssN[1], g_ssHits[1]); }
static const ShRec* ShFind(void* p) { if (!p) return 0; for (int i = g_shN - 1; i >= 0; i--) if (g_sh[i].p == p) return &g_sh[i]; return 0; }
static const char* ShFxOf(void* p) { const ShRec* r = ShFind(p); return !p ? "-" : !r ? "?" : r->fx < 0 ? "(not from an effect file)" : g_shFxName[r->fx]; }
static int ObjIdOf(void* o);             // Render.inc
static void* volatile g_capObj = 0;      // object being drawn (set by Render.inc's DrawObject hook while capturing)

// ---- one-frame capture (F9): per draw call states, pixels drawn (occlusion query), GPU time (timestamp queries) ----
static int g_captureKey = VK_F9;
static volatile int g_capState = 0;           // 0 idle, 1 armed, 2 capturing this frame
struct CapRec { UINT prims, nv; int kind, rt; DWORD rtW, rtH, alpha, src, dst, zen, zw, atest; void *ps, *vs, *tex0, *tex1, *tex2, *vb, *obj; DWORD ret; };
static const int kCap = 2048;
static CapRec g_cap[kCap]; static int g_capN = 0;
static IDirect3DQuery9 *g_qOcc[kCap], *g_qT0[kCap], *g_qT1[kCap], *g_qDis = 0, *g_qFreq = 0;
static bool g_capQ = false, g_capTs = false;
static void* g_capRT[64]; static int g_capRTn = 0;

static void CapCreate(IDirect3DDevice9* d)
{
    if (g_capQ) return;
    g_capQ = true;
    int okO = 0, okT = 0;
    for (int i = 0; i < kCap; i++)
    {
        if (SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_OCCLUSION, &g_qOcc[i]))) okO++;
        if (SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &g_qT0[i])) && SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &g_qT1[i]))) okT++;
    }
    g_capTs = okT == kCap && SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &g_qDis)) && SUCCEEDED(d->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &g_qFreq));
    Log("capture: queries occlusion %d/%d, timestamps %s", okO, kCap, g_capTs ? "yes" : "no");
}

static void CapPre(IDirect3DDevice9* d, UINT prims, UINT nv, int kind, DWORD ret = 0)
{
    if (g_capState != 2 || g_capN >= kCap) return;
    CapRec& r = g_cap[g_capN];
    r.prims = prims; r.nv = nv; r.kind = kind;
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &r.alpha); d->GetRenderState(D3DRS_SRCBLEND, &r.src); d->GetRenderState(D3DRS_DESTBLEND, &r.dst);
    d->GetRenderState(D3DRS_ZENABLE, &r.zen); d->GetRenderState(D3DRS_ZWRITEENABLE, &r.zw); d->GetRenderState(D3DRS_ALPHATESTENABLE, &r.atest);
    IDirect3DPixelShader9* ps = 0; d->GetPixelShader(&ps); r.ps = ps; if (ps) ps->Release();
    IDirect3DVertexShader9* vs = 0; d->GetVertexShader(&vs); r.vs = vs; if (vs) vs->Release();
    IDirect3DBaseTexture9* t = 0; d->GetTexture(0, &t); r.tex0 = t; if (t) t->Release();
    t = 0; d->GetTexture(1, &t); r.tex1 = t; if (t) t->Release();
    t = 0; d->GetTexture(2, &t); r.tex2 = t; if (t) t->Release();
    { IDirect3DVertexBuffer9* vb = 0; UINT o = 0, s = 0; d->GetStreamSource(0, &vb, &o, &s); r.vb = vb; if (vb) vb->Release(); }
    r.ret = ret; r.obj = g_capObj;
    IDirect3DSurface9* rt = 0; d->GetRenderTarget(0, &rt); r.rt = -1; r.rtW = r.rtH = 0;
    if (rt)
    {
        D3DSURFACE_DESC sd; rt->GetDesc(&sd); r.rtW = sd.Width; r.rtH = sd.Height;
        for (int i = 0; i < g_capRTn; i++) if (g_capRT[i] == rt) r.rt = i;
        if (r.rt < 0 && g_capRTn < 64) { g_capRT[g_capRTn] = rt; r.rt = g_capRTn++; }
        rt->Release();
    }
    if (g_qOcc[g_capN]) g_qOcc[g_capN]->Issue(D3DISSUE_BEGIN);
    if (g_capTs) g_qT0[g_capN]->Issue(D3DISSUE_END);
}
static void CapPost()
{
    if (g_capState != 2 || g_capN >= kCap) return;
    if (g_qOcc[g_capN]) g_qOcc[g_capN]->Issue(D3DISSUE_END);
    if (g_capTs) g_qT1[g_capN]->Issue(D3DISSUE_END);
    g_capN++;
}

template <class T> static bool CapGet(IDirect3DQuery9* q, T* out)
{
    DWORD t0 = GetTickCount();
    for (;;)
    {
        HRESULT hr = q->GetData(out, sizeof(T), D3DGETDATA_FLUSH);
        if (hr == S_OK) return true;
        if (hr != S_FALSE || GetTickCount() - t0 > 1000) return false;
    }
}

static int CapCmpGpu(const void* a, const void* b);
static UINT64 g_capDt[kCap]; static DWORD g_capPix[kCap];
static int CapCmpGpu(const void* a, const void* b) { int x = *(const int*)a, y = *(const int*)b; return g_capDt[y] > g_capDt[x] ? 1 : g_capDt[y] < g_capDt[x] ? -1 : 0; }

static void CapWrite()
{
    UINT64 freq = 0; BOOL dis = FALSE;
    if (g_capTs) { CapGet(g_qDis, &dis); CapGet(g_qFreq, &freq); }
    for (int i = 0; i < g_capN; i++)
    {
        g_capPix[i] = 0; g_capDt[i] = 0;
        if (g_qOcc[i]) CapGet(g_qOcc[i], &g_capPix[i]);
        if (g_capTs) { UINT64 a = 0, b = 0; if (CapGet(g_qT0[i], &a) && CapGet(g_qT1[i], &b) && b > a) g_capDt[i] = b - a; }
    }
    char path[MAX_PATH]; _snprintf(path, MAX_PATH, "%sBlackHelm_frame.txt", g_dir);
    FILE* f = fopen(path, "w"); if (!f) return;
    double us = freq ? 1e6 / (double)freq : 0;
    fprintf(f, "frame capture: %d draws, timestamps %s (freq %llu, disjoint %d), render targets %d\n", g_capN, g_capTs ? "yes" : "no", freq, dis, g_capRTn);
    // per render target totals
    for (int r = -1; r < g_capRTn; r++)
    {
        int n = 0; UINT64 dt = 0, pix = 0, pr = 0; DWORD w = 0, h = 0;
        for (int i = 0; i < g_capN; i++) if (g_cap[i].rt == r) { n++; dt += g_capDt[i]; pix += g_capPix[i]; pr += g_cap[i].prims; w = g_cap[i].rtW; h = g_cap[i].rtH; }
        if (n) fprintf(f, "RT %d (%ux%u): draws %d prims %llu pixels %llu gpu %.0f us\n", r, w, h, n, pr, pix, dt * us);
    }
    UINT64 tot = 0; for (int i = 0; i < g_capN; i++) tot += g_capDt[i];
    {   // batching potential: per call site, draws and unique (tex0, tex1, tex2, vs, ps) and (+ vertex buffer)
        DWORD sites[16]; int sn = 0;
        for (int i = 0; i < g_capN; i++) { int j = 0; for (; j < sn; j++) if (sites[j] == g_cap[i].ret) break; if (j == sn && sn < 16) sites[sn++] = g_cap[i].ret; }
        for (int j = 0; j < sn; j++)
        {
            int n = 0, um = 0, umv = 0; UINT pr = 0;
            for (int i = 0; i < g_capN; i++)
            {
                const CapRec& a = g_cap[i]; if (a.ret != sites[j]) continue; n++; pr += a.prims;
                bool seenM = false, seenMV = false;
                for (int k = 0; k < i; k++)
                {
                    const CapRec& b = g_cap[k]; if (b.ret != sites[j]) continue;
                    if (a.tex0 == b.tex0 && a.tex1 == b.tex1 && a.tex2 == b.tex2 && a.vs == b.vs && a.ps == b.ps && a.rt == b.rt) { seenM = true; if (a.vb == b.vb) seenMV = true; }
                }
                um += !seenM; umv += !seenMV;
            }
            HMODULE m = 0; char nm[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)sites[j], &m) && m) GetModuleFileNameA(m, nm, MAX_PATH);
            const char* b = strrchr(nm, 0x5C); b = b ? b + 1 : nm;
            fprintf(f, "site %s+0x%X: draws %d, prims %u, unique materials (tex0,tex1,tex2,vs,ps,rt) %d, unique materials+vertex buffer %d\n", b, sites[j] - (DWORD)m, n, pr, um, umv);
        }
    }
    if (g_fxMap)
    {   // per site: shader objects vs distinct bytecode vs effect files; then per effect file
        fprintf(f, "fxmap: %d shaders recorded from %d effect files\n", g_shN, g_shFxN);
        DWORD sites[16]; int sn = 0;
        for (int i = 0; i < g_capN; i++) { int j = 0; for (; j < sn; j++) if (sites[j] == g_cap[i].ret) break; if (j == sn && sn < 16) sites[sn++] = g_cap[i].ret; }
        for (int j = 0; j < sn; j++)
        {
            int n = 0, nfix = 0, uptr = 0, uhash = 0, ufx = 0, uobj = 0, runs = 0; void* prevPs = (void*)1;
            for (int i = 0; i < g_capN; i++)
            {
                const CapRec& a = g_cap[i]; if (a.ret != sites[j]) continue; n++;
                if (a.ps != prevPs) runs++; prevPs = a.ps;
                if (!a.ps && !a.vs) { nfix++; continue; }
                const ShRec* sa = ShFind(a.ps); bool sp = false, sh = false, sf = false, so = false;
                for (int k = 0; k < i; k++)
                {
                    const CapRec& b = g_cap[k]; if (b.ret != sites[j] || (!b.ps && !b.vs)) continue;
                    const ShRec* sb = ShFind(b.ps);
                    if (b.ps == a.ps && b.vs == a.vs) sp = true;
                    if (sa && sb && sa->hash == sb->hash) sh = true;
                    if (sa && sb && sa->fx == sb->fx) sf = true;
                    if (a.obj && b.obj == a.obj) so = true;
                }
                uptr += !sp; uhash += !sh; ufx += !sf; uobj += a.obj && !so;
            }
            fprintf(f, "fxmap site %04X: draws %d (no shader %d), shader pairs %d, distinct ps bytecode %d, effect files %d, objects %d, ps changes between draws %d\n",
                sites[j] & 0xFFFF, n, nfix, uptr, uhash, ufx, uobj, runs);
        }
        for (int e = -1; e < g_shFxN; e++)
        {
            int n = 0, uptr = 0, uhash = 0, uobj = 0;
            for (int i = 0; i < g_capN; i++)
            {
                const CapRec& a = g_cap[i]; const ShRec* sa = ShFind(a.ps); if (!a.ps || !sa || sa->fx != e) continue; n++;
                bool sp = false, sh = false, so = false;
                for (int k = 0; k < i; k++)
                {
                    const CapRec& b = g_cap[k]; const ShRec* sb = ShFind(b.ps); if (!b.ps || !sb || sb->fx != e) continue;
                    if (b.ps == a.ps) sp = true; if (sb->hash == sa->hash) sh = true; if (a.obj && b.obj == a.obj) so = true;
                }
                uptr += !sp; uhash += !sh; uobj += a.obj && !so;
            }
            if (n) fprintf(f, "fxmap file %s: draws %d, ps objects %d, distinct ps bytecode %d, objects %d\n", e < 0 ? "(not from an effect file)" : g_shFxName[e], n, uptr, uhash, uobj);
        }
        int unk = 0; for (int i = 0; i < g_capN; i++) if (g_cap[i].ps && !ShFind(g_cap[i].ps)) unk++;
        fprintf(f, "fxmap: draws with a pixel shader created before the hook: %d\n", unk);
    }
    fprintf(f, "total gpu in draws %.0f us\n\nheaviest draws (gpu time, then all in order):\n", tot * us);
    static int idx[kCap]; for (int i = 0; i < g_capN; i++) idx[i] = i;
    qsort(idx, g_capN, sizeof(int), CapCmpGpu);
    const char* kinds[4] = { "DP", "DIP", "DPUP", "DIPUP" };
    for (int pass = 0; pass < 2; pass++)
    {
        int lim = pass == 0 ? (g_capN < 40 ? g_capN : 40) : g_capN;
        for (int j = 0; j < lim; j++)
        {
            int i = pass == 0 ? idx[j] : j; const CapRec& c = g_cap[i];
            fprintf(f, "%4d %-5s rt%d %4ux%-4u prims %6u verts %6u pixels %8lu gpu %7.0f us  blend %lu(%lu,%lu) atest %lu z %lu/%lu ps %p vs %p tex %p %p %p vb %p site %04X",
                i, kinds[c.kind & 3], c.rt, c.rtW, c.rtH, c.prims, c.nv, g_capPix[i], g_capDt[i] * us, c.alpha, c.src, c.dst, c.atest, c.zen, c.zw, c.ps, c.vs, c.tex0, c.tex1, c.tex2, c.vb, c.ret & 0xFFFF);
            if (c.obj) fprintf(f, " obj %d", ObjIdOf(c.obj));
            if (g_fxMap) { const ShRec* s = ShFind(c.ps); fprintf(f, " pshash %08lX fx %s", s ? s->hash : 0, ShFxOf(c.ps ? c.ps : c.vs)); }
            fprintf(f, "\n");
        }
        if (pass == 0) fprintf(f, "\nall draws in order:\n");
    }
    fclose(f);
    Log("capture: %d draws written to BlackHelm_frame.txt (gpu in draws %.1f ms)", g_capN, tot * us / 1000.0);
}

// ---- diag=1: where draws come from and how many device state calls a frame makes (and how many are redundant) ----
static bool g_ovDiag = false;
static volatile int g_drawCtx = 0;   // 1 while inside DrawObject (set by Render.inc in diag mode)
struct DSite { DWORD addr; LONG n; };
static DSite g_dSite[256]; static LONG g_dCtxObj = 0;
// draws per render camera (DBProCameraDebug ?GetRenderCamera) and per render target
typedef int (*GetRenderCamFn)();
static GetRenderCamFn g_getRenderCam = 0;
static LONG g_camDraws[32][4]; static void* g_camRT[32][4];
static void CamDrawAdd(IDirect3DDevice9* d)
{
    if (!g_getRenderCam) { HMODULE m = GetModuleHandleA("DBProCameraDebug.dll"); if (m) g_getRenderCam = (GetRenderCamFn)GetProcAddress(m, "?GetRenderCamera@@YAHXZ"); if (!g_getRenderCam) return; }
    int c = g_getRenderCam(); if (c < 0 || c >= 32) c = 31;
    IDirect3DSurface9* rt = 0; d->GetRenderTarget(0, &rt); if (rt) rt->Release();
    for (int i = 0; i < 4; i++) { if (g_camRT[c][i] == rt || !g_camRT[c][i]) { g_camRT[c][i] = rt; g_camDraws[c][i]++; return; } }
}
static void CamDrawReport(LONG frames, IDirect3DDevice9* d)
{
    IDirect3DSurface9* bb = 0; if (d) { d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb); if (bb) bb->Release(); }
    char line[800]; int k = _snprintf(line, sizeof line, "draws: per render camera:");
    for (int c = 0; c < 32; c++) for (int i = 0; i < 4; i++) if (g_camDraws[c][i])
    {
        D3DSURFACE_DESC sd = {}; if (g_camRT[c][i]) ((IDirect3DSurface9*)g_camRT[c][i])->GetDesc(&sd);
        k += _snprintf(line + k, sizeof line - k, " cam %d -> %s %ux%u: %.1f;", c, g_camRT[c][i] == bb ? "backbuffer" : "target", sd.Width, sd.Height, (double)g_camDraws[c][i] / frames);
    }
    Log("%s", line);
    memset(g_camDraws, 0, sizeof g_camDraws); memset(g_camRT, 0, sizeof g_camRT);
}

static void DSiteAdd(DWORD a)
{
    DWORD h = (a * 2654435761u) >> 24;
    for (int i = 0; i < 256; i++, h = (h + 1) & 255)
        if (g_dSite[h].addr == a || !g_dSite[h].addr) { g_dSite[h].addr = a; g_dSite[h].n++; return; }
}
enum { SC_TEX, SC_RS, SC_SS, SC_VS, SC_PS, SC_VSC, SC_PSC, SC_SSRC, SC_IDX, SC_DECL, SC_FVF, SC_XF, SC_N };
static const char* const kScName[SC_N] = { "SetTexture", "SetRenderState", "SetSamplerState", "SetVertexShader", "SetPixelShader",
    "SetVertexShaderConstantF", "SetPixelShaderConstantF", "SetStreamSource", "SetIndices", "SetVertexDeclaration", "SetFVF", "SetTransform" };
static LONGLONG g_drawT = 0;
static LONG g_scN[SC_N], g_scSame[SC_N], g_scRegs[SC_N];
static void* g_scOrig[SC_N]; static LONGLONG g_scT[SC_N];
static float g_shPSC[256][4], g_shVSC[256][4]; static LONG g_scSameRegs[SC_N];
static void* g_curTex[16]; static DWORD g_curRS[256]; static bool g_curRSv[256]; static DWORD g_curSS[16][16];
static void* g_curVS, *g_curPS, *g_curIdx, *g_curDecl; static void* g_curSrc[4]; static UINT g_curOff[4], g_curStr[4];
static HRESULT __stdcall HkSetTexture(IDirect3DDevice9* d, DWORD s, IDirect3DBaseTexture9* x)
{ g_scN[SC_TEX]++; if (s < 16) { if (g_curTex[s] == x) g_scSame[SC_TEX]++; g_curTex[s] = x; }
  LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*))g_scOrig[SC_TEX])(d, s, x); QueryPerformanceCounter(&qb); g_scT[SC_TEX] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetRS(IDirect3DDevice9* d, D3DRENDERSTATETYPE s, DWORD v)
{ g_scN[SC_RS]++; if (s < 256) { if (g_curRSv[s] && g_curRS[s] == v) g_scSame[SC_RS]++; g_curRS[s] = v; g_curRSv[s] = true; }
  LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD))g_scOrig[SC_RS])(d, s, v); QueryPerformanceCounter(&qb); g_scT[SC_RS] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetSS(IDirect3DDevice9* d, DWORD st, D3DSAMPLERSTATETYPE s, DWORD v)
{ g_scN[SC_SS]++; if (st < 16 && s < 16) { if (g_curSS[st][s] == v + 1) g_scSame[SC_SS]++; g_curSS[st][s] = v + 1; }
  LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD))g_scOrig[SC_SS])(d, st, s, v); QueryPerformanceCounter(&qb); g_scT[SC_SS] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetVS(IDirect3DDevice9* d, IDirect3DVertexShader9* x)
{ g_scN[SC_VS]++; if (g_curVS == x) g_scSame[SC_VS]++; g_curVS = x; LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, IDirect3DVertexShader9*))g_scOrig[SC_VS])(d, x); QueryPerformanceCounter(&qb); g_scT[SC_VS] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetPS(IDirect3DDevice9* d, IDirect3DPixelShader9* x)
{ g_scN[SC_PS]++; if (g_curPS == x) g_scSame[SC_PS]++; g_curPS = x; LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, IDirect3DPixelShader9*))g_scOrig[SC_PS])(d, x); QueryPerformanceCounter(&qb); g_scT[SC_PS] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetVSC(IDirect3DDevice9* d, UINT r, const float* p, UINT n)
{ g_scN[SC_VSC]++; g_scRegs[SC_VSC] += n; if (r + n <= 256 && p) { if (!memcmp(g_shVSC[r], p, n * 16)) g_scSameRegs[SC_VSC] += n; memcpy(g_shVSC[r], p, n * 16); } LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, UINT, const float*, UINT))g_scOrig[SC_VSC])(d, r, p, n); QueryPerformanceCounter(&qb); g_scT[SC_VSC] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetPSC(IDirect3DDevice9* d, UINT r, const float* p, UINT n)
{ g_scN[SC_PSC]++; g_scRegs[SC_PSC] += n; if (r + n <= 256 && p) { if (!memcmp(g_shPSC[r], p, n * 16)) g_scSameRegs[SC_PSC] += n; memcpy(g_shPSC[r], p, n * 16); } LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, UINT, const float*, UINT))g_scOrig[SC_PSC])(d, r, p, n); QueryPerformanceCounter(&qb); g_scT[SC_PSC] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetSrc(IDirect3DDevice9* d, UINT s, IDirect3DVertexBuffer9* x, UINT o, UINT st)
{ g_scN[SC_SSRC]++; if (s < 4) { if (g_curSrc[s] == x && g_curOff[s] == o && g_curStr[s] == st) g_scSame[SC_SSRC]++; g_curSrc[s] = x; g_curOff[s] = o; g_curStr[s] = st; }
  LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, UINT, IDirect3DVertexBuffer9*, UINT, UINT))g_scOrig[SC_SSRC])(d, s, x, o, st); QueryPerformanceCounter(&qb); g_scT[SC_SSRC] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetIdx(IDirect3DDevice9* d, IDirect3DIndexBuffer9* x)
{ g_scN[SC_IDX]++; if (g_curIdx == x) g_scSame[SC_IDX]++; g_curIdx = x; LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, IDirect3DIndexBuffer9*))g_scOrig[SC_IDX])(d, x); QueryPerformanceCounter(&qb); g_scT[SC_IDX] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetDecl(IDirect3DDevice9* d, IDirect3DVertexDeclaration9* x)
{ g_scN[SC_DECL]++; if (g_curDecl == x) g_scSame[SC_DECL]++; g_curDecl = x; LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, IDirect3DVertexDeclaration9*))g_scOrig[SC_DECL])(d, x); QueryPerformanceCounter(&qb); g_scT[SC_DECL] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetFVF(IDirect3DDevice9* d, DWORD x)
{ g_scN[SC_FVF]++; g_curDecl = 0; LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, DWORD))g_scOrig[SC_FVF])(d, x); QueryPerformanceCounter(&qb); g_scT[SC_FVF] += qb.QuadPart - qa.QuadPart; return hr; }
static HRESULT __stdcall HkSetXf(IDirect3DDevice9* d, D3DTRANSFORMSTATETYPE s, const D3DMATRIX* m)
{ g_scN[SC_XF]++; LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa); HRESULT hr = ((HRESULT(__stdcall*)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*))g_scOrig[SC_XF])(d, s, m); QueryPerformanceCounter(&qb); g_scT[SC_XF] += qb.QuadPart - qa.QuadPart; return hr; }
static const int kScSlot[SC_N] = { 65, 57, 69, 92, 107, 94, 109, 100, 104, 87, 89, 44 };
static void* const kScHook[SC_N] = { (void*)HkSetTexture, (void*)HkSetRS, (void*)HkSetSS, (void*)HkSetVS, (void*)HkSetPS, (void*)HkSetVSC,
    (void*)HkSetPSC, (void*)HkSetSrc, (void*)HkSetIdx, (void*)HkSetDecl, (void*)HkSetFVF, (void*)HkSetXf };

static void SfInstall(void** vt); static void SfReport(LONG frames);
static void DiagDrawReport(LONG frames)
{
    SfReport(frames);
    if (!g_ovDiag || frames <= 0) return;
    char line[1400]; double totMs = 0; int k = _snprintf(line, sizeof line, "draws: per frame state calls (redundant):");
    for (int i = 0; i < SC_N; i++)
    {
        LONG n = InterlockedExchange(&g_scN[i], 0), s = InterlockedExchange(&g_scSame[i], 0), r = InterlockedExchange(&g_scRegs[i], 0), sr = InterlockedExchange(&g_scSameRegs[i], 0);
        LARGE_INTEGER qf; QueryPerformanceFrequency(&qf); double ms = g_scT[i] * 1000.0 / qf.QuadPart / frames; g_scT[i] = 0; totMs += ms;
        if (!n) continue;
        k += _snprintf(line + k, sizeof line - k, " %s %.0f %.2fms", kScName[i], (double)n / frames, ms);
        if (r) k += _snprintf(line + k, sizeof line - k, " [%.0f regs, same %.0f]", (double)r / frames, (double)sr / frames);
        else if (i != SC_FVF && i != SC_XF) k += _snprintf(line + k, sizeof line - k, " (%.0f)", (double)s / frames);
        k += _snprintf(line + k, sizeof line - k, ";");
    }
    Log("%s | total %.2f ms", line, totMs);
    DSite top[10] = {}; LONG all = 0;
    for (int i = 0; i < 256; i++)
    {
        DSite s = g_dSite[i]; if (!s.addr) continue; all += s.n;
        for (int j = 0; j < 10; j++) if (s.n > top[j].n) { for (int q = 9; q > j; q--) top[q] = top[q - 1]; top[j] = s; break; }
    }
    LARGE_INTEGER qf2; QueryPerformanceFrequency(&qf2); double dms = g_drawT * 1000.0 / qf2.QuadPart / frames; g_drawT = 0;
    k = _snprintf(line, sizeof line, "draws: per frame %.0f (%.2f ms inside draw calls), inside DrawObject %.0f | by call site:", (double)all / frames, dms, (double)g_dCtxObj / frames);
    for (int j = 0; j < 10 && top[j].n; j++)
    {
        HMODULE m = 0; char nm[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)top[j].addr, &m) && m)
        { GetModuleFileNameA(m, nm, MAX_PATH); }
        const char* b = strrchr(nm, '\\'); b = b ? b + 1 : nm;
        k += _snprintf(line + k, sizeof line - k, " %s+0x%X %.0f;", b, top[j].addr - (DWORD)m, (double)top[j].n / frames);
    }
    Log("%s", line);
    CamDrawReport(frames, g_ovVtbl ? g_ovDev : 0);
    memset(g_dSite, 0, sizeof g_dSite); g_dCtxObj = 0;
}

static void RCount(UINT prims) { g_rDraws++; g_rPrims += prims; if (prims < 16) g_rSmall++; if ((LONG)prims > g_rMaxPrims) g_rMaxPrims = prims; }
static HRESULT __stdcall HkDP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, UINT n) { if (g_ovDiag) { DSiteAdd((DWORD)_ReturnAddress()); CamDrawAdd(d); if (g_drawCtx) g_dCtxObj++; } RCount(n); CapPre(d, n, 0, 0, (DWORD)_ReturnAddress()); LARGE_INTEGER qa, qb; if (g_ovDiag) QueryPerformanceCounter(&qa); HRESULT h = g_oDP(d, t, a, n); if (g_ovDiag) { QueryPerformanceCounter(&qb); g_drawT += qb.QuadPart - qa.QuadPart; } CapPost(); return h; }
static HRESULT __stdcall HkDIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT b, UINT mi, UINT nv, UINT si, UINT n) { if (g_ovDiag) { DSiteAdd((DWORD)_ReturnAddress()); CamDrawAdd(d); if (g_drawCtx) g_dCtxObj++; } RCount(n); CapPre(d, n, nv, 1, (DWORD)_ReturnAddress()); LARGE_INTEGER qa, qb; if (g_ovDiag) QueryPerformanceCounter(&qa); HRESULT h = g_oDIP(d, t, b, mi, nv, si, n); if (g_ovDiag) { QueryPerformanceCounter(&qb); g_drawT += qb.QuadPart - qa.QuadPart; } CapPost(); return h; }
static HRESULT __stdcall HkDPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT n, const void* v, UINT st) { if (g_ovDiag) { DSiteAdd((DWORD)_ReturnAddress()); CamDrawAdd(d); if (g_drawCtx) g_dCtxObj++; } RCount(n); CapPre(d, n, 0, 2, (DWORD)_ReturnAddress()); LARGE_INTEGER qa, qb; if (g_ovDiag) QueryPerformanceCounter(&qa); HRESULT h = g_oDPUP(d, t, n, v, st); if (g_ovDiag) { QueryPerformanceCounter(&qb); g_drawT += qb.QuadPart - qa.QuadPart; } CapPost(); return h; }
static HRESULT __stdcall HkDIPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT mi, UINT nv, UINT n, const void* i, D3DFORMAT f, const void* v, UINT st) { if (g_ovDiag) { DSiteAdd((DWORD)_ReturnAddress()); CamDrawAdd(d); if (g_drawCtx) g_dCtxObj++; } RCount(n); CapPre(d, n, nv, 3, (DWORD)_ReturnAddress()); LARGE_INTEGER qa, qb; if (g_ovDiag) QueryPerformanceCounter(&qa); HRESULT h = g_oDIPUP(d, t, mi, nv, n, i, f, v, st); if (g_ovDiag) { QueryPerformanceCounter(&qb); g_drawT += qb.QuadPart - qa.QuadPart; } CapPost(); return h; }
static HRESULT __stdcall HkSRT(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9* s) { g_rRT++; return g_oSRT(d, i, s); }
static void* OvPatch(void** vt, int slot, void* fn)
{
    if (vt[slot] == fn) return 0;
    DWORD old; if (!VirtualProtect(&vt[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return 0;
    void* o = vt[slot]; vt[slot] = fn; VirtualProtect(&vt[slot], sizeof(void*), old, &old);
    return o;
}


// 3x5 glyphs, rows top->bottom, 3 bits each (bit 2 = left)
static const char* kGlyphChars = "0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ=:/-.";
static const unsigned char kGlyphs[][5] = {
    {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},{7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{7,5,7,5,7},{7,5,7,1,7},
    {0,0,0,0,0},
    {2,5,7,5,5},{6,5,6,5,6},{7,4,4,4,7},{6,5,5,5,6},{7,4,6,4,7},{7,4,6,4,4},{7,4,5,5,7},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,7},
    {5,5,6,5,5},{4,4,4,4,7},{5,7,7,5,5},{6,5,5,5,5},{7,5,5,5,7},{7,5,7,4,4},{7,5,5,7,1},{6,5,6,5,5},{7,4,7,1,7},{7,2,2,2,2},
    {5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},{5,5,2,2,2},{7,1,2,4,7},
    {0,7,0,7,0},{0,2,0,2,0},{1,1,2,4,4},{0,0,7,0,0},{0,0,0,0,2} };

static int OvAddText(D3DRECT* r, int n, int max, int x, int y, const char* s, int sc)
{
    for (; *s && n < max - 15; s++, x += 4 * sc)
    {
        char c = *s; if (c >= 'a' && c <= 'z') c -= 32;
        const char* k = strchr(kGlyphChars, c); if (!k) continue;
        const unsigned char* g = kGlyphs[k - kGlyphChars];
        for (int row = 0; row < 5; row++)
            for (int col = 0; col < 3; col++)
                if (g[row] & (4 >> col))
                {
                    D3DRECT& q = r[n++];
                    q.x1 = x + col * sc; q.y1 = y + row * sc; q.x2 = q.x1 + sc; q.y2 = q.y1 + sc;
                }
    }
    return n;
}

static void OvDraw(IDirect3DDevice9* dev)
{
    DWORD now = GetTickCount();
    if (!g_ovTick) g_ovTick = now;
    if (now - g_ovTick >= 1000)
    {
        float k = 1000.0f / (now - g_ovTick);
        g_ovFps = (int)(g_ovFrames * k + 0.5f); g_ovTestsS = (int)(g_ovTests * k); g_ovZoneS = (int)(g_ovZone * k);
        g_ovLostS = g_ovLost;
        int fr = g_ovFrames ? g_ovFrames : 1;
        g_rsDC = g_rDraws / fr; g_rsTri = (int)(g_rPrims / fr); g_rsRT = g_rRT / fr; g_rsSmall = g_rSmall / fr; g_rsMax = g_rMaxPrims;
        g_rsGpu = g_qpf.QuadPart ? (float)(g_rPresentT * 1000.0 / g_qpf.QuadPart / fr) : 0;
        g_rsCpu = g_qpf.QuadPart ? (float)((g_rFrameT - g_rPresentT) * 1000.0 / g_qpf.QuadPart / fr) : 0;
        double q = g_qpf.QuadPart ? 1000.0 / g_qpf.QuadPart : 0;
        Log("render: FPS %d | per frame: draws %d (small<16 prims %d), prims %d, RT sets %d, CPU %.1f ms, in Present %.1f ms | biggest draw %d prims | Sync without Present %.1f ms, outside Sync %.1f ms, worst frame %.1f ms",
            g_ovFps, g_rsDC, g_rsSmall, g_rsTri, g_rsRT, g_rsCpu, g_rsGpu, g_rsMax,
            g_rSyncT ? (g_rSyncT - g_rPresentT) * q / fr : 0.0, g_rSyncT ? (g_rFrameT - g_rSyncT) * q / fr : 0.0, g_rWorstT * q);
        g_rDraws = g_rSmall = g_rRT = g_rMaxPrims = 0; g_rPrims = g_rPresentT = g_rFrameT = g_rSyncT = g_rWorstT = 0;
        g_ovFrames = g_ovTests = g_ovZone = g_ovLost = 0; g_ovTick = now;
    }
    char l1[32], l2[64];
    _snprintf(l1, sizeof(l1), "FPS %d%s", g_ovFps, g_optOn ? "" : " OPT OFF");
    _snprintf(l2, sizeof(l2), "PT %d ZN %d PB %s DD %d%s", g_ovTestsS, g_ovZoneS, g_enabled ? "ON" : "OFF", g_dedupe,
        g_dedupe == 2 ? "" : "");
    char l3[96];
    _snprintf(l3, sizeof(l3), "DC %d TRI %dK RT %d CPU %.1f GPU %.1f%s", g_rsDC, g_rsTri / 1000, g_rsRT, g_rsCpu, g_rsGpu, "");
    if (g_dedupe == 2) { size_t k = strlen(l3); _snprintf(l3 + k, sizeof(l3) - k, " LOST %d", g_ovLostS); }

    IDirect3DSurface9 *bb = 0, *oldRT = 0;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return;
    D3DSURFACE_DESC d; bb->GetDesc(&d);
    D3DVIEWPORT9 oldVp; dev->GetViewport(&oldVp);
    DWORD scissor = 0; dev->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissor);
    dev->GetRenderTarget(0, &oldRT);
    dev->SetRenderTarget(0, bb);
    D3DVIEWPORT9 vp = { 0, 0, d.Width, d.Height, 0.0f, 1.0f }; dev->SetViewport(&vp);
    if (scissor) dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

    int sc = g_ovScale, big = sc * 2, x = 8, y = 8;
    int w1 = (int)strlen(l1) * 4 * big, w2 = (int)strlen(l2) * 4 * sc, w3 = (int)strlen(l3) * 4 * sc;
    int w = w1 > w2 ? w1 : w2; if (w3 > w) w = w3;
    int h = 6 * big + 12 * sc + 4;
    D3DRECT bg = { x - 4, y - 4, x + w + 4, y + h + 4 };
    dev->Clear(1, &bg, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 0), 1.0f, 0);
    static D3DRECT r[1500];
    int n = OvAddText(r, 0, 1500, x, y, l1, big);
    D3DCOLOR col = g_ovFps >= 50 ? D3DCOLOR_ARGB(255, 80, 255, 80) : g_ovFps >= 30 ? D3DCOLOR_ARGB(255, 255, 220, 60) : D3DCOLOR_ARGB(255, 255, 70, 70);
    if (n) dev->Clear(n, r, D3DCLEAR_TARGET, col, 1.0f, 0);
    n = OvAddText(r, 0, 1500, x, y + 6 * big + 2, l2, sc);
    n = OvAddText(r, n, 1500, x, y + 6 * big + 6 * sc + 4, l3, sc);
    if (n) dev->Clear(n, r, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 230, 230, 230), 1.0f, 0);

    if (scissor) dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    if (oldRT) { dev->SetRenderTarget(0, oldRT); oldRT->Release(); }
    dev->SetViewport(&oldVp);
    bb->Release();
}

// ---- shot (ini "shot=N", "shotname=X"): at Present number N, save the back buffer (before the
// overlay draws) of 2 consecutive frames to BlackHelm_shot_X_1.bmp / _2.bmp. For A/B image comparison. ----
static int g_shotSec = 0; static char g_shotName[32] = "a";
static DWORD g_shotT0 = 0; static int g_shotDone = 0;
static void ShotSave(IDirect3DDevice9* dev, int k)
{
    IDirect3DSurface9 *bb = 0, *sys = 0;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) { Log("shot: no back buffer"); return; }
    D3DSURFACE_DESC sd; bb->GetDesc(&sd);
    HRESULT h = dev->CreateOffscreenPlainSurface(sd.Width, sd.Height, sd.Format, D3DPOOL_SYSTEMMEM, &sys, 0);
    if (SUCCEEDED(h)) h = dev->GetRenderTargetData(bb, sys);
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(h) && SUCCEEDED(sys->LockRect(&lr, 0, D3DLOCK_READONLY)))
    {
        char path[MAX_PATH]; _snprintf(path, MAX_PATH, "%sBlackHelm_shot_%s_%d.bmp", g_dir, g_shotName, k);
        FILE* f = fopen(path, "wb");
        if (f)
        {
            DWORD rowB = sd.Width * 3, pad = (4 - rowB % 4) % 4, img = (rowB + pad) * sd.Height;
            BITMAPFILEHEADER fh = {}; BITMAPINFOHEADER ih = {};
            fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + img;
            ih.biSize = sizeof ih; ih.biWidth = sd.Width; ih.biHeight = sd.Height; ih.biPlanes = 1; ih.biBitCount = 24;
            fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
            BYTE* row = (BYTE*)malloc(rowB + pad); memset(row, 0, rowB + pad);
            for (int y = (int)sd.Height - 1; y >= 0; y--)
            {
                const BYTE* s = (const BYTE*)lr.pBits + y * lr.Pitch;
                for (UINT x = 0; x < sd.Width; x++) { row[x * 3] = s[x * 4]; row[x * 3 + 1] = s[x * 4 + 1]; row[x * 3 + 2] = s[x * 4 + 2]; }
                fwrite(row, rowB + pad, 1, f);
            }
            free(row); fclose(f);
            Log("shot: %s (%ux%u format %d, frame %ld)", path, sd.Width, sd.Height, sd.Format, g_frameTotal);
        }
        sys->UnlockRect();
    }
    else Log("shot: copy failed hr=%08X format %d", h, sd.Format);
    if (sys) sys->Release(); bb->Release();
}

// testslow=1 (test only): no frame is shorter than g_slowMs; the test script finds the address in the log and changes the value while the game runs
static int g_testSlow = 0; static volatile float g_slowMs = 0;
static void TestSlow()
{
    static LARGE_INTEGER last, f; LARGE_INTEGER t; if (!f.QuadPart) { QueryPerformanceFrequency(&f); Log("test: frame time at %p", (void*)&g_slowMs); }
    do QueryPerformanceCounter(&t); while ((t.QuadPart - last.QuadPart) * 1000.0 / f.QuadPart < g_slowMs);
    last = t;
}
static int g_hitchMs = 0; static void HitchCheck(LONGLONG from, LONGLONG to, double ms);   // Profiler.inc
static void OptPoll();
static HRESULT __stdcall OvPresent(IDirect3DDevice9* dev, const RECT* a, const RECT* b, HWND w, const RGNDATA* rg)
{
    if (g_shotSec && g_shotDone < 2)
    {
        if (g_frameTotal >= g_shotSec) { g_shotDone++; __try { ShotSave(dev, g_shotDone); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("shot: exception"); } }
    }
    g_ovFrames++; g_frameTotal++; if (g_frameTotal == 2) TexFirstFrame(); TexFramePublic();
    g_mainTid = GetCurrentThreadId();
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    if (g_rLastPresent) { LONGLONG ft = t0.QuadPart - g_rLastPresent; g_rFrameT += ft; if (ft > g_rWorstT) g_rWorstT = ft; if (g_hitchMs > 0) HitchCheck(g_rLastPresent, t0.QuadPart, ft * 1000.0 / g_qpf.QuadPart); }
    g_rLastPresent = t0.QuadPart;
    bool capDone = false;
    if (g_capState == 2) { g_capState = 0; if (g_capTs) g_qDis->Issue(D3DISSUE_END); capDone = true; }
    if (g_overlay) { __try { OvDraw(dev); } __except (EXCEPTION_EXECUTE_HANDLER) { g_overlay = false; Log("overlay: exception, overlay off"); } }
    LARGE_INTEGER t1; QueryPerformanceCounter(&t1);
    if (g_testSlow) TestSlow();
    HRESULT hr = g_origPresent(dev, a, b, w, rg);
    OptPoll();
    LARGE_INTEGER t2; QueryPerformanceCounter(&t2);
    g_rPresentT += t2.QuadPart - t1.QuadPart;
    if (capDone) { __try { CapWrite(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("capture: exception while writing"); } }
    if (g_capState == 1)
    {
        __try { CapCreate(dev); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        g_capN = 0; g_capRTn = 0;
        if (g_capTs) { g_qDis->Issue(D3DISSUE_BEGIN); g_qFreq->Issue(D3DISSUE_END); }
        g_capState = 2;
    }
    return hr;
}

// called from the hooks about once per tick: (re)install the Present hook when the device appears or changes
static void OvEnsure()
{
    if (!g_overlay && !g_frameHook) return;
    static DWORD last = 0; DWORD t = GetTickCount();
    if (t - last < 1000 && g_ovVtbl) return;
    last = t;
    typedef IDirect3DDevice9* (__cdecl* GetDevFn)();
    static GetDevFn getDev = 0;
    if (!getDev) { HMODULE m = GetModuleHandleA("DBProSetupDebug.dll"); if (m) getDev = (GetDevFn)GetProcAddress(m, "?GetDirect3DDevice@@YAPAUIDirect3DDevice9@@XZ"); }
    static int warn = 0;
    if (!getDev) { if (!(warn & 1)) { warn |= 1; Log("overlay: ?GetDirect3DDevice not found in DBProSetupDebug.dll"); } return; }
    IDirect3DDevice9* dev = getDev();
    if (!dev) { if (!(warn & 2)) { warn |= 2; Log("overlay: GetDirect3DDevice returned NULL (will retry)"); } return; }
    void** vt = *(void***)dev;
    if (vt[17] == (void*)OvPresent) { g_ovVtbl = vt; return; }
    DWORD old;
    if (!VirtualProtect(&vt[17], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return;
    g_origPresent = (PresentFn)vt[17];
    vt[17] = (void*)OvPresent;
    VirtualProtect(&vt[17], sizeof(void*), old, &old);
    g_ovVtbl = vt;
    void* o;
    if (g_drawHooks)
    {
    if ((o = OvPatch(vt, 37, (void*)HkSRT)) != 0) g_oSRT = (SRTFn)o;
    if ((o = OvPatch(vt, 81, (void*)HkDP)) != 0) g_oDP = (DPFn)o;
    if ((o = OvPatch(vt, 82, (void*)HkDIP)) != 0) g_oDIP = (DIPFn)o;
    if ((o = OvPatch(vt, 83, (void*)HkDPUP)) != 0) g_oDPUP = (DPUPFn)o;
    if ((o = OvPatch(vt, 84, (void*)HkDIPUP)) != 0) g_oDIPUP = (DIPUPFn)o;
    }
    if (g_ovDiag)
        for (int i = 0; i < SC_N; i++) if ((o = OvPatch(vt, kScSlot[i], kScHook[i])) != 0) g_scOrig[i] = o;
    g_ovDev = dev;
    if (g_ovDiag) SfInstall(vt);
    g_ovDev = dev;
    Log("overlay: Present hooked (device %p, vtable %p), text %s, draw counters %s", dev, vt, g_overlay ? "on" : "off", g_drawHooks ? "on" : "off");
}
