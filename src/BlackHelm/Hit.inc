// hitfast (default 1): a shot tests every triangle of every character near its line with D3DXIntersectTri (DBProBasic3DDebug: IntersectObject,
// also under GetStaticRayCast): 25-45 ms in one frame. Nearly all triangles are missed by far. Those are recognised here with SSE; hits and
// everything within the margin of rounding still go to the original, so the results stay the same.
// 2 = the original runs for all triangles as well, and wrong rejections are counted (log every 5 s).
typedef BOOL (WINAPI* HfTriFn)(const float*, const float*, const float*, const float*, const float*, float*, float*, float*);
static HfTriFn g_triOrig = 0; static int g_hitFast = 1;

static __forceinline __m128 HfLoad(const float* p) { return _mm_movelh_ps(_mm_loadl_pi(_mm_setzero_ps(), (const __m64*)p), _mm_load_ss(p + 2)); }
static __forceinline __m128 HfCross(__m128 a, __m128 b)
{
    __m128 r = _mm_sub_ps(_mm_mul_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(3, 0, 2, 1))), _mm_mul_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(3, 0, 2, 1)), b));
    return _mm_shuffle_ps(r, r, _MM_SHUFFLE(3, 0, 2, 1));
}
static __forceinline float HfSum(__m128 a) { __m128 h = _mm_add_ps(a, _mm_movehl_ps(a, a)); return _mm_cvtss_f32(_mm_add_ss(h, _mm_shuffle_ps(a, a, 1))); }
static __forceinline float HfAbs(__m128 a) { return HfSum(_mm_andnot_ps(_mm_set1_ps(-0.0f), a)); }

static __forceinline bool HfMiss(const float* p0, const float* p1, const float* p2, const float* org, const float* dir)
{
    __m128 a = HfLoad(p0), e1 = _mm_sub_ps(HfLoad(p1), a), e2 = _mm_sub_ps(HfLoad(p2), a), t = _mm_sub_ps(HfLoad(org), a), d = HfLoad(dir);
    __m128 p = HfCross(d, e2), q = HfCross(t, e1);
    float det = HfSum(_mm_mul_ps(e1, p)), u = HfSum(_mm_mul_ps(t, p)), v = HfSum(_mm_mul_ps(d, q));
    if (det < 0) { det = -det; u = -u; v = -v; }
    float m = 1e-5f * HfAbs(d) * (HfAbs(t) + HfAbs(e1)) * (HfAbs(e1) + HfAbs(e2));     // well above the rounding of either version
    return u < -m || v < -m || u + v > det + m;                                        // a NaN gives false: the original decides
}
static BOOL WINAPI HfTri(const float* p0, const float* p1, const float* p2, const float* org, const float* dir, float* u, float* v, float* dist)
{
    if (g_optOn && HfMiss(p0, p1, p2, org, dir)) return FALSE;
    return g_triOrig(p0, p1, p2, org, dir, u, v, dist);
}
static bool g_hfBoxMiss = false; static DWORD g_hfPartWrong = 0;
static BOOL WINAPI HfTriCheck(const float* p0, const float* p1, const float* p2, const float* org, const float* dir, float* u, float* v, float* dist)
{
    static DWORD all = 0, missed = 0, hits = 0, wrong = 0, last = GetTickCount();
    bool miss = HfMiss(p0, p1, p2, org, dir); BOOL r = g_triOrig(p0, p1, p2, org, dir, u, v, dist);
    all++; g_hfPartWrong += g_hfBoxMiss && r; missed += miss; hits += r != 0; wrong += miss && r;
    DWORD now = GetTickCount(); if (now - last > 5000) { last = now; Log("hit: %u triangles, %u rejected early, %u hits, %u wrongly rejected", all, missed, hits, wrong); }
    return r;
}

// One level up: DBProBasic3DDebug +0x3B681 (this in ecx, mesh, from xyz, to xyz, 6 more; al = hit) walks all triangles of one mesh. When the whole
// line passes outside the box around the mesh's vertices, no triangle can be hit: answer "no" at once. The box is taken fresh from the vertices
// each time, since characters are deformed every frame.
struct HfMesh { DWORD p0, fvf, stride, p1, p2; BYTE* v; DWORD p3, nv; BYTE p4[0x44 - 0x20]; struct { WORD stream, ofs; BYTE type, method, usage, index; } decl[17]; };
static_assert(offsetof(HfMesh, v) == 0x14 && offsetof(HfMesh, nv) == 0x1C && offsetof(HfMesh, decl) == 0x44, "mesh layout");
typedef BOOL (__fastcall* HfMeshFn)(void*, void*, HfMesh*, float, float, float, float, float, float, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
static HfMeshFn g_hfMesh = 0; static BYTE* g_hfFn = 0; static BYTE g_hfHead[5];

static bool HfMeshMiss(const HfMesh* m, const float* from, const float* dir)
{
    if (!m || !m->v || !m->nv || m->stride < 12) return false;
    DWORD ofs = 0;
    if (!m->fvf)
    {
        bool ok = false;
        for (int i = 0; i < 17 && m->decl[i].stream != 0xFF; i++) if (m->decl[i].usage == 0) { ofs = m->decl[i].ofs; ok = m->decl[i].stream == 0; }
        if (!ok || ofs) return false;
    }
    const BYTE* p = m->v; __m128 lo = HfLoad((const float*)p), hi = lo;
    for (DWORD i = 1; i < m->nv; i++) { p += m->stride; __m128 x = HfLoad((const float*)p); lo = _mm_min_ps(lo, x); hi = _mm_max_ps(hi, x); }
    float l[4], h[4]; _mm_storeu_ps(l, lo); _mm_storeu_ps(h, hi);
    float t[3], e[3], d[3], size = 0;
    for (int i = 0; i < 3; i++)
    {
        t[i] = from[i] - (l[i] + h[i]) * 0.5f; e[i] = (h[i] - l[i]) * 0.5f; d[i] = fabsf(dir[i]);
        if (!(e[i] < 1e6f)) return false;                                          // broken vertices: the original decides
        size += fabsf(from[i]) + fabsf(l[i]) + fabsf(h[i]);
    }
    float gap = 0.01f + 1e-4f * size;                                              // the box is made larger by this
    for (int i = 0; i < 3; i++) e[i] += gap;
    return fabsf(dir[1] * t[2] - dir[2] * t[1]) > e[1] * d[2] + e[2] * d[1]
        || fabsf(dir[2] * t[0] - dir[0] * t[2]) > e[2] * d[0] + e[0] * d[2]
        || fabsf(dir[0] * t[1] - dir[1] * t[0]) > e[0] * d[1] + e[1] * d[0];
}
static BOOL __fastcall HfMeshHook(void* self, void* edx, HfMesh* m, float x1, float y1, float z1, float x2, float y2, float z2, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f)
{
    float from[3] = { x1, y1, z1 }, dir[3] = { x2 - x1, y2 - y1, z2 - z1 };
    if (g_hitFast == 2)
    {
        g_hfBoxMiss = false;
        static DWORD n = 0, skip = 0, wrong = 0, verts = 0, last = GetTickCount(); static LONGLONG tNew = 0, tOld = 0;
        LARGE_INTEGER q0, q1, q2; QueryPerformanceCounter(&q0); bool miss = HfMeshMiss(m, from, dir); QueryPerformanceCounter(&q1);
        BOOL r = g_hfMesh(self, edx, m, x1, y1, z1, x2, y2, z2, a, b, c, d, e, f); QueryPerformanceCounter(&q2);
        n++; skip += miss; wrong += miss && (r & 0xFF); verts += m ? m->nv : 0; tNew += q1.QuadPart - q0.QuadPart; tOld += q2.QuadPart - q1.QuadPart;
        DWORD now = GetTickCount();
        if (now - last > 5000)
        {
            last = now; LARGE_INTEGER fr; QueryPerformanceFrequency(&fr); double k = 1e3 / fr.QuadPart;
            Log("hit: %u meshes (%u vertices each), %u skipped by the box, %u wrongly skipped | box %.0f ms, all triangles %.0f ms", n, verts / n, skip, wrong, tNew * k, tOld * k);
        }
        return r;
    }
    if (g_optOn && HfMeshMiss(m, from, dir))
    {
        memcpy((BYTE*)self + 0x1C, from, 12); float to[3] = { x2, y2, z2 }; memcpy((BYTE*)self + 0x28, to, 12);      // the original stores the line here
        return FALSE;
    }
    return g_hfMesh(self, edx, m, x1, y1, z1, x2, y2, z2, a, b, c, d, e, f);
}
// The other loop over triangles, +0x15DDD (IntersectObject, most of the work): the line is already in the mesh's own space there. At +0x15F76 the
// engine takes the vertex pointer and leaves the mesh out when it is 0; a mesh whose box is missed gets that 0.
static BYTE* g_hfPart = 0; static BYTE g_hfPartHead[5]; static DWORD g_hfPartRet = 0;
static BYTE* __cdecl HfPart(const HfMesh* m, const float* from, const float* dir)
{
    if (!g_optOn) return m->v;
    bool miss = HfMeshMiss(m, from, dir);
    if (g_hitFast == 2)
    {
        static DWORD n = 0, skip = 0, tris = 0, tskip = 0, last = GetTickCount();
        DWORD t = *(const DWORD*)((const BYTE*)m + 0x2C); g_hfBoxMiss = miss; n++; skip += miss; tris += t; if (miss) tskip += t;
        DWORD now = GetTickCount(); if (now - last > 5000) { last = now; Log("hit: parts of objects: %u with %u triangles, box skips %u with %u, hits in skipped ones %u", n, tris, skip, tskip, g_hfPartWrong); }
        return m->v;
    }
    return miss ? 0 : m->v;
}
static __declspec(naked) void HfPartStub()
{
    __asm
    {
        push eax
        push edx
        lea eax, [ebp - 0x34]
        push eax
        lea eax, [ebp + 8]
        push eax
        push ebx
        call HfPart
        add esp, 12
        mov ebx, eax
        pop edx
        pop eax
        xor ecx, ecx
        jmp dword ptr [g_hfPartRet]
    }
}
static void HitInstall(BYTE* base)
{
    if (!g_hitFast) return;
    HookIat(base, "d3dx9_31.dll", "D3DXIntersectTri", g_hitFast == 2 ? (void*)HfTriCheck : (void*)HfTri, (void**)&g_triOrig);
    static const BYTE kHead[11] = { 0x55, 0x8D, 0x6C, 0x24, 0xBC, 0x81, 0xEC, 0xA8, 0x01, 0, 0 };                    // push ebp | lea ebp,[esp-44] | sub esp,1A8
    BYTE* f = base + 0x3B681; BYTE* t = memcmp(f, kHead, 11) ? 0 : (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (t)
    {
        memcpy(g_hfHead, f, 5); memcpy(t, f, 5); t[5] = 0xE9; *(int*)(t + 6) = (int)(f + 5 - (t + 10)); g_hfMesh = (HfMeshFn)t; g_hfFn = f;
        BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)HfMeshHook - (f + 5)); WriteCode(f, p, 5);
    }
    static const BYTE kPart[16] = { 0x8B, 0x5B, 0x14, 0x33, 0xC9, 0xD9, 0x5D, 0x4C, 0x3B, 0xD9, 0x0F, 0x84, 0x1A, 0x02, 0, 0 };   // mov ebx,[ebx+14] | xor ecx,ecx | fstp | cmp ebx,ecx | je
    BYTE* q = base + 0x15F76;
    if (!memcmp(q, kPart, 16))
    {
        memcpy(g_hfPartHead, q, 5); g_hfPartRet = (DWORD)(q + 5); g_hfPart = q;
        BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)HfPartStub - (q + 5)); WriteCode(q, p, 5);
    }
    else t = 0;
    Log("hit: triangle test %s, box test %s%s", g_triOrig ? "shortened" : "not found", t ? "added" : "not added (function not as expected)", g_hitFast == 2 ? " (with check)" : "");
}
static void HitRemove() { if (g_hfPart) WriteCode(g_hfPart, g_hfPartHead, 5); if (g_hfFn) WriteCode(g_hfFn, g_hfHead, 5); }
