// cores (default 1): processors made of several groups of cores with an L3 cache of their own (AMD with two chiplets). Windows
// moves the game between the groups and keeps it on the one where all other programs run; every move empties the cache.
// The game is kept on one group: of those with the largest L3 and at least 6 cores, the one with the least work of other
// programs. Checked every 5 s; moved when another group has been freer by more than one core twice in a row.
// CPU sets are used (a preference, not a hard mask; child processes do not get it). One group only: nothing is done.
struct CgGroup { DWORD mask; ULONG ids[32]; int n, cores; DWORD l3; bool cpu0; };
static CgGroup g_cg[8]; static int g_cgN = 0, g_cgCur = -1;
typedef BOOL (WINAPI* CgInfoFn)(void*, ULONG, ULONG*, HANDLE, ULONG);
typedef BOOL (WINAPI* CgSetFn)(HANDLE, const ULONG*, ULONG);
typedef LONG (WINAPI* CgNtFn)(int, void*, ULONG, ULONG*);
static CgSetFn g_cgSet = 0; static CgNtFn g_cgNt = 0;
struct CgPerf { LARGE_INTEGER idle, kernel, user, dpc, intr; ULONG cnt; };   // kernel includes idle

static bool CgBusy(LONGLONG* busy, LONGLONG* own)   // 100 ns units so far, per logical processor; own = this process
{
    CgPerf p[64]; ULONG got = 0;
    if (g_cgNt(8, p, sizeof p, &got) < 0) return false;
    for (int i = 0; i < 32; i++) busy[i] = i < (int)(got / sizeof(CgPerf)) ? p[i].kernel.QuadPart + p[i].user.QuadPart - p[i].idle.QuadPart : 0;
    FILETIME c, e, k, u; if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return false;
    *own = (((LONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((LONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime);
    return true;
}
static bool CgUse(int g)
{
    if (!g_cgSet(GetCurrentProcess(), g_cg[g].ids, g_cg[g].n)) { Log("cores: SetProcessDefaultCpuSets failed (%u)", GetLastError()); return false; }
    g_cgCur = g; return true;
}
static DWORD WINAPI CgThread(void*)
{
    LONGLONG a[32], b[32], oa, ob; int votes = 0, voted = -1;
    if (!CgBusy(a, &oa)) return 0;
    LARGE_INTEGER t0, t1, f; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    for (;;)
    {
        Sleep(5000);
        if (!CgBusy(b, &ob)) return 0;
        QueryPerformanceCounter(&t1); double span = (t1.QuadPart - t0.QuadPart) * 1e7 / f.QuadPart, load[8]; int best = 0;
        for (int g = 0; g < g_cgN; g++)
        {
            LONGLONG s = 0; for (int i = 0; i < 32; i++) if (g_cg[g].mask >> i & 1) s += b[i] - a[i];
            if (g == g_cgCur) s -= ob - oa;
            load[g] = s > 0 ? s / span : 0; if (load[g] < load[best]) best = g;
        }
        memcpy(a, b, sizeof a); oa = ob; t0 = t1; if (!g_optOn) { votes = 0; continue; }
        if (load[g_cgCur] - load[best] <= 1.0) { votes = 0; continue; }
        if (best != voted) { voted = best; votes = 0; }
        if (++votes < 2) continue;
        votes = 0; int from = g_cgCur;
        if (!CgUse(best)) return 0;
        Log("cores: moved from group %d to %d (other programs keep %.1f and %.1f cores busy there)", from, best, load[from], load[best]);
    }
}
static void CoresSwitch()         // the choice given back to Windows, or taken again (Switch.inc)
{
    if (g_cgCur < 0) return;
    if (g_optOn) CgUse(g_cgCur); else g_cgSet(GetCurrentProcess(), 0, 0);
}
static void CoresInstall()
{
    HMODULE k = GetModuleHandleA("kernel32.dll"), nt = GetModuleHandleA("ntdll.dll");
    CgInfoFn info = (CgInfoFn)GetProcAddress(k, "GetSystemCpuSetInformation");
    g_cgSet = (CgSetFn)GetProcAddress(k, "SetProcessDefaultCpuSets"); g_cgNt = (CgNtFn)GetProcAddress(nt, "NtQuerySystemInformation");
    if (!info || !g_cgSet || !g_cgNt) { Log("cores: this Windows has no CPU sets, left as is"); return; }
    static BYTE buf[64 * 64]; ULONG len = 0;
    if (!info(buf, sizeof buf, &len, GetCurrentProcess(), 0)) { Log("cores: processor layout not read, left as is"); return; }
    CgGroup all[32]; memset(all, 0, sizeof all); BYTE key[32]; int n = 0, cpus = 0; DWORD coreSeen[32] = { 0 };
    for (ULONG o = 0; o + 24 <= len; )   // SYSTEM_CPU_SET_INFORMATION
    {
        BYTE* e = buf + o; DWORD size = *(DWORD*)e; if (size < 24) break;
        o += size; if (*(DWORD*)(e + 4) != 0) continue;
        if (*(WORD*)(e + 12) || e[14] >= 32) { Log("cores: more than 32 logical processors, left as is"); return; }
        int g = 0; while (g < n && key[g] != e[16]) g++;
        if (g == n) key[n++] = e[16];
        CgGroup& q = all[g]; q.ids[q.n++] = *(DWORD*)(e + 8); q.mask |= 1u << e[14]; if (!e[14]) q.cpu0 = true;
        if (!(coreSeen[g] >> (e[15] & 31) & 1)) { coreSeen[g] |= 1u << (e[15] & 31); q.cores++; }
        cpus++;
    }
    if (n < 2) { Log("cores: one group of cores with a common cache (%d logical), nothing to choose", cpus); return; }
    static BYTE cb[16384]; DWORD cl = sizeof cb, top = 0;
    if (GetLogicalProcessorInformationEx(RelationCache, (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*)cb, &cl))
        for (DWORD o = 0; o < cl; )
        {
            SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX* x = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*)(cb + o); if (!x->Size) break; o += x->Size;
            if (x->Relationship == RelationCache && x->Cache.Level == 3)
                for (int g = 0; g < n; g++) if (all[g].mask & (DWORD)x->Cache.GroupMask.Mask) all[g].l3 = x->Cache.CacheSize;
        }
    for (int g = 0; g < n; g++) if (all[g].l3 > top) top = all[g].l3;
    int start = -1;
    for (int g = 0; g < n && g_cgN < 8; g++)
        if (top && all[g].l3 == top && all[g].cores >= 6) { if (start < 0 || g_cg[start].cpu0) start = g_cgN; g_cg[g_cgN++] = all[g]; }
    if (!g_cgN) { Log("cores: %d groups, none with 6 cores and the largest cache, left as is", n); return; }
    if (!CgUse(start)) return;   // not the group of processor 0: Windows and most programs start there
    Log("cores: %d groups with an L3 of their own, %d fit; the game starts on group %d (mask %08X, %d cores, L3 %u MB)", n, g_cgN, start, g_cg[start].mask, g_cg[start].cores, top >> 20);
    HMODULE self; if (g_cgN > 1 && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)CgThread, &self))   // the thread must not outlive the DLL
    { HANDLE t = CreateThread(0, 65536, CgThread, 0, STACK_SIZE_PARAM_IS_A_RESERVATION, 0); if (t) CloseHandle(t); }
}
