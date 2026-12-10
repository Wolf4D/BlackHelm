// ---- modellog=1 (diag): time every Basic3D `load object` (Load@@YAXKH / KHH / KHHH), CloneShared and
// SetObjectEffectCore while the level loads; per file: ms and size. Report at the first frame.
static int g_mlOn = 0;
typedef void (__cdecl* tLoad2)(DWORD, int); typedef void (__cdecl* tLoad3)(DWORD, int, int); typedef void (__cdecl* tLoad4)(DWORD, int, int, int);
typedef void (__cdecl* tIII)(int, int, int);
static tLoad2 g_mlL2; static tLoad3 g_mlL3; static tLoad4 g_mlL4; static tIII g_mlClone, g_mlFx;
struct MlRec { char path[200]; double ms, tex, fx; DWORD size; };
static int g_mlDepth; static double g_mlTex0, g_mlFx0; static double g_mlTexTot, g_mlFxTot;
static MlRec* g_mlRec; static int g_mlN, g_mlCap; static double g_mlCloneMs, g_mlFxMs; static LONG g_mlCloneN, g_mlFxN; static bool g_mlDone;
static BYTE g_mlTramp[5][24];
static double MlNow() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart * 1000.0 / g_qpf.QuadPart; }
static void MlAdd(DWORD p, double ms)
{
    if (g_mlDone || g_mlDepth) return;   // only outermost loads
    if (g_mlN == g_mlCap) { g_mlCap = g_mlCap ? g_mlCap * 2 : 512; g_mlRec = (MlRec*)realloc(g_mlRec, g_mlCap * sizeof(MlRec)); }
    MlRec& r = g_mlRec[g_mlN++]; _snprintf(r.path, sizeof r.path - 1, "%s", p ? (const char*)p : "(null)"); r.path[sizeof r.path - 1] = 0; r.ms = ms; r.tex = g_texMs - g_mlTex0; r.fx = g_fxLoadMs - g_mlFx0; g_mlTexTot += r.tex; g_mlFxTot += r.fx;
    WIN32_FILE_ATTRIBUTE_DATA a; r.size = GetFileAttributesExA(r.path, GetFileExInfoStandard, &a) ? a.nFileSizeLow : 0;
}
static void __cdecl MlL2(DWORD p, int id) { if (!g_mlDepth) { g_mlTex0 = g_texMs; g_mlFx0 = g_fxLoadMs; } double t = MlNow(); g_mlDepth++; g_mlL2(p, id); g_mlDepth--; MlAdd(p, MlNow() - t); }
static void __cdecl MlL3(DWORD p, int id, int a) { if (!g_mlDepth) { g_mlTex0 = g_texMs; g_mlFx0 = g_fxLoadMs; } double t = MlNow(); g_mlDepth++; g_mlL3(p, id, a); g_mlDepth--; MlAdd(p, MlNow() - t); }
static void __cdecl MlL4(DWORD p, int id, int a, int b) { if (!g_mlDepth) { g_mlTex0 = g_texMs; g_mlFx0 = g_fxLoadMs; } double t = MlNow(); g_mlDepth++; g_mlL4(p, id, a, b); g_mlDepth--; MlAdd(p, MlNow() - t); }
static void __cdecl MlClone(int a, int b, int c) { double t = MlNow(); g_mlClone(a, b, c); if (!g_mlDone) { g_mlCloneMs += MlNow() - t; g_mlCloneN++; } }
static void __cdecl MlFx(int a, int b, int c) { double t = MlNow(); g_mlFx(a, b, c); if (!g_mlDone) { g_mlFxMs += MlNow() - t; g_mlFxN++; } }

// 5-byte jump over a prologue of `n` whole instructions (no relative ones), trampoline = those bytes + jmp back
static void* MlHook(BYTE* f, const BYTE* expect, int n, void* hook, int slot)
{
    if (!f || memcmp(f, expect, n)) return 0;
    BYTE* t = g_mlTramp[slot]; DWORD old; VirtualProtect(t, 24, PAGE_EXECUTE_READWRITE, &old);
    memcpy(t, f, n); t[n] = 0xE9; *(int*)(t + n + 1) = (int)((f + n) - (t + n + 5));
    BYTE j[16]; memset(j, 0x90, sizeof j); j[0] = 0xE9; *(int*)(j + 1) = (int)((BYTE*)hook - (f + 5)); WriteCode(f, j, n);
    return t;
}
static void ModelLogInstall(HMODULE b3)
{
    if (!g_mlOn || !b3) return;
    static const BYTE kLoad[] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x04, 0x01, 0x00, 0x00 };          // push ebp; mov ebp,esp; sub esp,104h
    static const BYTE kClone[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20 };                            // push ebp; mov ebp,esp; sub esp,20h
    static const BYTE kFx[] = { 0x55, 0x8B, 0xEC, 0x51, 0xA1 };                                     // push ebp; mov ebp,esp; push ecx; mov eax,[imm32] (5 bytes, copied whole below)
    g_mlL2 = (tLoad2)MlHook((BYTE*)GetProcAddress(b3, "?Load@@YAXKH@Z"), kLoad, 9, MlL2, 0);
    g_mlL3 = (tLoad3)MlHook((BYTE*)GetProcAddress(b3, "?Load@@YAXKHH@Z"), kLoad, 9, MlL3, 1);
    g_mlL4 = (tLoad4)MlHook((BYTE*)GetProcAddress(b3, "?Load@@YAXKHHH@Z"), kLoad, 9, MlL4, 2);
    g_mlClone = (tIII)MlHook((BYTE*)GetProcAddress(b3, "?CloneShared@@YAXHHH@Z"), kClone, 6, MlClone, 3);
    BYTE* fx = (BYTE*)GetProcAddress(b3, "?SetObjectEffectCore@@YAXHHH@Z");
    if (fx && !memcmp(fx, kFx, 5)) g_mlFx = (tIII)MlHook(fx, fx, 9, MlFx, 4);   // push ebp(1) mov ebp,esp(2) push ecx(1) mov eax,[imm](5) = 9, absolute operand
    Log("modellog: hooked load %d/%d/%d clone %d effect %d", !!g_mlL2, !!g_mlL3, !!g_mlL4, !!g_mlClone, !!g_mlFx);
}
static int MlCmp(const void* a, const void* b) { double d = ((MlRec*)b)->ms - ((MlRec*)a)->ms; return d > 0 ? 1 : d < 0 ? -1 : 0; }
static void ModelLogReport()
{
    if (!g_mlOn || g_mlDone) return;
    g_mlDone = true;
    double tot = 0; DWORD bytes = 0; double byExt[8] = {}; int nExt[8] = {}; const char* ext[8] = { ".x", ".dbo", ".3ds", ".mdl", ".md2", ".md3", "other", "" };
    for (int i = 0; i < g_mlN; i++)
    {
        tot += g_mlRec[i].ms; bytes += g_mlRec[i].size;
        const char* e = strrchr(g_mlRec[i].path, '.'); int k = 6;
        for (int j = 0; j < 6; j++) if (e && !_stricmp(e, ext[j])) k = j;
        byExt[k] += g_mlRec[i].ms; nExt[k]++;
    }
    Log("modellog: %d object loads, %.0f ms (inside: textures %.0f ms, effects %.0f ms), %.1f MB of files; CloneShared %d calls %.0f ms; SetObjectEffectCore %d calls %.0f ms", g_mlN, tot, g_mlTexTot, g_mlFxTot, bytes / 1048576.0, g_mlCloneN, g_mlCloneMs, g_mlFxN, g_mlFxMs);
    for (int j = 0; j < 7; j++) if (nExt[j]) Log("modellog:   %-6s %4d loads %7.0f ms", ext[j], nExt[j], byExt[j]);
    qsort(g_mlRec, g_mlN, sizeof(MlRec), MlCmp);
    for (int i = 0; i < g_mlN && i < 40; i++) Log("modellog:   %7.1f ms (tex %6.1f fx %6.1f) %8u B  %s", g_mlRec[i].ms, g_mlRec[i].tex, g_mlRec[i].fx, g_mlRec[i].size, g_mlRec[i].path);
}
