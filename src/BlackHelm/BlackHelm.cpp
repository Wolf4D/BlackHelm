// BlackHelm.dll - runtime extension for BIMA (FPS Creator / Black Ice Mod Advanced) engine.
//
// Feature 1: portalblock - closed doors block static portals.
//   FPI:  portalblock=1   -> this entity is a closed door 100 units wide (one cell)
//         portalblock=N   -> N>=2: door half-width N units
//         portalblock=0   -> unblock
//   v2 (occluder): the door is a rectangle in its wall plane (plane = the 100-unit grid line the entity
//   stands on, +-2; height = the entity's layer [floor, floor+100]). A portal is skipped when, seen from
//   the eye of the current traversal, all its corners lie behind the door plane (or on it) and project
//   inside the rectangle. This needs no portal in the doorway itself. If the plane cannot be inferred
//   (entity not on a grid line), the v1 test is used: portal centre within radius 60 / N.
//   See-through (glass) doors are detected by their texture alpha and never block (glassdoors=1, GlassDoor.inc).
//   The engine (patched by tools/patch_portalblock.py) calls
//   BH_PortalBlock(e, x, y, z, value) via DBPro "call dll".
//
// Hooks in DBProBasic3DDebug.dll (md5 50bcbb4e482d71b0f9cbc323a5badfc1, same in BIMA v3.4 and v3.5):
//   RVA 0x3f207  call PortalBoxInFrustum   (portal traversal #1, all depths)
//   RVA 0x427dc  call PortalBoxInFrustum   (portal traversal #2, depth > 0)
//   RVA 0x427a8  cmp [ebp+18h],0 / jbe     (portal traversal #2, depth 0 skips the box test)
//   Portal struct: +0x24 centre xyz, +0x30 half-size xyz (floats).
//   Eye of the traversal: site 1 (CUniverse method, frame ebp, this at [ebp-8]): [[this+0x74]+0xa4];
//   site 2 and depth 0 (function 0x42561): first argument [ebp+8] is a D3DXVECTOR3* eye.
//
// Settings: BlackHelm.ini next to the exe (optional)
//   [BlackHelm]
//   log=1          write BlackHelm.log
//   debugkey=1     togglekey toggles portal blocking on/off (A/B testing), dumpkey dumps the portal graph
//   togglekey=118  virtual-key code, default F7 (0x76=118); dumpkey=119 default F8 (0x77)
//   blocking=1     start state of the F7 toggle (0: portal blocking off from the start)
//   glassdoors=1   a door whose model has see-through texels does not block portals (GlassDoor.inc)
//   leveladvfix=1  keep one `leveladv=` line in setup.ini at start (nextlevel adds a line each time; LevelAdv.inc)
//   benchopen=e,x,y,z  test (with benchcam): lift entity e's portal block and hide objects near (x,y,z) every frame
//                  (F9/F10 are quicksave/quickload in Slipgate setuplevel.fpi - do not use them)
//   skiphidden=1   do not run DrawObject (world matrix) for hidden objects (Render.inc)
//   effcache=1     skip the script's SetEffectConstantV when the value is unchanged (Render.inc)
//   animonce=1     rebuild an object's animation once per frame, not once per render camera
//   postpass=0     1: camera 3 skips the engine's all-object/all-mesh update passes already done for camera 0
//   skippostuniverse=0  1: camera 3 (postcamera=3) does not re-render the level that post-processing overwrites
//   benchcam=x,y,z[,yaw]  test only: render every frame from that point (turning 10 deg/s without yaw)
//   peekthrottle=1000  us; skip PeekMessage syscalls right after an empty queue (Diag.inc)
//   peekframe=1    after an empty message queue, look again only in the next frame (or after 16 ms)
//   fxnosave=4     d3dx effects do not save/restore sampler states (1 = all states: breaks the picture)
//   unisort=0      1: draw the level's static pieces sorted by effect after the portal walk (FxReuse.inc)
//   fxreuse=0      1 (with unisort): keep a single-pass effect open across neighbouring pieces; 2: only Begin/End
//   fxmap=0        diag: F9 capture names each draw's effect file and object
//   existhot=100   a path asked this many times in a row with the same answer is answered from memory
//   existfast=1    file-exist checks use GetFileAttributes instead of opening the file (always fresh)
//   samecursor=1   skip the game's SetCursorPos when the cursor is already there (each call costs a mouse move message)
//   diag=0         1: per-5 s counters (message pump, files, draws, device state calls, effect constants)

#include <windows.h>
#include <stdio.h>
#include <math.h>

static const char* kTargetDll = "DBProBasic3DDebug.dll";
static const DWORD RVA_BOXTEST = 0x2097e;
static const DWORD RVA_CALL1 = 0x3f207;
static const DWORD RVA_CALL2 = 0x427dc;
static const DWORD RVA_DEPTH0 = 0x427a8;   // 83 7D 18 00 76 55
static const DWORD RVA_DEPTH_POS = 0x427ae; // continue with box test
static const DWORD RVA_SKIP = 0x428cb;      // skip this portal
static const DWORD RVA_ACCEPT0 = 0x42803;   // depth 0: accept portal (original jbe target)

typedef bool(__cdecl* BoxTestFn)(DWORD, float, float, float, float, float, float);

static BoxTestFn g_origBoxTest = 0;
static DWORD g_addrDepthPos = 0, g_addrSkip = 0, g_addrAccept0 = 0;
static bool g_hooked = false;
static bool g_enabled = true;
static volatile int g_optOn = 1;   // 0 = the speed-ups are switched off for the moment (Switch.inc)
static bool g_log = false;
static bool g_debugKey = false;
static int g_toggleKey = VK_F7, g_dumpKey = VK_F8;
static bool g_portalList = false; // ini portallist=1: write BlackHelm_portals.txt (slow: linear scan per test)
static LARGE_INTEGER g_qpf;
static volatile LONGLONG g_tHook = 0, g_tOrig = 0; // QPC ticks spent in our hook code / in the engine box test
static bool g_dumpRaw = false;   // ini dumpraw=1: raw area fields in the dump
static int g_autoDump = 0;
static int g_autoCap = 0;        // ini autocapture=N: capture one frame N seconds after the first portal test       // ini autodump=N: dump the universe N seconds after the first portal test
static DWORD g_firstTest = 0;
static char g_dir[MAX_PATH];
static BYTE g_saved1[5], g_saved2[5], g_saved3[6];

struct Blocker {
    int e; float x, y, z, r; bool used; bool reported;
    bool rect; int axis, lat; float plane, lc, half, y0, y1;   // occluder rectangle (v2)
};
static const int kMaxBlockers = 256;
static Blocker g_blk[kMaxBlockers];
static int g_blkCount = 0; // number of used entries (for fast exit)
static CRITICAL_SECTION g_cs;

static void Log(const char* fmt, ...)
{
    if (!g_log) return;
    char path[MAX_PATH];
    _snprintf(path, MAX_PATH, "%sBlackHelm.log", g_dir);
    FILE* f = fopen(path, "a");
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f);
    fclose(f);
}

static BYTE* g_base = 0;
static const DWORD RVA_UNIVERSE_PTR = 0xbbc24; // CUniverse* global (see BuildNodeTreePortals)
#include "Dedupe.inc"
#include "Overlay.inc"
#include "StateFilter.inc"
#include "Profiler.inc"

// dumpkey (F8): dump the whole area/portal graph of the static universe to BlackHelm_universe.txt
// Layout (reverse-engineered, MSVC vector: begin at +0x0C, end at +0x10 of the vector object):
//   universe+0x1b4 : vector<Area*>     area+0x70 : vector<Portal*>
//   portal+0x00 : target area index, +0x24 centre xyz, +0x30 half-size xyz, +0x3c..+0x6b four corners
static int DumpUniverseImpl(FILE* f)
{
    BYTE* u = *(BYTE**)(g_base + RVA_UNIVERSE_PTR);
    if (!u) { fprintf(f, "universe pointer is NULL\n"); return 0; }
    BYTE** ab = *(BYTE***)(u + 0x1b4 + 0x0c);
    BYTE** ae = *(BYTE***)(u + 0x1b4 + 0x10);
    int na = (int)(ae - ab);
    fprintf(f, "universe=%p areas=%d\n", u, na);
    if (na < 0 || na > 100000) return 0;
    int total = 0;
    for (int i = 0; i < na; i++)
    {
        BYTE* a = ab[i];
        if (!a) { fprintf(f, "area %d NULL\n", i); continue; }
        BYTE** pb = *(BYTE***)(a + 0x70 + 0x0c);
        BYTE** pe = *(BYTE***)(a + 0x70 + 0x10);
        int np = (int)(pe - pb);
        fprintf(f, "area %d portals=%d (count field %d)\n", i, np, *(int*)(a + 0x6c));
        if (g_dumpRaw)
        {
            fprintf(f, "  RAW");
            for (int o = 0; o < 0x6c; o += 4)
            {
                float v = *(float*)(a + o); int iv = *(int*)(a + o);
                if (iv > -100000 && iv < 100000) fprintf(f, " %02x:i%d", o, iv);
                else fprintf(f, " %02x:%.1f", o, v);
            }
            fprintf(f, "\n");
        }
        for (int k = 0; k < np && k < 1000; k++)
        {
            BYTE* p = pb[k];
            if (!p) continue;
            float* c = (float*)(p + 0x24); float* h = (float*)(p + 0x30);
            float* q = (float*)(p + 0x3c);
            fprintf(f, "  P -> area %d  c=(%.1f %.1f %.1f) h=(%.1f %.1f %.1f)  corners=(%.0f %.0f %.0f)(%.0f %.0f %.0f)(%.0f %.0f %.0f)(%.0f %.0f %.0f)\n",
                *(int*)p, c[0], c[1], c[2], h[0], h[1], h[2],
                q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], q[9], q[10], q[11]);
            total++;
        }
    }
    return total;
}

static void DumpUniverse()
{
    char path[MAX_PATH]; _snprintf(path, MAX_PATH, "%sBlackHelm_universe.txt", g_dir);
    FILE* f = fopen(path, "w");
    if (!f) return;
    int n = -1;
    __try { n = DumpUniverseImpl(f); }
    __except (EXCEPTION_EXECUTE_HANDLER) { fprintf(f, "EXCEPTION while walking universe (wrong offsets?)\n"); }
    fclose(f);
    Log("dump key: universe dumped, portals=%d", n);
}

static void PollDebugKey()
{
    static DWORD lastPoll = 0;            // called per portal test (up to 20k/s): poll keys once per tick
    DWORD tick = GetTickCount();
    if (tick == lastPoll) return;
    lastPoll = tick;
    OvEnsure();
    static DWORD capT0 = 0;
    if (g_autoCap > 0) { if (!capT0) capT0 = tick; else if (tick - capT0 > (DWORD)g_autoCap * 1000 && g_capState == 0) { g_autoCap = 0; g_capState = 1; Log("autocapture: capturing the next frame"); } }
    if (g_autoDump > 0)
    {
        DWORD t = GetTickCount();
        if (!g_firstTest) g_firstTest = t;
        else if (t - g_firstTest > (DWORD)g_autoDump * 1000) { g_autoDump = 0; DumpUniverse(); }
    }
    if (!g_debugKey) return;
    static bool down = false, down10 = false;
    bool now = (GetAsyncKeyState(g_toggleKey) & 0x8000) != 0;
    if (now && !down) { g_enabled = !g_enabled; Log("toggle key: portal blocking %s", g_enabled ? "ON" : "OFF"); }
    down = now;
    static bool down9 = false;
    bool now9 = (GetAsyncKeyState(g_captureKey) & 0x8000) != 0;
    if (now9 && !down9 && g_capState == 0) { g_capState = 1; Log("capture key: capturing the next frame"); }
    down9 = now9;
    static bool down6 = false;
    bool now6 = (GetAsyncKeyState(g_dedupeKey) & 0x8000) != 0;
    if (now6 && !down6) { g_dedupe = (g_dedupe + 2) % 3;   /* 2 -> 1 -> 0 -> 2 */ Log("dedupe key: revisit cut %d (0 off, 1 on, 2 shadow)", g_dedupe); }
    down6 = now6;
    static bool down11 = false;
    bool now11 = g_uniSort && (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    if (now11 && !down11) { g_usLive = !g_usLive; Log("F11: unisort/fxreuse %s", g_usLive ? "ON" : "OFF"); }
    down11 = now11;
    bool now10 = (GetAsyncKeyState(g_dumpKey) & 0x8000) != 0;
    if (now10 && !down10) DumpUniverse();
    down10 = now10;
}

// door rectangle from the entity position: wall plane on a 100-unit grid line (x or z), not both
static void MakeRect(Blocker& b, float halfWidth)
{
    float fx = b.x / 100.0f, fz = b.z / 100.0f;
    // +-5: some door entities stand 3 units off the wall line (e.g. CloseContacts DoorX at x=497)
    bool onX = fabsf(fx - floorf(fx + 0.5f)) * 100.0f <= 5.0f;
    bool onZ = fabsf(fz - floorf(fz + 0.5f)) * 100.0f <= 5.0f;
    b.rect = onX != onZ;
    if (!b.rect) return;
    if (onX) { b.axis = 0; b.plane = floorf(fx + 0.5f) * 100.0f; b.lat = 2; b.lc = b.z; }
    else     { b.axis = 2; b.plane = floorf(fz + 0.5f) * 100.0f; b.lat = 0; b.lc = b.x; }
    b.half = halfWidth;
    b.y0 = floorf((b.y + 1.0f) / 100.0f) * 100.0f;
    b.y1 = b.y0 + 100.0f;
}

// all corners of the portal box hidden behind the door rectangle as seen from eye?
static bool Occludes(const Blocker& b, const float* eye, const float* c, const float* h)
{
    const float tol = 1.0f, eps = 0.01f;
    float dE = eye[b.axis] - b.plane;
    if (fabsf(dE) < 1.0f) return false;          // eye in the doorway plane
    // corners: planar portal -> 4 corners over the two non-zero axes; otherwise the 8 box corners
    int nz = (h[0] > eps) + (h[1] > eps) + (h[2] > eps);
    int n = nz <= 2 ? 4 : 8;
    for (int k = 0; k < n; k++)
    {
        float q[3]; int bit = 0;
        for (int a = 0; a < 3; a++)
        {
            float s = 0.0f;
            if (h[a] > eps && !(nz <= 2 && bit >= 2)) { s = ((k >> bit) & 1) ? 1.0f : -1.0f; bit++; }
            q[a] = c[a] + s * h[a];
        }
        float dQ = q[b.axis] - b.plane;
        if (dQ * dE > eps) return false;          // corner on the eye's side
        float p[3];
        if (fabsf(dQ) <= eps) { p[0] = q[0]; p[1] = q[1]; p[2] = q[2]; }
        else
        {
            float t = dE / (dE - dQ);
            for (int a = 0; a < 3; a++) p[a] = eye[a] + t * (q[a] - eye[a]);
        }
        if (fabsf(p[b.lat] - b.lc) > b.half + tol) return false;
        if (p[1] < b.y0 - tol || p[1] > b.y1 + tol) return false;
    }
    return true;
}

static volatile LONG g_statOccl = 0;
static volatile int g_site = 0;           // 1 / 2 = which stub ran (0 = none)
static volatile LONG g_siteCalls[4] = { 0, 0, 0, 0 };
static float g_siteEye[4][3];

#include "Zones.inc"

// true if the portal (centre c, half-size h) is covered by a blocker; eye may be NULL
static bool IsBlocked(const float* eye, float cx, float cy, float cz, float hx, float hy, float hz)
{
    if (!g_enabled || !g_optOn) return false;
    float c[3] = { cx, cy, cz }, h[3] = { fabsf(hx), fabsf(hy), fabsf(hz) };
    if (g_zones && eye && ZoneBlocked(eye, c, h)) { g_statZone++; g_ovZone++; return true; }
    if (g_blkCount == 0) return false;
    for (int i = 0; i < kMaxBlockers; i++)
    {
        Blocker& b = g_blk[i];
        if (!b.used) continue;
        if (b.rect && eye)
        {
            if (!Occludes(b, eye, c, h)) continue;
            g_statOccl++;
            if (!b.reported)
            {
                b.reported = true;
                Log("blocker e=%d first occlusion: portal c=(%.1f %.1f %.1f) h=(%.1f %.1f %.1f) eye=(%.1f %.1f %.1f)",
                    b.e, cx, cy, cz, hx, hy, hz, eye[0], eye[1], eye[2]);
            }
            return true;
        }
        float dx = cx - b.x, dz = cz - b.z;
        if (dx * dx + dz * dz > b.r * b.r) continue;
        // vertical: door base must be within the portal's vertical span (with margin r)
        if (b.y < cy - hy - b.r || b.y > cy + hy + b.r) continue;
        if (!b.reported)
        {
            b.reported = true;
            Log("blocker e=%d first hit: portal c=(%.1f %.1f %.1f) h=(%.1f %.1f %.1f) dist=%.1f",
                b.e, cx, cy, cz, hx, hy, hz, sqrtf(dx * dx + dz * dz));
        }
        return true;
    }
    return false;
}

// statistics: every 1 s with debugkey=1, else every 5 s (log=1)
// FPS = DBPro "screen fps()" (DBProSetupDebug.dll), polys = "statistic(1)" (polygons drawn, Basic3D)
typedef int(__cdecl* IntFn0)();
typedef int(__cdecl* IntFn1)(int);
static IntFn0 g_getFps = 0;
static IntFn1 g_getStat = 0;
static volatile LONG g_statTests = 0, g_statBlocked = 0, g_statDepth0 = 0;
static DWORD g_statTick = 0;

static BOOL CALLBACK FindMainWnd(HWND w, LPARAM lp)
{
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == NULL) { *(HWND*)lp = w; return FALSE; }
    return TRUE;
}
static void ShowInTitle(int fps, int polys)
{
    static HWND wnd = 0;
    if (!wnd || !IsWindow(wnd)) { wnd = 0; EnumWindows(FindMainWnd, (LPARAM)&wnd); }
    if (!wnd) return;
    char t[160];
    _snprintf(t, sizeof(t), "FPS %d | polys %d | portalblock %s (F7)", fps, polys, g_enabled ? "ON" : "OFF");
    SetWindowTextA(wnd, t); // SendMessage-based; called from the game's own thread
}
static void Stat(bool blocked, bool depth0)
{
    if (!g_log) return;
    g_statTests++; if (blocked) g_statBlocked++; if (depth0) g_statDepth0++;
    DWORD now = GetTickCount();
    if (g_statTick == 0) g_statTick = now;
    DWORD period = g_debugKey ? 1000 : 5000;
    if (now - g_statTick >= period)
    {
        int fps = g_getFps ? g_getFps() : -1;
        int polys = g_getStat ? g_getStat(1) : -1;
        Log("stats: FPS=%d polys=%d | portal tests=%ld (depth0=%ld) blocked=%ld (occluder %ld zone %ld) | blockers=%d blocking=%s",
            fps, polys, g_statTests, g_statDepth0, g_statBlocked, g_statOccl, g_statZone, g_blkCount, g_enabled ? "ON" : "OFF");
        Log("  sites: s1=%ld eye(%.0f %.0f %.0f)  s2=%ld eye(%.0f %.0f %.0f)  d0=%ld eye(%.0f %.0f %.0f)  noeye=%ld",
            g_siteCalls[1], g_siteEye[1][0], g_siteEye[1][1], g_siteEye[1][2],
            g_siteCalls[2], g_siteEye[2][0], g_siteEye[2][1], g_siteEye[2][2],
            g_siteCalls[3], g_siteEye[3][0], g_siteEye[3][1], g_siteEye[3][2], g_siteCalls[0]);
        g_siteCalls[0] = g_siteCalls[1] = g_siteCalls[2] = g_siteCalls[3] = 0;
        if (g_dedupe || g_statWould)
        {
            Log("  dedupe=%d: frames %ld, portal walks cut %ld (would cut %ld), lost areas %ld (max %ld per frame)",
                g_dedupe, g_statFrames, g_statSkip, g_statWould, g_statLost, g_statLostMax);
            g_statFrames = g_statSkip = g_statWould = g_statLost = g_statLostMax = 0;
        }
        if (g_qpf.QuadPart) Log("  time: hook %.2f ms/s, engine box test %.2f ms/s", g_tHook * 1000.0 / g_qpf.QuadPart * 1000.0 / period, g_tOrig * 1000.0 / g_qpf.QuadPart * 1000.0 / period);
        g_tHook = g_tOrig = 0;
        if (g_debugKey) ShowInTitle(fps, polys);
        g_statTests = g_statBlocked = g_statDepth0 = g_statOccl = g_statZone = 0; g_statTick = now;
    }
}

// debug: remember unique portal boxes seen (dumped to BlackHelm_portals.txt)
struct PBox { float c[3], h[3]; };
static PBox g_seen[4096]; static int g_seenN = 0; static DWORD g_seenDump = 0;
static void RememberPortal(float cx, float cy, float cz, float hx, float hy, float hz)
{
    if (!g_debugKey || !g_portalList) return;
    for (int i = 0; i < g_seenN; i++)
        if (g_seen[i].c[0] == cx && g_seen[i].c[1] == cy && g_seen[i].c[2] == cz) return;
    if (g_seenN < 4096) { PBox& p = g_seen[g_seenN++]; p.c[0] = cx; p.c[1] = cy; p.c[2] = cz; p.h[0] = hx; p.h[1] = hy; p.h[2] = hz; }
    DWORD now = GetTickCount();
    if (now - g_seenDump > 3000)
    {
        g_seenDump = now;
        char path[MAX_PATH]; _snprintf(path, MAX_PATH, "%sBlackHelm_portals.txt", g_dir);
        FILE* f = fopen(path, "w");
        if (f) { for (int i = 0; i < g_seenN; i++) fprintf(f, "%.1f %.1f %.1f  %.1f %.1f %.1f\n", g_seen[i].c[0], g_seen[i].c[1], g_seen[i].c[2], g_seen[i].h[0], g_seen[i].h[1], g_seen[i].h[2]); fclose(f); }
    }
}

static const float* volatile g_eye = 0;   // set by the call-site stubs right before HookBoxTest

static const float* SafeEye(const float* p)
{
    if (!p) return 0;
    __try { volatile float t = p[0] + p[1] + p[2]; (void)t; return p; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

extern "C" bool __cdecl HookBoxTest(DWORD depth, float cx, float cy, float cz, float hx, float hy, float hz)
{
    PollDebugKey();
    g_ovTests++;
    LARGE_INTEGER t0, t1, t2; QueryPerformanceCounter(&t0);   // timing excludes key polling and the 1/s log write
    RememberPortal(cx, cy, cz, hx, hy, hz);
    const float* eye = SafeEye(g_eye); g_eye = 0;
    int site = g_site; g_site = 0;
    g_siteCalls[site & 3]++;
    if (eye) { g_siteEye[site & 3][0] = eye[0]; g_siteEye[site & 3][1] = eye[1]; g_siteEye[site & 3][2] = eye[2]; }
    static int eyeLogs = 0;   // verify the eye source: first few non-zero eyes with the portal tested
    if (eye && (eye[0] != 0 || eye[1] != 0 || eye[2] != 0) && eyeLogs < 3) { eyeLogs++; Log("eye check (box test): eye=(%.1f %.1f %.1f) depth=%u portal c=(%.1f %.1f %.1f)", eye[0], eye[1], eye[2], depth, cx, cy, cz); }
    if (!eye) { static bool once = false; if (!once) { once = true; Log("WARNING: box test without eye - radius test only"); } }
    bool b = IsBlocked(eye, cx, cy, cz, hx, hy, hz);
    QueryPerformanceCounter(&t1); g_tHook += t1.QuadPart - t0.QuadPart;
    if (b) { Stat(b, false); return false; }
    bool dd = site == 1 && g_dedupe != 0, would = false; DRec* rec = 0;
    if (dd)
    {
        bool skip = false;
        __try { skip = DedupePre(depth, &would, &rec); }
        __except (EXCEPTION_EXECUTE_HANDLER) { dd = false; }
        if (skip) { Stat(true, false); return false; }
    }
    bool r = g_origBoxTest(depth, cx, cy, cz, hx, hy, hz);
    QueryPerformanceCounter(&t2); g_tOrig += t2.QuadPart - t1.QuadPart;
    if (dd) { __try { DedupePost(depth, r, would, rec); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    Stat(b, false);
    return r;
}

// site 1 (traversal #1, CUniverse method): eye = [[this+0x74]+0xa4], this at [ebp-8]
extern "C" __declspec(naked) void Site1Stub()
{
    __asm {
        mov eax, dword ptr [ebp - 8]
        mov eax, dword ptr [eax + 74h]
        test eax, eax
        jz no_eye
        add eax, 0A4h
    no_eye:
        mov dword ptr [g_eye], eax
        mov dword ptr [g_site], 1
        mov dword ptr [g_dPortal], ebx
        mov eax, dword ptr [ebp + 10h]
        mov dword ptr [g_dArea], eax
        jmp HookBoxTest
    }
}

// site 2 (traversal #2, function 0x42561): eye = first argument [ebp+8]
extern "C" __declspec(naked) void Site2Stub()
{
    __asm {
        mov eax, dword ptr [ebp + 8]
        mov dword ptr [g_eye], eax
        mov dword ptr [g_site], 2
        jmp HookBoxTest
    }
}

extern "C" int __cdecl IsPortalStructBlocked(const BYTE* portal, const float* eye)
{
    PollDebugKey();
    const float* c = (const float*)(portal + 0x24);
    const float* h = (const float*)(portal + 0x30);
    eye = SafeEye(eye);
    g_siteCalls[3]++;
    if (eye) { g_siteEye[3][0] = eye[0]; g_siteEye[3][1] = eye[1]; g_siteEye[3][2] = eye[2]; }
    bool b = IsBlocked(eye, c[0], c[1], c[2], h[0], h[1], h[2]);
    Stat(b, true);
    return b ? 1 : 0;
}

// replaces: cmp dword ptr [ebp+18h],0 / jbe accept0   (ebx = portal struct)
extern "C" __declspec(naked) void Depth0Stub()
{
    __asm {
        cmp dword ptr [ebp + 18h], 0
        ja depth_pos
        pushad
        push dword ptr [ebp + 8]
        push ebx
        call IsPortalStructBlocked
        add esp, 8
        test eax, eax
        popad
        jnz skip
        jmp dword ptr [g_addrAccept0]
    skip:
        jmp dword ptr [g_addrSkip]
    depth_pos:
        jmp dword ptr [g_addrDepthPos]
    }
}

static bool WriteCode(BYTE* at, const void* bytes, size_t n)
{
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}

static bool IsCallTo(BYTE* at, BYTE* target)
{
    return at[0] == 0xE8 && at + 5 + *(int*)(at + 1) == target;
}

#include "D3dxLow.inc"
#include "FileStats.inc"
#include "Diag.inc"
#include "TexLoad.inc"
#include "LoadIo.inc"
#include "LevelZip.inc"
#include "ModelLog.inc"
#include "BuildMips.inc"
#include "FxReuse.inc"
#include "Render.inc"
#include "Camera.inc"
#include "Cores.inc"
#include "Script.inc"
#include "Move.inc"
#include "Seam.inc"
#include "Anim.inc"
#include "Skin.inc"
#include "Hit.inc"
#include "Cast.inc"
#include "Redim.inc"
static int g_cores = 1, g_fastVec = 1, g_fineTimer = 1;
#include "Switch.inc"

static void InstallHooks()
{
    HMODULE m = GetModuleHandleA(kTargetDll);
    if (!m) { Log("ERROR: %s not loaded, hooks not installed", kTargetDll); return; }
    g_base = (BYTE*)m;
    FsInstall();
    DxLowInstall(g_base);
    DiagInstall();
    TexInstall();
    LoadIoInstall();
    UrInstall(g_base);
    LevelZipInstall();
    ModelLogInstall(m);
    RenderInstall(g_base);
    CfInstall();
    ScriptInstall(g_fastVec != 0); SeamInstall(); CastInstall();
    PlrPushInstall();
    AnimInstall(g_base);
    SkinInstall(g_base);
    HitInstall(g_base);
    RedimInstall();
    BYTE* box = g_base + RVA_BOXTEST;
    BYTE* c1 = g_base + RVA_CALL1;
    BYTE* c2 = g_base + RVA_CALL2;
    BYTE* d0 = g_base + RVA_DEPTH0;
    static const BYTE d0expect[6] = { 0x83, 0x7D, 0x18, 0x00, 0x76, 0x55 };
    if (!IsCallTo(c1, box) || !IsCallTo(c2, box) || memcmp(d0, d0expect, 6) != 0)
    {
        Log("ERROR: %s at %p has unexpected code (different version?) - hooks not installed", kTargetDll, m);
        return;
    }
    g_origBoxTest = (BoxTestFn)box;
    g_getStat = (IntFn1)GetProcAddress(m, "?GetStatistic@@YAHH@Z");
    HMODULE setup = GetModuleHandleA("DBProSetupDebug.dll");
    if (setup) g_getFps = (IntFn0)GetProcAddress(setup, "?GetDisplayFPS@@YAHXZ");
    Log("counters: fps=%s polys=%s", g_getFps ? "ok" : "n/a", g_getStat ? "ok" : "n/a");
    g_addrDepthPos = (DWORD)(g_base + RVA_DEPTH_POS);
    g_addrSkip = (DWORD)(g_base + RVA_SKIP);
    g_addrAccept0 = (DWORD)(g_base + RVA_ACCEPT0);
    memcpy(g_saved1, c1, 5); memcpy(g_saved2, c2, 5); memcpy(g_saved3, d0, 6);

    BYTE p[6];
    p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)Site1Stub - (c1 + 5)); WriteCode(c1, p, 5);
    p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)Site2Stub - (c2 + 5)); WriteCode(c2, p, 5);
    p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)Depth0Stub - (d0 + 5)); p[5] = 0x90; WriteCode(d0, p, 6);
    g_hooked = true;
    Log("hooks installed in %s at %p", kTargetDll, m);
}

static void RemoveHooks()
{
    RenderRemove(g_base); ScriptRemove(); SeamRemove(); CastRemove(); AnimRemove(); SkinRemove(); HitRemove(); RedimRemove();
    if (g_fxOrig) { void* dummy; HookIat(g_base, "d3dx9_31.dll", "D3DXCreateEffectFromFileA", (void*)g_fxOrig, &dummy); }
    if (!g_hooked) return;
    WriteCode(g_base + RVA_CALL1, g_saved1, 5);
    WriteCode(g_base + RVA_CALL2, g_saved2, 5);
    WriteCode(g_base + RVA_DEPTH0, g_saved3, 6);
    g_hooked = false;
}

static float AsFloat(DWORD v) { float f; memcpy(&f, &v, 4); return f; }
#include "GlassDoor.inc"
#include "LevelAdv.inc"
#include "PlrState.inc"

// Called from engine: e, entity x/y/z (float bits), FPI value (float bits)
extern "C" __declspec(dllexport) void __cdecl BH_PortalBlock(DWORD e, DWORD xb, DWORD yb, DWORD zb, DWORD vb)
{
    float x = AsFloat(xb), y = AsFloat(yb), z = AsFloat(zb), v = AsFloat(vb);
    if (v > 0.5f && GdIsGlass((int)e, x, y, z)) return;   // see-through door: never blocks (GlassDoor.inc)
    EnterCriticalSection(&g_cs);
    int slot = -1, freeSlot = -1;
    for (int i = 0; i < kMaxBlockers; i++)
    {
        if (g_blk[i].used && g_blk[i].e == (int)e) { slot = i; break; }
        if (!g_blk[i].used && freeSlot < 0) freeSlot = i;
    }
    if (v > 0.5f)
    {
        float r = (v >= 2.0f) ? v : 60.0f;
        if (slot >= 0 && g_blk[slot].x == x && g_blk[slot].y == y && g_blk[slot].z == z && g_blk[slot].r == r)
        {
            LeaveCriticalSection(&g_cs); // unchanged: allow calling every frame from a "closed" state
            return;
        }
        if (slot < 0) slot = freeSlot;
        if (slot >= 0)
        {
            if (!g_blk[slot].used) g_blkCount++;
            Blocker& b = g_blk[slot];
            b.e = (int)e; b.x = x; b.y = y; b.z = z; b.r = r; b.used = true; b.reported = false;
            MakeRect(b, (v >= 2.0f) ? v : 50.0f);
            InterlockedIncrement(&g_zDoorGen);
            if (b.rect)
                Log("portalblock ON  e=%d pos=(%.1f %.1f %.1f) door plane %c=%.0f half=%.0f y=%.0f..%.0f%s", (int)e, x, y, z,
                    b.axis == 0 ? 'x' : 'z', b.plane, b.half, b.y0, b.y1, g_hooked ? "" : " (hooks NOT active)");
            else
                Log("portalblock ON  e=%d pos=(%.1f %.1f %.1f) r=%.1f (no wall plane: radius test)%s", (int)e, x, y, z, b.r, g_hooked ? "" : " (hooks NOT active)");
        }
        else Log("portalblock: too many blockers");
    }
    else if (slot >= 0)
    {
        g_blk[slot].used = false; g_blkCount--;
        InterlockedIncrement(&g_zDoorGen);
        Log("portalblock OFF e=%d", (int)e);
    }
    LeaveCriticalSection(&g_cs);
}

// Diagnostic export: number of active blockers
extern "C" __declspec(dllexport) DWORD __cdecl BH_PortalBlockCount() { return (DWORD)g_blkCount; }

// crash diagnostics: log the first serious exceptions (code, address, module+offset, our stub flags)
static LONG CALLBACK VehLog(PEXCEPTION_POINTERS ep)
{
    static volatile LONG n = 0;
    if (GetCurrentThreadId() == g_profTid) return EXCEPTION_CONTINUE_SEARCH;   // profiler thread: never log (main may be suspended)
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&n) > 8) return EXCEPTION_CONTINUE_SEARCH;
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    char mod[MAX_PATH] = "?"; HMODULE hm = 0;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &hm))
        GetModuleFileNameA(hm, mod, MAX_PATH);
    const char* base = strrchr(mod, 0x5C); base = base ? base + 1 : mod;   // last backslash
    CONTEXT* c = ep->ContextRecord;
    Log("EXCEPTION %08X at %p (%s+0x%X) access %s %p | eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X ebp=%08X esp=%08X | enabled=%d blockers=%d",
        code, addr, base, hm ? (DWORD)((BYTE*)addr - (BYTE*)hm) : 0,
        ep->ExceptionRecord->NumberParameters > 1 ? (ep->ExceptionRecord->ExceptionInformation[0] ? "write" : "read") : "-",
        ep->ExceptionRecord->NumberParameters > 1 ? (void*)ep->ExceptionRecord->ExceptionInformation[1] : 0,
        c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp, g_enabled, g_blkCount);
    // stack scan: values on the stack that point into a loaded module's code (return-address candidates)
    {
        char line[1024]; int len = 0, found = 0;
        DWORD* sp = (DWORD*)c->Esp;
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(sp, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT)
        {
            DWORD* end = (DWORD*)((BYTE*)mbi.BaseAddress + mbi.RegionSize);
            for (int i = 0; i < 512 && sp + i < end && found < 16; i++)
            {
                DWORD v = sp[i]; HMODULE m = 0; char mn[MAX_PATH];
                MEMORY_BASIC_INFORMATION mi;
                if (v < 0x10000 || !VirtualQuery((void*)v, &mi, sizeof mi) || mi.State != MEM_COMMIT ||
                    !(mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
                    continue;
                if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)v, &m))
                    continue;
                GetModuleFileNameA(m, mn, MAX_PATH);
                const char* b = strrchr(mn, 0x5C); b = b ? b + 1 : mn;
                len += _snprintf(line + len, sizeof line - len, " [%X]%s+0x%X", i * 4, b, (DWORD)(v - (DWORD)m));
                found++;
                if (len > (int)sizeof line - 80) break;
            }
        }
        if (found) Log("  stack:%s", line);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(h);
        InitializeCriticalSection(&g_cs);
        GetModuleFileNameA(NULL, g_dir, MAX_PATH);
        char* s = strrchr(g_dir, '\\'); if (s) s[1] = 0; else g_dir[0] = 0;
        char ini[MAX_PATH]; _snprintf(ini, MAX_PATH, "%sBlackHelm.ini", g_dir);
        g_log = GetPrivateProfileIntA("BlackHelm", "log", 1, ini) != 0;
        g_debugKey = GetPrivateProfileIntA("BlackHelm", "debugkey", 0, ini) != 0;
        g_toggleKey = GetPrivateProfileIntA("BlackHelm", "togglekey", VK_F7, ini);
        g_dumpKey = GetPrivateProfileIntA("BlackHelm", "dumpkey", VK_F8, ini);
        g_dumpRaw = GetPrivateProfileIntA("BlackHelm", "dumpraw", 0, ini) != 0;
        g_autoDump = GetPrivateProfileIntA("BlackHelm", "autodump", 0, ini);
        g_dedupeIni = g_dedupe = GetPrivateProfileIntA("BlackHelm", "dedupe", 0, ini);
        g_dedupeKey = GetPrivateProfileIntA("BlackHelm", "dedupekey", VK_F6, ini);
        g_optKey = GetPrivateProfileIntA("BlackHelm", "optkey", VK_F3, ini); g_optAuto = GetPrivateProfileIntA("BlackHelm", "optauto", 0, ini);
        g_overlay = GetPrivateProfileIntA("BlackHelm", "overlay", g_debugKey ? 1 : 0, ini) != 0;
        g_ovScale = GetPrivateProfileIntA("BlackHelm", "overlayscale", 3, ini);
        g_autoCap = GetPrivateProfileIntA("BlackHelm", "autocapture", 0, ini);
        g_captureKey = GetPrivateProfileIntA("BlackHelm", "capturekey", VK_F9, ini);
        g_profile = GetPrivateProfileIntA("BlackHelm", "profile", 0, ini) != 0;
        g_profileSec = GetPrivateProfileIntA("BlackHelm", "profilesec", 3, ini); g_hitchMs = GetPrivateProfileIntA("BlackHelm", "hitch", 0, ini); g_profileMs = GetPrivateProfileIntA("BlackHelm", "profilems", 1, ini); if (g_profileMs < 1) g_profileMs = 1; GetPrivateProfileStringA("BlackHelm", "profilefocus", "", g_focusName, sizeof g_focusName, ini);
        g_portalList = GetPrivateProfileIntA("BlackHelm", "portallist", 0, ini) != 0;
        QueryPerformanceFrequency(&g_qpf);
        g_zones = GetPrivateProfileIntA("BlackHelm", "zones", 1, ini) != 0;
        g_glassDoors = GetPrivateProfileIntA("BlackHelm", "glassdoors", 1, ini);
        g_enabled = GetPrivateProfileIntA("BlackHelm", "blocking", 1, ini) != 0;   // start state of F7 (portal blocking)
        g_dxHeapMB = GetPrivateProfileIntA("BlackHelm", "d3dxheap", 128, ini);
        g_dxPoolMB = GetPrivateProfileIntA("BlackHelm", "d3dxpool", 96, ini);
        g_fxLog = GetPrivateProfileIntA("BlackHelm", "fxlog", 0, ini) != 0;
        g_fxMap = GetPrivateProfileIntA("BlackHelm", "fxmap", 0, ini);
        g_uniSort = GetPrivateProfileIntA("BlackHelm", "unisort", 1, ini);
        g_frOn = g_uniSort ? GetPrivateProfileIntA("BlackHelm", "fxreuse", 1, ini) : 0;
        g_diag = GetPrivateProfileIntA("BlackHelm", "diag", 0, ini) != 0; g_ovDiag = g_diag;
        g_peekThrottleUs = GetPrivateProfileIntA("BlackHelm", "peekthrottle", 1000, ini);
        g_sameCursor = GetPrivateProfileIntA("BlackHelm", "samecursor", 1, ini);
        g_peekFrame = GetPrivateProfileIntA("BlackHelm", "peekframe", 1, ini);
        g_stateMgr = GetPrivateProfileIntA("BlackHelm", "statemgr", 0, ini);
        g_fxNoSave = GetPrivateProfileIntA("BlackHelm", "fxnosave", 4, ini);
        g_existFast = GetPrivateProfileIntA("BlackHelm", "existfast", 1, ini);
        g_existHot = GetPrivateProfileIntA("BlackHelm", "existhot", 100, ini);
        g_texLog = GetPrivateProfileIntA("BlackHelm", "texlog", 0, ini);
        g_texCache = GetPrivateProfileIntA("BlackHelm", "texcache", 1, ini);
        g_texFast = GetPrivateProfileIntA("BlackHelm", "texfast", 1, ini); g_texSame = GetPrivateProfileIntA("BlackHelm", "texsame", 1, ini); g_texDefault = GetPrivateProfileIntA("BlackHelm", "texdefault", 1, ini); g_shShare = GetPrivateProfileIntA("BlackHelm", "shadershare", 0, ini);
        g_texDisk = GetPrivateProfileIntA("BlackHelm", "texdisk", 1, ini);
        g_buildMips = GetPrivateProfileIntA("BlackHelm", "buildmips", 1, ini); g_buildTex = GetPrivateProfileIntA("BlackHelm", "buildtex", 1, ini); g_buildVweap = GetPrivateProfileIntA("BlackHelm", "buildvweap", 1, ini);
        g_fileStats = GetPrivateProfileIntA("BlackHelm", "filestats", 0, ini);
        g_fxCache = GetPrivateProfileIntA("BlackHelm", "fxcache", 1, ini);
        g_infoCache = GetPrivateProfileIntA("BlackHelm", "infocache", 1, ini); g_urOn = GetPrivateProfileIntA("BlackHelm", "uniread", 1, ini); g_lzMode = GetPrivateProfileIntA("BlackHelm", "levelzip", 1, ini); g_mlOn = GetPrivateProfileIntA("BlackHelm", "modellog", 0, ini); g_surfCache = GetPrivateProfileIntA("BlackHelm", "surfcache", 1, ini); g_surfCheck = GetPrivateProfileIntA("BlackHelm", "surfcheck", 0, ini);
        g_skipHidden = GetPrivateProfileIntA("BlackHelm", "skiphidden", 1, ini);
        g_effCache = GetPrivateProfileIntA("BlackHelm", "effcache", 1, ini);
        g_animOnce = GetPrivateProfileIntA("BlackHelm", "animonce", 1, ini);
        g_postPass = GetPrivateProfileIntA("BlackHelm", "postpass", 0, ini);
        g_shotSec = GetPrivateProfileIntA("BlackHelm", "shot", 0, ini); GetPrivateProfileStringA("BlackHelm", "shotname", "a", g_shotName, sizeof g_shotName, ini);
        g_skipPostUni = GetPrivateProfileIntA("BlackHelm", "skippostuniverse", 1, ini);
        g_skipUniCam = GetPrivateProfileIntA("BlackHelm", "postcamera", 3, ini);
        { char b[64] = ""; GetPrivateProfileStringA("BlackHelm", "benchopen", "", b, sizeof b, ini); extern float g_benchOpen[4]; if (*b) sscanf(b, "%f,%f,%f,%f", &g_benchOpen[0], &g_benchOpen[1], &g_benchOpen[2], &g_benchOpen[3]); }
        { char b[64] = ""; GetPrivateProfileStringA("BlackHelm", "benchcam", "", b, sizeof b, ini);
          g_benchOn = sscanf(b, "%f,%f,%f,%f", &g_bench[0], &g_bench[1], &g_bench[2], &g_bench[3]) >= 3; }
        g_existCacheMs = GetPrivateProfileIntA("BlackHelm", "existcache", 0, ini);
        g_levelAdvFix = GetPrivateProfileIntA("BlackHelm", "leveladvfix", 1, ini);
        g_cores = GetPrivateProfileIntA("BlackHelm", "cores", 1, ini); g_fineTimer = GetPrivateProfileIntA("BlackHelm", "finetimer", 1, ini); g_hitFast = GetPrivateProfileIntA("BlackHelm", "hitfast", 1, ini); g_dimFast = GetPrivateProfileIntA("BlackHelm", "dimfast", 1, ini); g_fastVec = GetPrivateProfileIntA("BlackHelm", "fastvec", 1, ini); g_odeSleep = GetPrivateProfileIntA("BlackHelm", "odesleep", 1, ini); g_animKey = GetPrivateProfileIntA("BlackHelm", "animkey", 1, ini); g_jumpFix = GetPrivateProfileIntA("BlackHelm", "jumpfix", 1, ini); g_castFast = GetPrivateProfileIntA("BlackHelm", "castfast", 1, ini); g_seamFix = GetPrivateProfileIntA("BlackHelm", "seamfix", 1, ini); g_seamLog = GetPrivateProfileIntA("BlackHelm", "seamlog", 0, ini); g_plrStuck = GetPrivateProfileIntA("BlackHelm", "plrstuck", 0, ini); g_testSlow = GetPrivateProfileIntA("BlackHelm", "testslow", 0, ini); g_plrPush = (float)GetPrivateProfileIntA("BlackHelm", "plrpush", 12, ini); g_skinFast = GetPrivateProfileIntA("BlackHelm", "skinfast", 1, ini);
        g_camFx = GetPrivateProfileIntA("BlackHelm", "camfx", 0, ini) != 0; lstrcpynA(g_cfIni, ini, MAX_PATH);
        if (strstr(GetCommandLineA(), " -b"))   // standalone build: the engine builds the level (lightmapper writes textures) - no runtime caches or shortcuts here
        { g_castFast = 0; g_texCache = g_texFast = g_texDisk = g_fxCache = 0; g_texSame = 0; g_texDefault = 0; g_shShare = 0; g_infoCache = 0; g_urOn = 0; g_lzMode = 0; g_surfCache = 0; g_existHot = 0; g_existCacheMs = 0; g_fxNoSave = 0; g_effCache = 0; g_skipHidden = 0; g_animOnce = 0; g_frameHook = false; g_uniSort = 0; g_frOn = 0; g_skipPostUni = 0; g_cores = 0; g_fineTimer = 0; g_hitFast = 0; g_dimFast = 0; g_fastVec = 0; g_odeSleep = 0; g_animKey = 0; g_skinFast = 0; g_plrPush = 0; g_jumpFix = 0; g_seamFix = g_seamLog = 0; g_plrStuck = 0; g_testSlow = 0; g_camFx = 0; g_cfBuild = true; }
        g_drawHooks = g_overlay || g_debugKey || g_autoCap > 0 || g_ovDiag;
        Log("BlackHelm.dll loaded (log=%d debugkey=%d togglekey=0x%X dumpkey=0x%X zones=%d dedupe=%d)", g_log, g_debugKey, g_toggleKey, g_dumpKey, g_zones, g_dedupe);
        if (g_log) AddVectoredExceptionHandler(1, VehLog);
        if (g_levelAdvFix && !strstr(GetCommandLineA(), " -b")) LevelAdvFix();   // one leveladv= line in setup.ini (LevelAdv.inc)
        { char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH); _strlwr(exe); if (strstr(exe, "rundll32")) return TRUE; }   // tool entry points (BH_MipsTest): no game hooks
        // finetimer: the main thread waits a moment in every frame; with the usual timer step of Windows it is woken up to several ms late
        if (g_fineTimer) Log("timer: step 1 ms %s", timeBeginPeriod(1) == TIMERR_NOERROR ? "set" : "refused");
        if (g_cores) CoresInstall();
        InstallHooks();
        BmInstall();
        if (!g_mainTid) g_mainTid = GetCurrentThreadId();   // the DLL is loaded by the game's main thread: profile loading too
        PStart();
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        BmReport();
        TdReport("at exit");
        Log("process detach (%s)", reserved ? "process exit" : "FreeLibrary");
        if (reserved == NULL) RemoveHooks(); // FreeLibrary: restore original code
    }
    return TRUE;
}
