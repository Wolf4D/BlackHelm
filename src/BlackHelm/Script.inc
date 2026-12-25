// Engine commands the game script calls thousands of times per frame.
static BYTE* ScHook(const char* mod, const char* name, const BYTE* head, int n, void* hook, HMODULE* hm)
{
    HMODULE m = GetModuleHandleA(mod); BYTE* f = m ? (BYTE*)GetProcAddress(m, name) : 0;
    if (!f || memcmp(f, head, n)) { Log("script: %s not as expected, left as is", name); return 0; }
    BYTE* t = (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!t) return 0;
    memcpy(t, f, n); t[n] = 0xE9; *(int*)(t + n + 1) = (int)(f + n - (t + n + 5));
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)hook - (f + 5)); *hm = m;
    WriteCode(f, p, 5); return t;
}

// fastvec (default 1): SetVector4 (DBProVectorsDebug +0x5C20) looks its vector up twice through several nested calls; the script
// calls it ~5400 times per frame. The same two list walks in one function; anything unusual goes to the original.
struct SvNode { int id; void* val; SvNode* next; };
struct SvList { void* vt; SvNode* head; int n; };
typedef void (__cdecl* SetVec4Fn)(int, DWORD, DWORD, DWORD, DWORD);
static BYTE* g_svTramp = 0; static HMODULE g_svMod = 0;
static void* SvFind(const SvList* l, int id) { SvNode* p = l->head; for (int i = 0; i < l->n; i++, p = p->next) if (p->id == id) return p->val; return 0; }
static void __cdecl SetVec4Hook(int id, DWORD x, DWORD y, DWORD z, DWORD w)
{
    if (!g_optOn) { ((SetVec4Fn)g_svTramp)(id, x, y, z, w); return; }
    int* type = (int*)SvFind((SvList*)((BYTE*)g_svMod + 0x1C1F8), id); DWORD* v = (DWORD*)SvFind((SvList*)((BYTE*)g_svMod + 0x1C204), id);
    if (!v || (type && *type != 3)) { ((SetVec4Fn)g_svTramp)(id, x, y, z, w); return; }
    v[0] = x; v[1] = y; v[2] = z; v[3] = w;
}

// odesleep (default 1): the script calls ODE_SetGravity for every physics object in every frame, and the command wakes the body
// even when nothing changes, so bodies at rest never fall asleep and the contact solver works on them all the time.
// A call that changes nothing does not wake; every 32 frames a sleeping body is woken for 6 steps, so that one whose support is gone falls.
typedef void (__cdecl* SetGravFn)(int, int);
static BYTE* g_osTramp = 0; static HMODULE g_osMod = 0; static LONG g_osKept = 0, g_osWoken = 0; static int g_odeSleep = 1;
static void __cdecl SetGravHook(int id, int on)
{
    if (!g_optOn) { ((SetGravFn)g_osTramp)(id, on); return; }
    BYTE* a = *(BYTE**)((BYTE*)g_osMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_osMod + 0x7C430), *body = 0;
    for (; a < e; a += 220) if (*(int*)(a + 0x10) == id) { body = *(BYTE**)(a + 4); break; }
    if (!body) { ((SetGravFn)g_osTramp)(id, on); return; }
    DWORD fl = *(DWORD*)(body + 0x18), tl = *(DWORD*)(body + 0x148), sl = *(DWORD*)(body + 0x14C);
    ((SetGravFn)g_osTramp)(id, on);
    if ((*(DWORD*)(body + 0x18) ^ fl) & 8) return;     // gravity switched: the wake is wanted
    if ((fl & 4) && !((g_frameTotal + id) & 31)) { *(DWORD*)(body + 0x14C) = 6; g_osWoken++; return; }
    *(DWORD*)(body + 0x18) = fl; *(DWORD*)(body + 0x148) = tl; *(DWORD*)(body + 0x14C) = sl; if (fl & 4) g_osKept++;
}
// jumpfix (default 1): while the player moves up, the script turns his speed around (a head bump) when the height after its volume cast is below
// the wanted one by anything at all: "if y - wanted < 0 and speed > 5 then speed = speed * -1", in two places. Next to a wall the cast lowers
// him by a trifle, and about every second jump ended at once. The limit is made -1.5 units: a real ceiling takes more than that away.
// Second fault, on any floor: in the frame a jump starts, the first of the two places also asks "speed < 0 and floor below" = standing, which
// ends the jump, and it uses the speed from before the jump. For a standing player that is 0 give or take a trifle, so jumps were lost at random
// (speed 84 set, then cut to 10). It is given the present speed instead (84 in a jump); the second place already skips a jump's first frames.
// Third fault: a jump may start when "speed > -0.1", floor or no floor. Walking makes the speed -1..-3 now and then, so short presses were lost,
// and at the top of a jump the speed passes 0, so a second jump could start in the air. The condition reads g_jumpGo instead: 0 while the
// player is within 4 units of the height at which he last touched a floor, at most half a second ago (while walking he floats 1-2 units above
// the floor for longer than 80 ms at a time), else -1000. A player at rest has no contacts at all (the script holds him above the floor): he
// counts as standing when his height has not changed by 0.3 for 0.45 s of physics time (3 x real time); the top of a jump lasts 0.35.
// Only a nearly level contact (normal.y > 0.8) is a floor: the edge of a ledge is not. Such an edge also throws the player up: pressed against it in
// a jump, the physics turns his forward speed into speed up. In the air the physics may not leave him more speed up than a plain jump (84 at the
// floor, 0 at 92 units) has at that height; a speed set by the script itself (ladders) stays.
// The game's code has no fixed address, so the two places are looked for once, in the first physics step.
// Fourth fault: the script asks whether the jump key is down, not whether it was pressed. With the key held the player jumped again on every landing,
// under a low ceiling several times a second. Now one press gives one jump; the key has to be let go before the next.
static int g_jumpFix = 1;
static bool JfMatch(const BYTE* p)      // -1 = any byte (addresses)
{
    static const short k[] = { 0xB8,0,0,0xA0,0x40, 0x50, 0xA1,-1,-1,-1,-1, 0x50, 0xBB,-1,-1,-1,-1, 0xFF,0xD3, 0x5B, 0xA3,-1,-1,-1,-1, 0x58,
        0xB8,0,0,0,0, 0x50, 0xA1,-1,-1,-1,-1, 0x50, 0xBB,-1,-1,-1,-1, 0xFF,0xD3 };
    for (int i = 0; i < sizeof k / sizeof *k; i++) if (k[i] >= 0 && p[i] != k[i]) return false;
    return true;
}
static float g_jumpGo = 0; static DWORD g_floorAt = 0; static float g_floorY = 0; static bool g_jumpGoOn = false;
static int* g_jumpKey = 0, *g_jumping = 0;            // the script's "jump key is down" and "in a jump"
static bool JfStart(BYTE* p, DWORD speed)   // speed = address of the script's measured vertical speed; the jump condition is up to 0x6000 before p
{
    static const short k[] = { 0x50, 0xA1,-2,-2,-2,-2, 0x50, 0xBB,-1,-1,-1,-1, 0xFF,0xD3, 0x5B, 0xA3,-1,-1,-1,-1, 0x58, 0xB8,1,0,0,0, 0x50, 0xA1,-1,-1,-1,-1,
        0x8B,0xD8, 0x5A, 0xB8,0,0,0,0, 0x3B,0xDA, 0x0F,0x94,0xC0, 0xA3,-1,-1,-1,-1, 0xB8,0,0,0,0, 0x50, 0xA1,-1,-1,-1,-1 };
    BYTE* at = 0; int n = 0;
    for (BYTE* q = p - 0x6000; q < p - 0x100; q++)
    {
        if (*q != 0x50 || *(DWORD*)(q + 2) != speed) continue;
        bool ok = true; for (int i = 0; ok && i < sizeof k / sizeof *k; i++) ok = k[i] < 0 || q[i] == k[i];
        if (ok) { at = q + 2; n++; }
    }
    if (n != 1) return false;
    g_jumpKey = *(int**)(at + 26); g_jumping = *(int**)(at + 55); float* go = &g_jumpGo; g_jumpGoOn = true; WriteCode(at, &go, 4); return true;
}
static bool JfGround(BYTE* p)           // p = the first head bump place; its ground test is a little before it
{
    static const short k[] = { 0xB8,0,0,0,0, 0x50, 0xBB,-1,-1,-1,-1, 0xFF,0xD3, 0x5B, 0xA3,-1,-1,-1,-1 };                                  // 0 as a float
    static const short e[] = { 0xA1,-1,-1,-1,-1, 0x50, 0xA1,-1,-1,-1,-1, 0x50, 0xBB,-1,-1,-1,-1, 0xFF,0xD3, 0x5B, 0xA3,-1,-1,-1,-1, 0x58, 0xB8,1,0,0,0, 0x50, 0xA1 };
    BYTE* at = 0; int n = 0;
    for (BYTE* q = p - 0x180; q < p - 0x40; q++)
    {
        bool ok = true; for (int i = 0; ok && i < sizeof k / sizeof *k; i++) ok = k[i] < 0 || q[i] == k[i];
        for (int i = 0; ok && i < sizeof e / sizeof *e; i++) ok = e[i] < 0 || q[19 + i] == e[i];
        if (ok) { at = q + 19 + 7; n++; }
    }
    if (n != 1) return false;
    if (!JfStart(p, *(DWORD*)at)) Log("player: jump condition not found, left as it is");
    DWORD now = *(DWORD*)(p + 7); WriteCode(at, &now, 4); return true;       // p + 7: address of the present vertical speed
}
static void JumpFix()
{
    BYTE* at[3]; int n = 0; MEMORY_BASIC_INFORMATION m;
    for (BYTE* a = 0; VirtualQuery(a, &m, sizeof m); a = (BYTE*)m.BaseAddress + m.RegionSize)
    {
        if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE && m.Protect == PAGE_EXECUTE_READWRITE && m.RegionSize > 4000000)
            for (BYTE* p = (BYTE*)m.BaseAddress, *e = p + m.RegionSize - 64; p < e && n < 3; p++) if (*p == 0xB8 && p[4] == 0x40 && JfMatch(p)) at[n++] = p + 27;
        if ((BYTE*)m.BaseAddress + m.RegionSize <= a) break;
    }
    if (n != 2) { Log("player: head bump check not found (%d places), jumps left as they are", n); return; }
    float lim = -1.5f; for (int i = 0; i < 2; i++) WriteCode(at[i], &lim, 4);
    Log("player: jumps fixed (head bump%s)", JfGround(at[0] - 27) ? ", start of a jump" : " only, ground test not found");
}

// plrpush (default 12, 0 = off): the most units the physics may move the player sideways in one step. His sphere has a radius of ~21:
// a step shorter than that cannot take him past a wall, the next step pushes him back out of it. Walking is 6 at most.
// The engine gives the player's contacts an ERP of 1.1 and ODE has no limit, so a character or an object that gets inside the player
// throws him 60 units in one frame (speed ~2000), through a wall and out of the map. The step is left as it is and only a faster move
// is cut short after it (up 1.5 times, down 4 times as much is allowed: the normal push out of the floor is up to 15, falls are fast).
// Less than 12 gets in the way of the normal push out of walls and objects (up to 11 seen): the player stays wedged in and cannot jump.
// That alone is not enough: a body that stays inside him presses him through a wall within several steps. So in contacts between the player and
// a body that can move the depth is taken as 5 units at most (= pushed apart by 5.5 per step); contacts with walls and floors keep theirs.
// Do not use ODE's own limit (contact max correcting velocity, world +0x44): with 100 the player sticks to walls and cannot jump there.
typedef void (__cdecl* OdeStepFn)(BYTE*, float);
typedef void* (__cdecl* OdeContactFn)(void*, void*, BYTE*);
typedef void* (__cdecl* OdeGeomBodyFn)(void*);
static const DWORD kPpCalls[2] = { 0x636D, 0x669A };   // both dJointCreateContact calls of the contact handler
static BYTE* g_ppTramp = 0; static BYTE* g_ppFn = 0; static HMODULE g_ppMod = 0; static float g_plrPush = 12;
static const BYTE kStepHead[7] = { 0x55, 0x8B, 0xEC, 0x83, 0x7D, 0x08, 0x00 };
// plrstuck=1 (test only): logs what holds the player when a movement key is down and he stays in place for half a second
static int g_plrStuck = 0; static char g_psHit[400]; static int g_psLen = 0;
static void PsContact(BYTE* c, BYTE* other)
{
    int id = -1, type = -1; BYTE* a = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_ppMod + 0x7C430);
    for (; a < e; a += 220) if (*(BYTE**)(a + 8) == other) { id = *(int*)(a + 0x10); type = *(int*)(a + 0x68); break; }
    float* n = (float*)(c + 0x3C); if (fabsf(n[1]) > 0.7f || g_psLen > 330) return;
    g_psLen += _snprintf(g_psHit + g_psLen, sizeof g_psHit - 1 - g_psLen, " [id %d type %d normal %.1f %.1f %.1f depth %.1f]", id, type, n[0], n[1], n[2], *(float*)(c + 0x4C));
}
static void PsStep(BYTE* body, const float* want)
{
    static float at[3]; static DWORD since = 0, said = 0; float* p = (float*)(body + 0x98); DWORD t = GetTickCount(), pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    bool key = pid == GetCurrentProcessId() && ((GetAsyncKeyState('W') | GetAsyncKeyState('A') | GetAsyncKeyState('S') | GetAsyncKeyState('D')) & 0x8000);
    if (!key || !since || fabsf(p[0] - at[0]) + fabsf(p[2] - at[2]) > 4) { memcpy(at, p, 12); since = t; }
    else if (t - since > 500 && t - said > 700)
    {
        said = t; char near_[400]; int n = 0; near_[0] = 0;
        for (BYTE* a = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_ppMod + 0x7C430); a < e && n < 330; a += 220)
        {
            BYTE* b = *(BYTE**)(a + 4); if (!b || b == body) continue; float* q = (float*)(b + 0x98);
            if (fabsf(q[0] - p[0]) < 70 && fabsf(q[2] - p[2]) < 70 && fabsf(q[1] - p[1]) < 90)
                n += _snprintf(near_ + n, sizeof near_ - 1 - n, " [id %d type %d at %.0f %.0f %.0f]", *(int*)(a + 0x10), *(int*)(a + 0x68), q[0], q[1], q[2]);
        }
        Log("player: stuck at (%.1f %.1f %.1f), script speed %.0f %.0f %.0f, touches%s, near%s", p[0], p[1], p[2], want[0], want[1], want[2], g_psLen ? g_psHit : " nothing", n ? near_ : " nobody");
    }
    // a rise of more than 95 above the last floor (a jump gives 86), and what pushed him on the way: touches of bodies that raised his speed
    static char push[200]; static int pl = 0; static bool high = false; float vy = *(float*)(body + 0xEC);
    if (t - g_floorAt < 60) { pl = 0; push[0] = 0; high = false; }
    else if (vy > want[1] + 5 && pl < 150) pl += _snprintf(push + pl, sizeof push - 1 - pl, " [%.0f -> %.0f at height %.0f]", want[1], vy, p[1] - g_floorY);
    if (!high && p[1] - g_floorY > 95) { high = true; Log("player: high, %.0f above the last floor at (%.0f %.0f %.0f), pushed up%s", p[1] - g_floorY, p[0], p[1], p[2], pl ? push : " never"); }
    g_psLen = 0; g_psHit[0] = 0;
}

static void MvTouch(const float* n, float side);       // Move.inc
static void* __cdecl OdeContactHook(void* world, void* group, BYTE* c)   // dContact: depth +0x4C, geoms +0x50, +0x54
{
    BYTE* g1 = *(BYTE**)(c + 0x50), *g2 = *(BYTE**)(c + 0x54), *a = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_ppMod + 0x7C430);
    for (; a < e; a += 220) if (*(int*)(a + 0x10) == 0xFFFE)
    {
        BYTE* me = *(BYTE**)(a + 8), *other = g1 == me ? g2 : g2 == me ? g1 : 0; if (!other) break;
        if (g_plrStuck) PsContact(c, other);
        MvTouch((float*)(c + 0x3C), g1 == me ? 1.0f : -1.0f);
        BYTE* mine = *(BYTE**)(a + 4);           // contact point +0x2C, normal +0x3C
        if (mine && fabsf(*(float*)(c + 0x40)) > 0.8f && *(float*)(c + 0x30) < *(float*)(mine + 0x9C)) {
            float y = *(float*)(mine + 0x9C);
            if (g_plrStuck && fabsf(y - g_floorY) > 8)
            {
                int id = -1, ty = -1; for (BYTE* q = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C); q < e; q += 220) if (*(BYTE**)(q + 8) == other) { id = *(int*)(q + 0x10); ty = *(int*)(q + 0x68); }
                float* f = (float*)c; Log("player: new floor at %.0f (was %.0f): id %d type %d, touch %.0f %.0f %.0f normal %.2f %.2f %.2f depth %.2f, speed up %.0f", y, g_floorY, id, ty, f[11], f[12], f[13], f[15], f[16], f[17], f[19], *(float*)(mine + 0xEC));
            }
            g_floorAt = GetTickCount(); g_floorY = y;
        }
        if (g_plrPush > 0 && *(float*)(c + 0x4C) > 5 && ((OdeGeomBodyFn)((BYTE*)g_ppMod + 0xEFC5))(other)) *(float*)(c + 0x4C) = 5;
        break;
    }
    return ((OdeContactFn)((BYTE*)g_ppMod + 0xD388))(world, group, c);
}
static void MvStep(float dt); static float MvRise(), MvHigh();     // Move.inc
static void MvAfter();
static void __cdecl OdeStepHook(BYTE* world, float dt)
{
    static bool first = true; if (first) { first = false; if (g_jumpFix) JumpFix(); }
    if (g_jumpGoOn)
    {
        BYTE* q = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C), *z = *(BYTE**)((BYTE*)g_ppMod + 0x7C430), *b = 0; for (; q < z; q += 220) if (*(int*)(q + 0x10) == 0xFFFE) { b = *(BYTE**)(q + 4); break; }
        static float restY = 0, rest = 0; float y = b ? *(float*)(b + 0x9C) : 0;
        if (!b || !(fabsf(y - restY) < 0.3f)) { restY = y; rest = 0; } else rest += dt;
        if (b && rest >= 0.45f) { if (g_plrStuck && fabsf(y - g_floorY) > 8) Log("player: at rest at %.0f (last floor %.0f), step %.4f", y, g_floorY, dt); g_floorAt = GetTickCount(); g_floorY = y; }
        static bool said = false; if (g_testSlow && !said) { said = true; Log("test: physics step %.4f", dt); }
        g_jumpGo = b && GetTickCount() - g_floorAt <= 500 && fabsf(*(float*)(b + 0x9C) - g_floorY) < 4 ? 0.0f : -1000.0f;
        static bool used = false; if (*g_jumpKey != 1) used = false; else if (g_jumping[0] || g_jumping[1] > 0) used = true;       // [1]: frames left before the next jump
        if (used) g_jumpGo = -1000.0f;
    }
    MvStep(dt);
    if (g_plrPush <= 0) { ((OdeStepFn)g_ppTramp)(world, dt); MvAfter(); return; }
    BYTE* a = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_ppMod + 0x7C430), *body = 0;
    for (; a < e; a += 220) if (*(int*)(a + 0x10) == 0xFFFE) { body = *(BYTE**)(a + 4); break; }   // the player's sphere
    float o[3], want[3]; if (body) { memcpy(o, body + 0x98, 12); memcpy(want, body + 0xE8, 12); }
    ((OdeStepFn)g_ppTramp)(world, dt); MvAfter();
    if (!body) return;
    float* p = (float*)(body + 0x98), *v = (float*)(body + 0xE8), side = g_plrPush, up = 1.5f * side, down = 4 * side;
    float dx = p[0] - o[0], dy = p[1] - o[1], dz = p[2] - o[2], d = sqrtf(dx * dx + dz * dz); bool cut = false;
    if (!(d < 1e6f) || !(fabsf(dy) < 1e6f)) { memcpy(p, o, 12); v[0] = v[1] = v[2] = 0; cut = true; }     // not a number
    else
    {
        if (d > side) { float k = side / d; p[0] = o[0] + dx * k; p[2] = o[2] + dz * k; v[0] *= k; v[2] *= k; cut = true; }
        if (dy > up) { v[1] *= up / dy; p[1] = o[1] + up; cut = true; }
        if (dy < -down) { v[1] *= -down / dy; p[1] = o[1] - down; cut = true; }
    }
    if (g_jumpGoOn && GetTickCount() - g_floorAt > 60)
    {
        float h = (p[1] - g_floorY) / (92 * MvHigh()), up0 = 84 * MvRise(), most = h < 0 ? up0 : h < 1 ? up0 * sqrtf(1 - h) : 0; if (want[1] > most) most = want[1];
        if (v[1] > most) v[1] = most;
    }
    if (g_plrStuck) PsStep(body, want);
    static DWORD tick = 0; DWORD now = GetTickCount();
    if (cut && now - tick > 1000) { tick = now; Log("player: moved %.0f sideways and %.0f up in one step at (%.0f %.0f %.0f), held back", d, dy, o[0], o[1], o[2]); }
}
static void PlrPushInstall()
{
    HMODULE m = GetModuleHandleA("DBProODEDebug.dll"); if ((g_plrPush <= 0 && !g_jumpFix) || !m) return;
    BYTE* f = (BYTE*)m + 0xDE1B; if (memcmp(f, kStepHead, 7) || !IsCallTo((BYTE*)m + kPpCalls[0], (BYTE*)m + 0xD388) || !IsCallTo((BYTE*)m + kPpCalls[1], (BYTE*)m + 0xD388)) { Log("player: physics step not as expected, left as is"); return; }
    BYTE* t = (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!t) return;
    memcpy(t, f, 7); t[7] = 0xE9; *(int*)(t + 8) = (int)(f + 7 - (t + 12)); g_ppTramp = t; g_ppFn = f; g_ppMod = m;
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)OdeStepHook - (f + 5)); WriteCode(f, p, 5);
    for (int i = 0; i < 2; i++) { BYTE* cs = (BYTE*)m + kPpCalls[i]; p[0] = 0xE8; *(int*)(p + 1) = (int)((BYTE*)OdeContactHook - (cs + 5)); WriteCode(cs, p, 5); }
    if (g_plrPush > 0) Log("player: physics moves him sideways by %.0f in a step at most", g_plrPush);
}
static const BYTE kVec[8] = { 0x83, 0xEC, 0x10, 0x56, 0x8B, 0x74, 0x24, 0x18 }, kGrav[5] = { 0x56, 0x8B, 0x74, 0x24, 0x08 };
static void ScriptRemove()
{
    BYTE* f;
    if (g_ppFn) { for (int i = 0; i < 2; i++) { BYTE p[5]; p[0] = 0xE8; *(int*)(p + 1) = 0xD388 - (int)(kPpCalls[i] + 5); WriteCode((BYTE*)g_ppMod + kPpCalls[i], p, 5); } WriteCode(g_ppFn, kStepHead, 5); }
    if (g_svTramp && (f = (BYTE*)GetProcAddress(g_svMod, "?SetVector4@@YAXHMMMM@Z")) != 0) WriteCode(f, kVec, 5);
    if (g_osTramp && (f = (BYTE*)GetProcAddress(g_osMod, "?ODE_SetGravity@@YAXHH@Z")) != 0) WriteCode(f, kGrav, 5);
}
static void ScriptInstall(bool vec)
{
    if (vec && (g_svTramp = ScHook("DBProVectorsDebug.dll", "?SetVector4@@YAXHMMMM@Z", kVec, 8, (void*)SetVec4Hook, &g_svMod)) != 0) Log("script: SetVector4 replaced");
    if (g_odeSleep && (g_osTramp = ScHook("DBProODEDebug.dll", "?ODE_SetGravity@@YAXHH@Z", kGrav, 5, (void*)SetGravHook, &g_osMod)) != 0) Log("script: ODE_SetGravity no longer wakes bodies at rest");
}
