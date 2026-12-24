// seamfix (default 1): the engine tests the player's way with a swept ellipsoid (GetStaticVolumeCast, radius 10 x 30 x 10). A standing player's
// ellipsoid touches the floor exactly; when rounding leaves it a thousandth below, every third cast that starts near the edge of a floor tile (lines
// of the 100-unit grid, where doorways are too) takes the edge for an obstacle: the routine slides five times on the spot and returns the start.
// The next cast begins there again. After ~6 units the script takes that for a wall, pushes the player back and cuts his run-up: he stands still with
// the key held, and a jump that starts there ends at once (a "head bump").
// A cast that did not move at all is made again a little higher and without the way down. A wall stops that one as well; if it gets on, the stop
// was the floor.
typedef int (__cdecl* SeamFn)(float, float, float, float, float, float, float);
static int g_castFast = 1, g_seamFix = 1, g_seamLog = 0; static BYTE* g_seamTramp = 0; static BYTE* g_seamFn = 0; static BYTE g_seamHead[5]; static DWORD g_seamHit = 0, g_seamFreed = 0;
static int __cdecl SeamCast2(float x, float y, float z, float tx, float ty, float tz, float f)
{
    SeamFn cast = (SeamFn)g_seamTramp; int hit = cast(x, y, z, tx, ty, tz, f); if (!hit || !g_seamFix) return hit;
    float dx = tx - x, dy = ty - y, dz = tz - z, up = dy > 0 ? dy : 0, want = dx * dx + dz * dz + up * up;
    float* pos = (float*)(g_base + 0xBBE40), *off = (float*)(g_base + 0xBBE58);
    if (!(want > 0.0004f) || off[0] * off[0] + off[1] * off[1] + off[2] * off[2] > want * 0.0004f) return hit;       // moved on
    BYTE keep[0x3C]; memcpy(keep, g_base + 0xBBE40, sizeof keep); g_seamHit++;                                       // place, offset, polygon, floor flag
    static const float lift[2] = { 0.1f, 0.6f }; if (dy < 0) { dy = 0; ty = y; }
    for (int i = 0; i < 2; i++)
    {
        int h = cast(x, y + lift[i], z, tx, ty + lift[i], tz, f); float got = h ? off[0] * dx + off[2] * dz + off[1] * up : want;
        if (got > want * 0.25f)
        {
            float o[3] = { h ? off[0] : dx, h ? off[1] : dy, h ? off[2] : dz }; if (o[1] < 0.002f) o[1] = 0.002f;       // and out of the floor, or the next cast stops again
            memcpy(g_base + 0xBBE40, keep, sizeof keep);
            for (int k = 0; k < 3; k++) off[k] = o[k]; pos[0] = x + o[0]; pos[1] = y + o[1]; pos[2] = z + o[2]; g_seamFreed++;
            if (g_seamLog) Log("seam: %.2f %.2f %.2f to %.2f %.2f %.2f stood still, lifted by %.1f it goes %.2f %.2f %.2f", x, y, z, tx, ty, tz, lift[i], o[0], o[1], o[2]);
            return hit;
        }
    }
    memcpy(g_base + 0xBBE40, keep, sizeof keep);
    if (g_seamLog) { static DWORD said = 0; if (GetTickCount() - said > 300) { said = GetTickCount(); Log("seam: %.2f %.2f %.2f to %.2f %.2f %.2f is blocked (stops %u, freed %u)", x, y, z, tx, ty, tz, g_seamHit, g_seamFreed); } }
    return hit;
}
static int __cdecl SeamCast(float x, float y, float z, float tx, float ty, float tz, float f)
{
    if (!g_seamLog) return SeamCast2(x, y, z, tx, ty, tz, f);
    static LARGE_INTEGER fr; static __int64 sum = 0, worst = 0; static DWORD at = 0, n = 0, h0 = 0; LARGE_INTEGER a, b; if (!fr.QuadPart) QueryPerformanceFrequency(&fr);
    QueryPerformanceCounter(&a); int hit = SeamCast2(x, y, z, tx, ty, tz, f); QueryPerformanceCounter(&b);
    __int64 d = b.QuadPart - a.QuadPart; sum += d; if (d > worst) worst = d; n++; DWORD t = GetTickCount();
    if (t - at >= 1000) { Log("seam: fix %d, %u casts, %u repeated, %.2f ms each, worst %.2f ms, %.0f ms in a second", g_seamFix, n, g_seamHit - h0, sum * 1000.0 / fr.QuadPart / n, worst * 1000.0 / fr.QuadPart, sum * 1000.0 / fr.QuadPart); at = t; n = 0; sum = worst = 0; h0 = g_seamHit; g_seamFix = CfNum("seamfix", 1) != 0; g_castFast = (int)CfNum("castfast", 1); }
    return hit;
}
static void SeamInstall()
{
    static const BYTE head[5] = { 0x55, 0x8B, 0xEC, 0x8B, 0x0D };       // push ebp; mov ebp, esp; mov ecx, [address]
    if (!g_seamFix && !g_seamLog) return;
    BYTE* f = (BYTE*)GetProcAddress((HMODULE)g_base, "?GetStaticVolumeCast@@YAHMMMMMMM@Z"); if (!f || memcmp(f, head, 5)) { Log("seam: volume cast not as expected, left as is"); return; }
    BYTE* t = (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!t) return;
    memcpy(t, f, 9); t[9] = 0xE9; *(int*)(t + 10) = (int)(f + 9 - (t + 14)); memcpy(g_seamHead, f, 5); g_seamTramp = t; g_seamFn = f;
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)SeamCast - (f + 5)); WriteCode(f, p, 5);
}
static void SeamRemove() { if (g_seamFn) WriteCode(g_seamFn, g_seamHead, 5); g_seamFn = 0; }
