// plrinertia (default 0, a game design option): the player speeds up, slows down and turns as in Half-Life 1. The engine's script sets his
// speed anew every frame: a short run-up, a stop and a turn at once, and a jump keeps the speed it began with.
//   on the floor  friction plrfriction (4 per second, at least as at the speed plrstop), then speed is added towards the wanted direction (plraccel = 10)
//   in the air    no friction; the keys add speed only while the part of it in their direction is below plrair (units per second)
// plrgravity (default 1): gravity for the player off the floor, plrjump (default 1): height of a jump; the start speed follows from both.
// Fall damage goes by the height in the engine, so it does not change.
// Where: the script has the wanted speed ready and is about to test the way with a volume cast; "mov eax, [speed x]" there becomes a call of
// MvStub, so walls, steps and doors are tested with the changed speed. The variables lie in one block, their offsets are those of BIMA v3.5.
// Water, ladders and scripts that take the player over are left alone. Speeds in the script are a third of units per second (physics time runs 3x).
enum { MV_X = 0xC4F, MV_Y = 0xC53, MV_Z = 0xC57, MV_SPEED = 0xBEB, MV_PX = 0xBC7, MV_NX = 0xE42, MV_ANGLE = 0x29A3, MV_JUMP = 0x20CF, MV_WATER = 0x2A9B, MV_DEPTH = 0x3FE7, MV_LADDER = 0x28E3 };
static int g_mvOn = 0, g_mvLog = 0; static float g_mvAccel = 10, g_mvFric = 4, g_mvStop = 45, g_mvAir = 15, g_mvGrav = 1, g_mvJump = 1;
static BYTE* g_mvBase = 0; static BYTE* g_mvX = 0; static float g_mvDt = 0; static float g_mvV[2], g_mvSet[2]; static bool g_mvFloor = true;
// A wall takes away the part of the speed that goes into it, as much as the physics took; the rest slides along. Floors, slopes and the edges of steps do not count.
static float g_mvWall[8][2], g_mvPre[2]; static int g_mvWalls = 0;
static void MvTouch(const float* n, float side)
{
    float l = sqrtf(n[0] * n[0] + n[2] * n[2]); if (g_mvWalls >= 8 || fabsf(n[1]) > 0.5f || l < 0.1f) return;
    g_mvWall[g_mvWalls][0] = n[0] / l * side; g_mvWall[g_mvWalls++][1] = n[2] / l * side;
}
static BYTE* MvBody()
{
    BYTE* a = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_ppMod + 0x7C430);
    for (; a < e; a += 220) if (*(int*)(a + 0x10) == 0xFFFE) return *(BYTE**)(a + 4);
    return 0;
}
static float& MvF(int off) { return *(float*)(g_mvBase + off); }
static int MvI(int off) { return *(int*)(g_mvBase + off); }
static bool MvFree() { return (MvI(MV_WATER) == 1 || (MvI(MV_DEPTH) < 15 && MvI(MV_WATER) == 0)) || MvI(MV_LADDER) != 0; }    // swims or climbs
static void MvSettings(bool first)
{
    static FILETIME seen; static DWORD at = 0; WIN32_FILE_ATTRIBUTE_DATA a; DWORD now = GetTickCount();
    if (!first && now - at < 1000) return;
    at = now; if (!GetFileAttributesExA(g_cfIni, GetFileExInfoStandard, &a) || (!first && !CompareFileTime(&a.ftLastWriteTime, &seen))) return;
    seen = a.ftLastWriteTime;
    #define MV_NUM(v, key, def, lo, hi) v = CfNum(key, def); if (!(v >= lo)) v = lo; if (v > hi) v = hi;
    g_mvOn = CfNum("plrinertia", 0) != 0; g_mvLog = CfNum("plrlog", 0) != 0;
    MV_NUM(g_mvAccel, "plraccel", 10, 1, 100) MV_NUM(g_mvFric, "plrfriction", 4, 0.2f, 50) MV_NUM(g_mvStop, "plrstop", 45, 0, 500) MV_NUM(g_mvAir, "plrair", 15, 0, 500)
    MV_NUM(g_mvGrav, "plrgravity", 1, 1, 4) MV_NUM(g_mvJump, "plrjump", 1, 0.2f, 3)
    if (g_mvOn || g_mvGrav != 1 || g_mvJump != 1) Log("move: inertia %d (accel %.1f, friction %.1f, stop %.0f, air %.0f), gravity %.2f, jump %.2f", g_mvOn, g_mvAccel, g_mvFric, g_mvStop, g_mvAir, g_mvGrav, g_mvJump);
}
static int g_mvLive = 1;                 // 0 = the engine's gravity and jump (Switch.inc); never changes in the middle of a jump, its start speed goes with the gravity
static float MvRise() { return g_mvBase && g_mvLive ? sqrtf(g_mvGrav * g_mvJump) : 1; }     // start speed of a jump, 1 = the engine's 84
static float MvHigh() { return g_mvBase && g_mvLive ? g_mvJump : 1; }
static void __cdecl MvFrame()
{
    static bool jumped = false; float dt = g_mvDt; g_mvDt = 0; if (dt > 0.1f) dt = 0.1f;
    float x = MvF(MV_X), z = MvF(MV_Z); BYTE* b = MvBody(); bool jump = MvI(MV_JUMP) != 0, freeMove = MvFree();
    if (jump && !jumped && !freeMove) MvF(MV_Y) *= MvRise();
    jumped = jump;
    if (!g_mvOn || !g_optOn || !b || freeMove || !(fabsf(x) + fabsf(z) < 1e4f)) { g_mvV[0] = x; g_mvV[1] = z; g_mvSet[0] = x; g_mvSet[1] = z; return; }
    const float* act = (const float*)(b + 0xE8); float y = *(float*)(b + 0x9C); float* v = g_mvV;
    if (!g_mvFloor)                      // in the air: the volume cast may have cut the way short (it leaves a quarter of the speed, along the wall)
    {
        float c0 = 4 * g_mvPre[0] - g_mvSet[0], c1 = 4 * g_mvPre[1] - g_mvSet[1], l = sqrtf(c0 * c0 + c1 * c1);
        if (l > 1 && fabsf(g_mvPre[0] - g_mvSet[0]) + fabsf(g_mvPre[1] - g_mvSet[1]) > 0.5f) { float in = (v[0] * c0 + v[1] * c1) / l; if (in < 0) { v[0] -= in * c0 / l; v[1] -= in * c1 / l; } }
    }
    bool floor = !jump && GetTickCount() - g_floorAt <= 500 && fabsf(y - g_floorY) < 12;
    g_mvFloor = floor;
    if (jump) { float a = MvF(MV_ANGLE) * 0.0174532925f, s = MvF(MV_SPEED); x = sinf(a) * s; z = cosf(a) * s; }     // the script keeps the speed of the start, the keys are still read
    float wish = sqrtf(x * x + z * z), dx = wish > 0.01f ? x / wish : 0, dz = wish > 0.01f ? z / wish : 0;
    float sp = sqrtf(v[0] * v[0] + v[1] * v[1]);
    if (floor && sp > 0) { float drop = (sp > g_mvStop / 3 ? sp : g_mvStop / 3) * g_mvFric * dt, k = sp > drop ? (sp - drop) / sp : 0; v[0] *= k; v[1] *= k; }
    float cap = floor || wish < g_mvAir / 3 ? wish : g_mvAir / 3, add = cap - (v[0] * dx + v[1] * dz);
    if (add > 0 && wish > 0.01f) { float acc = g_mvAccel * wish * dt; if (acc > add) acc = add; v[0] += dx * acc; v[1] += dz * acc; }
    if (g_mvLog)
    {
        static DWORD said = 0; DWORD t = GetTickCount();
        if (t - said >= 20 && (sp > 0.1f || wish > 0.1f || !floor)) { said = t; Log("move: %s dt %.4f wish %.1f (%.1f %.1f) set before %.1f %.1f, had %.1f %.1f, now %.1f %.1f | y %.1f vy %.1f at %.1f %.1f", floor ? "floor" : jump ? "jump" : "air", dt, wish, x, z, g_mvSet[0], g_mvSet[1], act[0], act[2], v[0], v[1], y, act[1], *(float*)(b + 0x98), *(float*)(b + 0xA0)); }
    }
    MvF(MV_X) = g_mvSet[0] = v[0]; MvF(MV_Z) = g_mvSet[1] = v[1];
}
static __declspec(naked) void MvStub() { __asm { pushad } __asm { call MvFrame } __asm { popad } __asm { mov eax, g_mvX } __asm { mov eax, [eax] } __asm { ret } }
static void MvInstall()                   // in the first physics step: the program is unpacked and running
{
    static const short k[] = { 0xB8,0,0,0x80,0x40, 0x50, 0xA1,-1,-1,-1,-1, 0x50, 0xBB,-1,-1,-1,-1, 0xFF,0xD3, 0x5B, 0xA3,-1,-1,-1,-1, 0x58, 0xA1,-1,-1,-1,-1, 0x50, 0xA1,-1,-1,-1,-1,
        0x50, 0xBB,-1,-1,-1,-1, 0xFF,0xD3, 0x5B, 0xA3,-1,-1,-1,-1, 0x58, 0xA1,-1,-1,-1,-1, 0xA3,-1,-1,-1,-1 };
    BYTE* at = 0; int n = 0; MEMORY_BASIC_INFORMATION m;
    for (BYTE* a = 0; VirtualQuery(a, &m, sizeof m); a = (BYTE*)m.BaseAddress + m.RegionSize)
    {
        if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE && m.Protect == PAGE_EXECUTE_READWRITE && m.RegionSize > 4000000)
            for (BYTE* p = (BYTE*)m.BaseAddress, *e = p + m.RegionSize - 0x200; p < e; p++)
            {
                if (*p != 0xB8 || p[4] != 0x40 || p[3] != 0x80) continue;
                bool ok = true; for (int i = 0; ok && i < sizeof k / sizeof *k; i++) ok = k[i] < 0 || p[i] == k[i];
                BYTE* base = ok ? *(BYTE**)(p + 7) - MV_X : 0;                  // the three speeds follow each other: offsets +0xF9 and +0x180 in the code
                if (ok && *(BYTE**)(p + 0x22 - 1) == base + MV_PX && *(BYTE**)(p + 0x3A) == base + MV_NX && *(BYTE**)(p + 0x5F) == base + MV_WATER && *(BYTE**)(p + 0x7C) == base + MV_DEPTH
                    && *(BYTE**)(p + 0xEC) == base + MV_Y && *(BYTE**)(p + 0x187) == base + MV_Z) { at = p; n++; }
            }
        if ((BYTE*)m.BaseAddress + m.RegionSize <= a) break;
    }
    if (n != 1) { Log("move: place in the script not found (%d), inertia, gravity and jump left as they are", n); return; }
    g_mvX = *(BYTE**)(at + 7); g_mvBase = g_mvX - MV_X;
    BYTE c[5]; c[0] = 0xE8; *(int*)(c + 1) = (int)((BYTE*)MvStub - (at + 11)); WriteCode(at + 6, c, 5); Log("move: script hooked");
}
static void MvAfter()                     // after each physics step
{
    BYTE* b = g_mvBase && g_mvOn && g_optOn ? MvBody() : 0;
    for (int i = 0; b && i < g_mvWalls; i++)
    {
        const float* n = g_mvWall[i]; float took = (*(float*)(b + 0xE8) - g_mvPre[0]) * n[0] + (*(float*)(b + 0xF0) - g_mvPre[1]) * n[1], in = -(g_mvV[0] * n[0] + g_mvV[1] * n[1]);
        if (took > in) took = in;
        if (took > 0) { g_mvV[0] += n[0] * took; g_mvV[1] += n[1] * took; }
    }
    g_mvWalls = 0;
}
static void MvStep(float dt)              // before each physics step
{
    static int state = 0;
    MvSettings(state == 0); if (state == 0) state = 1;
    if (state == 1 && (g_mvOn || g_mvGrav != 1 || g_mvJump != 1 || g_mvLog)) { state = 2; MvInstall(); }
    if (!g_mvBase) return;
    if (!MvI(MV_JUMP)) g_mvLive = g_optOn;
    if (g_mvLog && MvF(0xE46) - MvF(0x2E9F) < -0.2f && fabsf(MvF(MV_Y)) > 20) Log("move: cast lowers a jump by %.2f, speed up %.0f, %.0f over the floor", MvF(0x2E9F) - MvF(0xE46), MvF(MV_Y), MvF(0x2E9F) - g_floorY);
    g_mvDt += dt / 3; BYTE* b = MvBody(); if (b) { g_mvPre[0] = *(float*)(b + 0xE8); g_mvPre[1] = *(float*)(b + 0xF0); }
    if (!b || !g_mvLive || g_mvGrav == 1 || MvFree() || (*(DWORD*)(b + 0x18) & 8)) return;      // flag 8 = no gravity
    float* vy = (float*)(b + 0xEC); bool off = MvI(MV_JUMP) != 0 || GetTickCount() - g_floorAt > 500 || *(float*)(b + 0x9C) > g_floorY + 4 || *(float*)(b + 0x9C) < g_floorY - 4;
    if (off && *vy > -200) *vy -= (g_mvGrav - 1) * 40 * dt;                      // 40 = the engine's own: 84 up, 88 units high; not in a long fall, a step must stay shorter than the player
}
