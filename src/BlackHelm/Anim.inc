// animkey (default 1): DBProBasic3DDebug +0x25B8A(out, anim, time) finds the matrix key of a bone for a time by walking all keys (132 bytes
// each) from the first one: the start index at anim+0x138 is there, but the engine never moves it. In fights this was ~20% of Sync.
// The key is found by bisection and handed to the original as its start index, so the matrix is computed by the engine's own code.
// 2 = also walk the keys the old way and count differences (log every 10 s).
struct AkAnim { BYTE p0[0x118]; int n; BYTE p1[0xC]; BYTE* keys; BYTE p2[0xC]; int start; };   // n +0x118, keys +0x128, start +0x138
typedef void (__cdecl* AkFn)(float*, AkAnim*, float);
static BYTE* g_akTramp = 0; static BYTE* g_akFn = 0; static int g_animKey = 1;
static LONG g_akCalls = 0, g_akBad = 0, g_akSkip = 0; static double g_akSteps = 0; static DWORD g_akTick = 0;
static const BYTE kAkHead[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x4C };
struct AkSeen { BYTE* keys; int n; DWORD last; bool ok; };
static AkSeen g_akSeen[4096];
#define AK_TIME(k, i) (*(DWORD*)((k) + (i) * 132))

static bool AkSorted(BYTE* k, int n)     // checked once for each key array
{
    AkSeen& s = g_akSeen[((DWORD)k >> 4) * 2654435761u >> 20]; DWORD last = AK_TIME(k, n - 1);
    if (s.keys == k && s.n == n && s.last == last) return s.ok;
    bool ok = true; for (int i = 1; i < n && ok; i++) ok = AK_TIME(k, i) >= AK_TIME(k, i - 1);
    s.keys = k; s.n = n; s.last = last; s.ok = ok; return ok;
}
static void __cdecl AnimKeyHook(float* out, AkAnim* a, float t)
{
    if (!g_optOn) { ((AkFn)g_akTramp)(out, a, t); return; }
    BYTE* k = a->keys; int n = a->n, r = -1;
    if (a->start == 0 && n > 2 && k && t >= (float)AK_TIME(k, 0) && AkSorted(k, n))
    {
        int lo = 0, hi = n;                // key[lo] <= t < key[hi]
        while (hi - lo > 1) { int m = (lo + hi) >> 1; if ((double)AK_TIME(k, m) <= t) lo = m; else hi = m; }
        r = lo;
    }
    if (g_animKey == 2)
    {
        g_akCalls++; if (r < 0) g_akSkip++;
        else { int j = 0; while (j < n && (double)AK_TIME(k, j) <= t) j++; g_akSteps += j; if (j - 1 != r) g_akBad++; }
        DWORD now = GetTickCount(); if (!g_akTick) g_akTick = now;
        if (now - g_akTick > 10000) { Log("anim: key searches %.0f/s, old walk %.0f keys each, left to the engine %d, different %d", g_akCalls * 1000.0 / (now - g_akTick), g_akSteps / (g_akCalls - g_akSkip + 1e-9), g_akSkip, g_akBad); g_akTick = now; g_akCalls = g_akSkip = 0; g_akSteps = 0; }
    }
    if (r > 0) a->start = r;
    ((AkFn)g_akTramp)(out, a, t);
    if (r > 0) a->start = 0;
}
static void AnimInstall(BYTE* base)
{
    if (!g_animKey) return;
    BYTE* f = base + 0x25B8A; if (memcmp(f, kAkHead, 6)) { Log("anim: key search not as expected, left as is"); return; }
    BYTE* t = (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!t) return;
    memcpy(t, f, 6); t[6] = 0xE9; *(int*)(t + 7) = (int)(f + 6 - (t + 11)); g_akTramp = t; g_akFn = f;
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)AnimKeyHook - (f + 5)); WriteCode(f, p, 5);
    Log("anim: key search replaced%s", g_animKey == 2 ? " (with check)" : "");
}
static void AnimRemove() { if (g_akFn) WriteCode(g_akFn, kAkHead, 5); }
