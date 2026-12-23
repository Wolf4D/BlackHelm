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
    BYTE* a = *(BYTE**)((BYTE*)g_osMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_osMod + 0x7C430), *body = 0;
    for (; a < e; a += 220) if (*(int*)(a + 0x10) == id) { body = *(BYTE**)(a + 4); break; }
    if (!body) { ((SetGravFn)g_osTramp)(id, on); return; }
    DWORD fl = *(DWORD*)(body + 0x18), tl = *(DWORD*)(body + 0x148), sl = *(DWORD*)(body + 0x14C);
    ((SetGravFn)g_osTramp)(id, on);
    if ((*(DWORD*)(body + 0x18) ^ fl) & 8) return;     // gravity switched: the wake is wanted
    if ((fl & 4) && !((g_frameTotal + id) & 31)) { *(DWORD*)(body + 0x14C) = 6; g_osWoken++; return; }
    *(DWORD*)(body + 0x18) = fl; *(DWORD*)(body + 0x148) = tl; *(DWORD*)(body + 0x14C) = sl; if (fl & 4) g_osKept++;
}
// plrpush (default 100, 0 = off): how fast overlapping bodies may push each other apart (the script moves the player at 60 at most).
// The engine gives the player's contacts an ERP of 1.1 and ODE has no limit, so a character or an object that gets inside the player
// throws him 60 units in one frame (speed ~2000), through a wall and out of the map. The limit is ODE's own (contact max correcting
// velocity, world +0x44). Second guard: a step that still moves the player sideways faster than twice the limit is cut short.
typedef void (__cdecl* OdeStepFn)(BYTE*, float);
static BYTE* g_ppTramp = 0; static BYTE* g_ppFn = 0; static HMODULE g_ppMod = 0; static float g_plrPush = 100;
static const BYTE kStepHead[7] = { 0x55, 0x8B, 0xEC, 0x83, 0x7D, 0x08, 0x00 };
static void __cdecl OdeStepHook(BYTE* world, float dt)
{
    *(float*)(world + 0x44) = g_plrPush;
    BYTE* a = *(BYTE**)((BYTE*)g_ppMod + 0x7C42C), *e = *(BYTE**)((BYTE*)g_ppMod + 0x7C430), *body = 0;
    for (; a < e; a += 220) if (*(int*)(a + 0x10) == 0xFFFE) { body = *(BYTE**)(a + 4); break; }   // the player's sphere
    float x = 0, z = 0; if (body) { x = *(float*)(body + 0x98); z = *(float*)(body + 0xA0); }
    ((OdeStepFn)g_ppTramp)(world, dt);
    if (!body) return;
    float* p = (float*)(body + 0x98); float dx = p[0] - x, dz = p[2] - z, d = sqrtf(dx * dx + dz * dz), most = 2 * g_plrPush * dt;
    if (d <= most) return;
    if (!(d < 1e6f)) { p[0] = x; p[2] = z; } else { p[0] = x + dx * most / d; p[2] = z + dz * most / d; }
    static DWORD tick = 0; DWORD now = GetTickCount();
    if (now - tick > 1000) { tick = now; Log("player: thrown %.0f units in one step at (%.0f %.0f %.0f), held back", d, x, p[1], z); }
}
static void PlrPushInstall()
{
    HMODULE m = GetModuleHandleA("DBProODEDebug.dll"); if (g_plrPush <= 0 || !m) return;
    BYTE* f = (BYTE*)m + 0xDE1B; if (memcmp(f, kStepHead, 7)) { Log("player: physics step not as expected, left as is"); return; }
    BYTE* t = (BYTE*)VirtualAlloc(0, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!t) return;
    memcpy(t, f, 7); t[7] = 0xE9; *(int*)(t + 8) = (int)(f + 7 - (t + 12)); g_ppTramp = t; g_ppFn = f; g_ppMod = m;
    BYTE p[5]; p[0] = 0xE9; *(int*)(p + 1) = (int)((BYTE*)OdeStepHook - (f + 5)); WriteCode(f, p, 5);
    Log("player: bodies push each other apart at %.0f at most", g_plrPush);
}
static const BYTE kVec[8] = { 0x83, 0xEC, 0x10, 0x56, 0x8B, 0x74, 0x24, 0x18 }, kGrav[5] = { 0x56, 0x8B, 0x74, 0x24, 0x08 };
static void ScriptRemove()
{
    BYTE* f;
    if (g_ppFn) WriteCode(g_ppFn, kStepHead, 5);
    if (g_svTramp && (f = (BYTE*)GetProcAddress(g_svMod, "?SetVector4@@YAXHMMMM@Z")) != 0) WriteCode(f, kVec, 5);
    if (g_osTramp && (f = (BYTE*)GetProcAddress(g_osMod, "?ODE_SetGravity@@YAXHH@Z")) != 0) WriteCode(f, kGrav, 5);
}
static void ScriptInstall(bool vec)
{
    if (vec && (g_svTramp = ScHook("DBProVectorsDebug.dll", "?SetVector4@@YAXHMMMM@Z", kVec, 8, (void*)SetVec4Hook, &g_svMod)) != 0) Log("script: SetVector4 replaced");
    if (g_odeSleep && (g_osTramp = ScHook("DBProODEDebug.dll", "?ODE_SetGravity@@YAXHH@Z", kGrav, 5, (void*)SetGravHook, &g_osMod)) != 0) Log("script: ODE_SetGravity no longer wakes bodies at rest");
}
