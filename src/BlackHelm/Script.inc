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

// odesleep (trial, default 0): the script calls ODE_SetGravity for every physics object in every frame, and the command wakes the body
// even when nothing changes, so bodies at rest never fall asleep and the contact solver works on them all the time.
// With 1 a call that changes nothing does not wake; every 32 frames a sleeping body is woken for 6 steps, so that one whose support is gone falls.
typedef void (__cdecl* SetGravFn)(int, int);
static BYTE* g_osTramp = 0; static HMODULE g_osMod = 0; static LONG g_osKept = 0, g_osWoken = 0; static int g_odeSleep = 0;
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
static const BYTE kVec[8] = { 0x83, 0xEC, 0x10, 0x56, 0x8B, 0x74, 0x24, 0x18 }, kGrav[5] = { 0x56, 0x8B, 0x74, 0x24, 0x08 };
static void ScriptRemove()
{
    BYTE* f;
    if (g_svTramp && (f = (BYTE*)GetProcAddress(g_svMod, "?SetVector4@@YAXHMMMM@Z")) != 0) WriteCode(f, kVec, 5);
    if (g_osTramp && (f = (BYTE*)GetProcAddress(g_osMod, "?ODE_SetGravity@@YAXHH@Z")) != 0) WriteCode(f, kGrav, 5);
}
static void ScriptInstall(bool vec)
{
    if (vec && (g_svTramp = ScHook("DBProVectorsDebug.dll", "?SetVector4@@YAXHMMMM@Z", kVec, 8, (void*)SetVec4Hook, &g_svMod)) != 0) Log("script: SetVector4 replaced");
    if (g_odeSleep && (g_osTramp = ScHook("DBProODEDebug.dll", "?ODE_SetGravity@@YAXHH@Z", kGrav, 5, (void*)SetGravHook, &g_osMod)) != 0) Log("script: ODE_SetGravity no longer wakes bodies at rest");
}
