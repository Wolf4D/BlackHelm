// skinfast (default 1): DBProBasic3DDebug +0x2F3A4(obj, frame, mesh) deforms a character's mesh by its bones on the CPU: x87, two calls per
// vertex and bone. The same sums with SSE (4 numbers at a time); differs from the original only in the last bits of rounding.
// 2 = run both, log the largest difference and the time of each (every 10 s).
#include <emmintrin.h>
struct SkBone { BYTE p0[0x100]; int n; int* idx; float* w; float ofs[16]; BYTE p1[0x158 - 0x14C]; };   // n +0x100, idx +0x104, w +0x108, offset matrix +0x10C
struct SkMesh { DWORD p0, fvf; DWORD stride; DWORD p1; BYTE* src; BYTE* dst; DWORD p2; DWORD nv; BYTE p3[0x368 - 0x20]; SkBone* bones; DWORD nb; DWORD p4; float** frames; BYTE p5[0x3E9 - 0x378]; BYTE changed; };
typedef void (__cdecl* SkFn)(void*, void*, SkMesh*);
static_assert(sizeof(SkBone) == 0x158 && offsetof(SkMesh, bones) == 0x368 && offsetof(SkMesh, frames) == 0x374 && offsetof(SkMesh, changed) == 0x3E9, "mesh layout");
static BYTE* g_skTramp = 0; static BYTE* g_skFn = 0; static BYTE g_skHead[5]; static int g_skinFast = 1;
static __m128* g_skAcc = 0; static BYTE* g_skSeen = 0; static DWORD g_skCap = 0;

static bool SkRun(SkMesh* m)
{
    if (!m->src || !m->dst || m->stride < 24 || !m->nv || !m->bones || !m->frames) return false;
    DWORD nv = m->nv, st = m->stride;
    if (nv > g_skCap)
    {
        _aligned_free(g_skAcc); free(g_skSeen); g_skCap = 0;
        DWORD cap = nv + nv / 2; g_skAcc = (__m128*)_aligned_malloc(cap * 32, 16); g_skSeen = (BYTE*)malloc(cap);
        if (!g_skAcc || !g_skSeen) return false;
        g_skCap = cap;
    }
    for (DWORD b = 0; b < m->nb; b++)      // a bad index: leave the mesh to the original
        for (int i = 0; i < m->bones[b].n; i++) if ((DWORD)m->bones[b].idx[i] >= nv) return false;
    memset(g_skSeen, 0, nv);
    for (DWORD b = 0; b < m->nb; b++)
    {
        const SkBone& q = m->bones[b]; if (q.n <= 0) continue;
        __m128 r[4]; const float* f = m->frames[b];
        if (f)
        {
            __m128 f0 = _mm_loadu_ps(f), f1 = _mm_loadu_ps(f + 4), f2 = _mm_loadu_ps(f + 8), f3 = _mm_loadu_ps(f + 12);
            for (int i = 0; i < 4; i++)
            {
                const float* o = q.ofs + i * 4;
                r[i] = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(o[0]), f0), _mm_mul_ps(_mm_set1_ps(o[1]), f1)), _mm_add_ps(_mm_mul_ps(_mm_set1_ps(o[2]), f2), _mm_mul_ps(_mm_set1_ps(o[3]), f3)));
            }
        }
        else for (int i = 0; i < 4; i++) r[i] = _mm_loadu_ps(q.ofs + i * 4);
        for (int i = 0; i < q.n; i++)
        {
            DWORD v = q.idx[i]; const float* s = (const float*)(m->src + v * st); __m128 w = _mm_set1_ps(q.w[i]);
            __m128 p = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(s[0]), r[0]), _mm_mul_ps(_mm_set1_ps(s[1]), r[1])), _mm_add_ps(_mm_mul_ps(_mm_set1_ps(s[2]), r[2]), r[3]));
            __m128 n = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(s[3]), r[0]), _mm_mul_ps(_mm_set1_ps(s[4]), r[1])), _mm_mul_ps(_mm_set1_ps(s[5]), r[2]));
            p = _mm_mul_ps(p, w); n = _mm_mul_ps(n, w); __m128* a = g_skAcc + v * 2;
            if (g_skSeen[v]) { p = _mm_add_ps(p, a[0]); n = _mm_add_ps(n, a[1]); } else g_skSeen[v] = 1;
            a[0] = p; a[1] = n;
        }
    }
    for (DWORD v = 0; v < nv; v++)
        if (g_skSeen[v])                   // vertices without a bone stay as they are, as in the original
        {
            float* d = (float*)(m->dst + v * st); __m128 p = g_skAcc[v * 2], n = g_skAcc[v * 2 + 1];
            _mm_storel_pi((__m64*)d, p); _mm_store_ss(d + 2, _mm_movehl_ps(p, p)); _mm_storel_pi((__m64*)(d + 3), n); _mm_store_ss(d + 5, _mm_movehl_ps(n, n));
        }
    m->changed = 1; return true;
}
static void SkCheck(void* o, void* f, SkMesh* m)
{
    static BYTE* snap = 0; static DWORD cap = 0; static double tOld = 0, tNew = 0, dPos = 0, dNor = 0, size = 0; static LONG calls = 0, left = 0, other = 0; static DWORD tick = GetTickCount(); static LONGLONG verts = 0;
    DWORD bytes = m->nv * m->stride; LARGE_INTEGER a, b, c, d, fr; QueryPerformanceFrequency(&fr);
    if (bytes > cap) { free(snap); snap = (BYTE*)malloc(bytes); cap = snap ? bytes : 0; }
    if (!m->src || !m->dst || !cap) { ((SkFn)g_skTramp)(o, f, m); left++; return; }
    bool newFirst = (calls & 1) != 0, ok;     // the second one finds the data in the cache: take turns
    if (newFirst)
    {
        QueryPerformanceCounter(&a); ok = SkRun(m); QueryPerformanceCounter(&b); memcpy(snap, m->dst, bytes);
        QueryPerformanceCounter(&c); ((SkFn)g_skTramp)(o, f, m); QueryPerformanceCounter(&d);
        tNew += (double)(b.QuadPart - a.QuadPart); tOld += (double)(d.QuadPart - c.QuadPart);
    }
    else
    {
        QueryPerformanceCounter(&a); ((SkFn)g_skTramp)(o, f, m); QueryPerformanceCounter(&b); memcpy(snap, m->dst, bytes);
        QueryPerformanceCounter(&c); ok = SkRun(m); QueryPerformanceCounter(&d);
        tOld += (double)(b.QuadPart - a.QuadPart); tNew += (double)(d.QuadPart - c.QuadPart);
    }
    calls++; if (!ok) left++; verts += m->nv;
    if (ok) for (DWORD v = 0; v < m->nv; v++)
    {
        float* x = (float*)(snap + v * m->stride), *y = (float*)(m->dst + v * m->stride);
        for (int i = 0; i < 3; i++)
        {
            double e = fabs((double)x[i] - y[i]), g = fabs((double)x[i + 3] - y[i + 3]), z = fabs((double)x[i]);
            if (!(e <= 1e9) || !(g <= 1e9)) { if (memcmp(x + i, y + i, 4) || memcmp(x + i + 3, y + i + 3, 4)) other++; continue; }
            if (e > dPos) dPos = e; if (g > dNor) dNor = g; if (z > size) size = z;
        }
        if (m->stride > 24 && memcmp(x + 6, y + 6, m->stride - 24)) other++;
    }
    DWORD now = GetTickCount();
    if (now - tick > 10000)
    {
        double k = 1e6 / fr.QuadPart / calls;
        Log("skin: %d meshes, %.0f vertices each, old %.1f us, new %.1f us per mesh | largest difference: position %.6f (coordinates up to %.0f), normal %.6f, other %d | left to the engine %d", calls, (double)verts / calls, tOld * k, tNew * k, dPos, size, dNor, other, left);
        tick = now; calls = left = 0; verts = 0; tOld = tNew = 0;
    }
}
static void __cdecl SkinHook(void* o, void* f, SkMesh* m)
{
    if (g_skinFast == 2) { SkCheck(o, f, m); return; }
    if (!g_optOn || !SkRun(m)) ((SkFn)g_skTramp)(o, f, m);
}
static void SkinInstall(BYTE* base)
{
    if (!g_skinFast) return;
    static const BYTE kNext[4] = { 0x83, 0xEC, 0x68, 0x53 };          // mov eax,imm32 | call | sub esp,0x68 | push ebx
    BYTE* f = base + 0x2F3A4; if (f[0] != 0xB8 || f[5] != 0xE8 || memcmp(f + 10, kNext, 4)) { Log("skin: function not as expected, left as is"); return; }
    BYTE* t = (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!t) return;
    memcpy(g_skHead, f, 5); memcpy(t, f, 5); t[5] = 0xE9; *(int*)(t + 6) = (int)(f + 5 - (t + 10)); g_skTramp = t; g_skFn = f;
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)SkinHook - (f + 5)); WriteCode(f, p, 5);
    Log("skin: bone deformation replaced%s", g_skinFast == 2 ? " (with check)" : "");
}
static void SkinRemove() { if (g_skFn) WriteCode(g_skFn, g_skHead, 5); }
