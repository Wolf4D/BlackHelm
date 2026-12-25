// castfast (default 1): GetStaticVolumeCast slides its ellipsoid up to five times, and each time (DBProBasic3DDebug +0x17BB6) it puts every triangle of
// the level part and of the objects around through the exact test. Next to a detailed object that is over 1 ms a time, 7 ms a cast.
// Here the triangles whose box lies outside the box around the way of the ellipsoid are left out first (SSE); they cannot be touched. The rest goes to
// the original in the same order, so the results stay the same.
// 2 = the original also runs over all triangles, and differing results are counted (log every 5 s).
typedef void (__cdecl* VcFn)();
static VcFn g_vcOrig = 0; static BYTE* g_vcSite = 0; static BYTE g_vcHead[5];
static float* g_vcTri = 0; static int* g_vcIdx = 0; static int g_vcCap = 0;

static int VcSelect(const float* tri, int n, const float* r, const float* base, const float* vel)
{
    float lo[3], hi[3];
    for (int i = 0; i < 3; i++)
    {
        float a = base[i], b = a + vel[i], gap = 1.02f + 1e-5f * (fabsf(a) + fabsf(b)); if (a > b) { float t = a; a = b; b = t; }
        lo[i] = (a - gap) * r[i]; hi[i] = (b + gap) * r[i]; if (!(r[i] > 0) || !(hi[i] - lo[i] < 1e6f)) return -1;
    }
    __m128 l = HfLoad(lo), h = HfLoad(hi); int m = 0;
    for (int i = 0; i < n; i++, tri += 9)
    {
        __m128 a = HfLoad(tri), b = HfLoad(tri + 3), c = HfLoad(tri + 6);
        if (_mm_movemask_ps(_mm_or_ps(_mm_cmplt_ps(_mm_max_ps(_mm_max_ps(a, b), c), l), _mm_cmpgt_ps(_mm_min_ps(_mm_min_ps(a, b), c), h))) & 7) continue;
        memcpy(g_vcTri + m * 9, tri, 36); g_vcIdx[m++] = i;
    }
    return m;
}
static void __cdecl VcTest()
{
    int* count = (int*)(g_base + 0xFC8BC), n = *count, *hitIdx = (int*)(g_base + 0xFC930); float** tris = (float**)(g_base + 0xFC8C4), *all = *tris;
    if (!g_castFast || !g_optOn || n < 8 || !all || *(int*)(g_base + 0xFC8C8)) { g_vcOrig(); return; }
    if (n > g_vcCap)
    {
        int cap = n + n / 2; float* t = (float*)realloc(g_vcTri, cap * 36); if (t) g_vcTri = t; int* x = (int*)realloc(g_vcIdx, cap * sizeof(int)); if (x) g_vcIdx = x;
        if (!t || !x) { g_vcOrig(); return; } g_vcCap = cap;
    }
    BYTE* state = g_base + 0xFC8D0; const int kState = 0x68;                                                 // the packet: way, nearest hit, triangle, floor flag
    BYTE before[kState], mine[kState]; if (g_castFast == 2) memcpy(before, state, kState);
    LARGE_INTEGER q0, q1, q2; if (g_castFast == 2) QueryPerformanceCounter(&q0);
    int m = VcSelect(all, n, (float*)(g_base + 0xFC8E8), (float*)(g_base + 0xFC8F4), (float*)(g_base + 0xFC900)); if (m < 0) { g_vcOrig(); return; }
    *tris = g_vcTri; *count = m; g_vcOrig(); *tris = all; *count = n; if (*hitIdx >= 0 && *hitIdx < m) *hitIdx = g_vcIdx[*hitIdx];
    if (g_castFast != 2) return;
    QueryPerformanceCounter(&q1); memcpy(mine, state, kState); memcpy(state, before, kState); g_vcOrig(); QueryPerformanceCounter(&q2);
    static DWORD runs = 0, hits = 0, wrong = 0, last = GetTickCount(); static LONGLONG tNew = 0, tOld = 0; static double sumN = 0, sumM = 0;
    runs++; hits += state[0x4C]; sumN += n; sumM += m; tNew += q1.QuadPart - q0.QuadPart; tOld += q2.QuadPart - q1.QuadPart;
    if (memcmp(mine, state, kState)) { if (wrong++ < 5) Log("cast: differs, found %d/%d triangle %d/%d nearest %g/%g", mine[0x4C], state[0x4C], *(int*)(mine + 0x60), *hitIdx, *(float*)(mine + 0x50), *(float*)(state + 0x50)); }
    DWORD now = GetTickCount();
    if (now - last > 5000)
    {
        last = now; LARGE_INTEGER fr; QueryPerformanceFrequency(&fr); double k = 1e3 / fr.QuadPart;
        Log("cast: %u passes, %.0f triangles each, %.0f tested, %u hits, %u differ | new %.0f ms, old %.0f ms", runs, sumN / runs, sumM / runs, hits, wrong, tNew * k, tOld * k);
    }
}
static void CastInstall()
{
    if (!g_castFast) return;
    BYTE* c = g_base + 0x17E1C, *f = g_base + 0x17BB6; static const BYTE head[6] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x9C };
    if (c[0] != 0xE8 || c + 5 + *(int*)(c + 1) != f || memcmp(f, head, 6)) { Log("cast: engine code not as expected, left as is"); return; }
    memcpy(g_vcHead, c, 5); g_vcOrig = (VcFn)f; g_vcSite = c; BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)VcTest - (c + 5)); WriteCode(c, p, 5);
}
static void CastRemove() { if (g_vcSite) WriteCode(g_vcSite, g_vcHead, 5); g_vcSite = 0; }
