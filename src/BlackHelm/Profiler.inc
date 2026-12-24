// Sampling CPU profiler of the render (main) thread (profile=1). Included from BlackHelm.cpp after Overlay.inc.
// A background thread suspends the main thread every ~1 ms, reads EIP and walks the EBP chain, and counts:
//   leaf  = module+RVA of EIP (16-byte buckets)
//   owner = first frame in the game's own code (FPSC exe image, DBPro*.dll, or non-module code = compiled DBPro program)
// Every profilesec seconds the top entries go to BlackHelm.log ("profile:").

static bool g_profile = false;
static int g_profileSec = 3; static int g_profileMs = 1;
static const int kPB = 8192;
struct PBucket { DWORD key; DWORD mod; DWORD n; };
static PBucket g_pLeaf[kPB], g_pOwner[kPB];
// system calls / library code: which game-code frame they were reached from (leaf outside game code -> owner)
struct PPair { DWORD lkey, lmod, okey, omod, n; };
static PPair g_pPair[kPB];
// commands: which DBPro command the compiled game program (code outside any module) was inside, inclusive of
// everything that command called. key = target rva, mod = module index + 1; special mods below.
static PBucket g_pCmd[kPB];
// profilefocus=Module.dll:export - leaf/owner tables only for samples inside that one DBPro command
static char g_focusName[160]; static DWORD g_focusAddr; static DWORD g_pFocN;
static PBucket g_pFocLeaf[kPB], g_pFocOwner[kPB];
static const DWORD kCmdInProgram = 0xFFFE, kCmdLost = 0xFFFD, kCmdUnresolved = 0xFFFF;
// inside Sync (the frame's render): where EIP is, by leaf bucket
static DWORD g_syncAddr = 0;
static PBucket g_pSyncLeaf[kPB];
static DWORD g_pSyncN = 0, g_pSyncMod[257];
// inside Sync: the Basic3D call chain closest to Sync (outermost return address, and the one below it)
static PBucket g_pSyncPhase[kPB], g_pSyncPhase2[kPB];
static int g_b3dMod = -1;
static void PAddPair(DWORD lkey, DWORD lmod, DWORD okey, DWORD omod);
static DWORD g_pSamples = 0;
static CRITICAL_SECTION g_pcs;

struct PMod { BYTE* base; DWORD size; char name[40]; bool game; };
static PMod g_pMods[256]; static int g_pModN = 0;

static void PRefreshModules()
{
    HMODULE mods[256]; DWORD need = 0;
    typedef BOOL(WINAPI* EnumFn)(HANDLE, HMODULE*, DWORD, LPDWORD);
    static EnumFn en = 0;
    if (!en) { HMODULE k = GetModuleHandleA("kernel32.dll"); en = (EnumFn)GetProcAddress(k, "K32EnumProcessModules"); }
    if (!en || !en(GetCurrentProcess(), mods, sizeof(mods), &need)) return;
    int n = need / sizeof(HMODULE); if (n > 256) n = 256;
    for (int i = 0; i < n; i++)
    {
        PMod& m = g_pMods[i];
        m.base = (BYTE*)mods[i];
        IMAGE_DOS_HEADER* dh = (IMAGE_DOS_HEADER*)m.base;
        IMAGE_NT_HEADERS* nh = (IMAGE_NT_HEADERS*)(m.base + dh->e_lfanew);
        m.size = nh->OptionalHeader.SizeOfImage;
        char full[MAX_PATH]; GetModuleFileNameA(mods[i], full, MAX_PATH);
        const char* b = strrchr(full, '\\'); b = b ? b + 1 : full;
        _snprintf(m.name, sizeof(m.name), "%s", b);
        m.game = i == 0 || _strnicmp(b, "DBPro", 5) == 0;
    }
    g_pModN = n;
}

static int PModOf(DWORD a)
{
    for (int i = 0; i < g_pModN; i++)
        if (a >= (DWORD)g_pMods[i].base && a < (DWORD)g_pMods[i].base + g_pMods[i].size) return i;
    return -1;
}

static void PAdd(PBucket* t, DWORD key, DWORD mod)
{
    DWORD h = (key ^ (mod * 0x9E3779B9u)) * 2654435761u;
    for (int i = 0; i < kPB; i++)
    {
        PBucket& b = t[(h + i) & (kPB - 1)];
        if (b.n && b.key == key && b.mod == mod) { b.n++; return; }
        if (!b.n) { b.key = key; b.mod = mod; b.n = 1; return; }
    }
}

// While the main thread is suspended this thread must not take any lock the main thread may hold (loader, heap,
// CRT, our Log): no exceptions (the VEH logger would run), no allocation, no module APIs - only syscalls.
static volatile DWORD g_profTid = 0;
static bool PReadable(DWORD a, DWORD n)
{
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery((void*)a, &mi, sizeof(mi))) return false;
    if (mi.State != MEM_COMMIT || (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !mi.Protect) return false;
    return a + n <= (DWORD)mi.BaseAddress + mi.RegionSize;
}
static bool PIsExec(DWORD a)
{
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery((void*)a, &mi, sizeof(mi))) return false;
    return mi.State == MEM_COMMIT && (mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

// region cache for PIsExec: the sampler checks thousands of stack values per sample while the game thread is
// suspended; one VirtualQuery per value made sampling halve the game's frame rate.
struct PRegion { DWORD lo, hi; bool exec; };
static PRegion g_pReg[128]; static int g_pRegN = 0, g_pRegNext = 0;
static bool PIsExecFast(DWORD a)
{
    for (int i = 0; i < g_pRegN; i++) if (a >= g_pReg[i].lo && a < g_pReg[i].hi) return g_pReg[i].exec;
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery((void*)a, &mi, sizeof(mi))) return false;
    bool ex = mi.State == MEM_COMMIT && (mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
    PRegion& g = g_pReg[g_pRegNext]; g_pRegNext = (g_pRegNext + 1) % 128; if (g_pRegN < 128) g_pRegN++;
    g.lo = (DWORD)mi.BaseAddress; g.hi = (DWORD)mi.BaseAddress + (DWORD)mi.RegionSize; g.exec = ex;
    return ex;
}

// hitch=N (with profile=1): every frame longer than N ms is logged with what the samples taken in it were busy with.
struct HitchS { LONGLONG t; DWORD key, mod, lkey, lmod, okey, omod; };
static HitchS g_hs[4096]; static DWORD g_hsN = 0;
static DWORD PCallTarget(DWORD ret);
static void PSample(HANDLE th)
{
    if (SuspendThread(th) == (DWORD)-1) return;
    CONTEXT c; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (GetThreadContext(th, &c))
    {
        DWORD stackHi = c.Esp;   // committed stack above ESP: one query instead of one per frame
        { MEMORY_BASIC_INFORMATION smi; if (VirtualQuery((void*)c.Esp, &smi, sizeof(smi)) && smi.State == MEM_COMMIT) stackHi = (DWORD)smi.BaseAddress + (DWORD)smi.RegionSize; }
        EnterCriticalSection(&g_pcs);
        int m = PModOf(c.Eip);
        PAdd(g_pLeaf, m >= 0 ? (c.Eip - (DWORD)g_pMods[m].base) & ~0xF : c.Eip & ~0xF, (DWORD)(m + 1));
        // owner: first address in game code (EIP itself, or a return address up the EBP chain)
        DWORD owner = 0; int om = -2;
        if (m >= 0 && g_pMods[m].game) { owner = c.Eip; om = m; }
        else if (m < 0) { owner = c.Eip; om = -1; }
        DWORD bp = c.Ebp;
        for (int d = 0; d < 24 && om == -2 && bp; d++)
        {
            if (bp < c.Esp || bp - c.Esp > 0x200000 || (bp & 3) || bp + 8 > stackHi) break;
            DWORD next = ((DWORD*)bp)[0], ret = ((DWORD*)bp)[1];
            int rm = PModOf(ret);
            if (rm >= 0 && g_pMods[rm].game) { owner = ret; om = rm; break; }
            if (rm < 0 && ret > 0x10000 && PIsExecFast(ret)) { owner = ret; om = -1; break; }
            if (next <= bp) break;
            bp = next;
        }
        if (om != -2) PAdd(g_pOwner, om >= 0 ? (owner - (DWORD)g_pMods[om].base) & ~0xF : owner & ~0xF, (DWORD)(om + 1));
        DWORD fLeafKey = m >= 0 ? (c.Eip - (DWORD)g_pMods[m].base) & ~0xF : c.Eip & ~0xF, fOwnKey = (om >= 0 ? (owner - (DWORD)g_pMods[om].base) & ~0xF : owner & ~0xF); int fOm = om;
        if (m >= 0 && !g_pMods[m].game && om != -2)
            PAddPair((c.Eip - (DWORD)g_pMods[m].base) & ~0xF, (DWORD)(m + 1),
                     om >= 0 ? (owner - (DWORD)g_pMods[om].base) & ~0xF : owner & ~0xF, (DWORD)(om + 1));
        // command attribution: walk up to the first return address into the program (non-module executable code)
        {
            DWORD key = 0, mod = kCmdLost;
            if (m < 0) { mod = kCmdInProgram; }
            else
            {
                DWORD bp2 = c.Ebp;
                for (int d = 0; d < 64 && bp2; d++)
                {
                    if (bp2 < c.Esp || bp2 - c.Esp > 0x200000 || (bp2 & 3) || bp2 + 8 > stackHi) break;
                    DWORD next = ((DWORD*)bp2)[0], ret = ((DWORD*)bp2)[1];
                    if (ret > 0x10000 && PModOf(ret) < 0 && PIsExecFast(ret))
                    {
                        DWORD target = PCallTarget(ret);
                        int tm = target ? PModOf(target) : -1;
                        if (tm >= 0) { key = target - (DWORD)g_pMods[tm].base; mod = (DWORD)(tm + 1); }
                        else { key = ret; mod = kCmdUnresolved; }
                        break;
                    }
                    if (next <= bp2) break;
                    bp2 = next;
                }
            }
            if (mod == kCmdLost)
            {
                // frameless code on top (driver, d3dx, ODE): scan the stack for the first return address into the program
                DWORD sp = c.Esp, spEnd = sp;
                MEMORY_BASIC_INFORMATION smi;
                if (VirtualQuery((void*)sp, &smi, sizeof(smi)) && smi.State == MEM_COMMIT) spEnd = (DWORD)smi.BaseAddress + (DWORD)smi.RegionSize;
                if (spEnd - sp > 4096 * 4) spEnd = sp + 4096 * 4;
                for (; sp + 4 <= spEnd; sp += 4)
                {
                    DWORD ret = *(DWORD*)sp;
                    if (ret <= 0x10000 || PModOf(ret) >= 0 || !PIsExecFast(ret) || !PIsExecFast(ret - 7)) continue;
                    BYTE* b = (BYTE*)(ret - 6);
                    bool isCall = b[1] == 0xE8 || (b[0] == 0xFF && (b[1] & 0x38) == 0x10) || (b[4] == 0xFF && (b[5] & 0xF8) == 0xD0);
                    if (!isCall) continue;
                    DWORD target = PCallTarget(ret);
                    int tm = target ? PModOf(target) : -1;
                    if (tm >= 0) { key = target - (DWORD)g_pMods[tm].base; mod = (DWORD)(tm + 1); }
                    else { key = ret; mod = kCmdUnresolved | 0x10000; }   // found by scan
                    break;
                }
            }
            PAdd(g_pCmd, key, mod);
            if (g_hitchMs > 0)
            {
                LARGE_INTEGER ht; QueryPerformanceCounter(&ht); HitchS& hs = g_hs[g_hsN++ & 4095];
                hs.t = ht.QuadPart; hs.key = key; hs.mod = mod; hs.lkey = fLeafKey; hs.lmod = (DWORD)(m + 1); hs.okey = fOwnKey; hs.omod = (DWORD)(fOm + 1);
            }
            if (g_focusAddr && mod && mod < 0xFFFD && (DWORD)g_pMods[mod - 1].base + key == g_focusAddr)
            { g_pFocN++; PAdd(g_pFocLeaf, fLeafKey, (DWORD)(m + 1)); if (fOm != -2) PAdd(g_pFocOwner, fOwnKey, (DWORD)(fOm + 1)); }
            if (g_syncAddr && mod < 0xFFFD && mod && (DWORD)g_pMods[mod - 1].base + key == g_syncAddr)
            {
                g_pSyncN++;
                g_pSyncMod[(DWORD)(m + 1) < 257 ? m + 1 : 0]++;
                PAdd(g_pSyncLeaf, m >= 0 ? (c.Eip - (DWORD)g_pMods[m].base) & ~0xF : c.Eip & ~0xF, (DWORD)(m + 1));
                if (g_b3dMod < 0) for (int q = 0; q < g_pModN; q++) if (!_stricmp(g_pMods[q].name, "DBProBasic3DDebug.dll")) g_b3dMod = q;
                if (g_b3dMod >= 0)
                {
                    DWORD b3 = (DWORD)g_pMods[g_b3dMod].base, chain[64]; int cn = 0;
                    if (m == g_b3dMod) chain[cn++] = c.Eip;
                    DWORD bp2 = c.Ebp;
                    for (int d = 0; d < 64 && bp2 && cn < 64; d++)
                    {
                        if (bp2 < c.Esp || bp2 - c.Esp > 0x200000 || (bp2 & 3) || bp2 + 8 > stackHi) break;
                        DWORD next = ((DWORD*)bp2)[0], ret = ((DWORD*)bp2)[1];
                        if (PModOf(ret) == g_b3dMod) chain[cn++] = ret;
                        if (ret == 0 || next <= bp2) break;
                        bp2 = next;
                    }
                    if (cn >= 1) PAdd(g_pSyncPhase, chain[cn - 1] - b3, cn >= 2 ? chain[cn - 2] - b3 + 1 : 0);
                    if (cn >= 3) PAdd(g_pSyncPhase2, chain[cn - 2] - b3, chain[cn - 3] - b3 + 1);
                }
            }
        }
        g_pSamples++;
        LeaveCriticalSection(&g_pcs);
    }
    ResumeThread(th);
}

static void PAddPair(DWORD lkey, DWORD lmod, DWORD okey, DWORD omod)
{
    DWORD h = ((lkey * 31 + okey) ^ (lmod * 0x9E3779B9u) ^ (omod << 20)) * 2654435761u;
    for (int i = 0; i < kPB; i++)
    {
        PPair& b = g_pPair[(h + i) & (kPB - 1)];
        if (b.n && b.lkey == lkey && b.lmod == lmod && b.okey == okey && b.omod == omod) { b.n++; return; }
        if (!b.n) { b.lkey = lkey; b.lmod = lmod; b.okey = okey; b.omod = omod; b.n = 1; return; }
    }
}
static int PPairCmp(const void* a, const void* b) { return (int)((const PPair*)b)->n - (int)((const PPair*)a)->n; }

// name of the nearest export at or below rva in a module (for system DLLs); "" if none
static void PExportName(int mi, DWORD rva, char* out, int cap)
{
    out[0] = 0;
    if (mi < 0 || mi >= g_pModN) return;
    BYTE* base = g_pMods[mi].base;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dd.VirtualAddress) return;
    IMAGE_EXPORT_DIRECTORY* ed = (IMAGE_EXPORT_DIRECTORY*)(base + dd.VirtualAddress);
    DWORD* fn = (DWORD*)(base + ed->AddressOfFunctions); DWORD* nm = (DWORD*)(base + ed->AddressOfNames);
    WORD* ord = (WORD*)(base + ed->AddressOfNameOrdinals);
    DWORD best = 0; const char* bn = 0;
    for (DWORD i = 0; i < ed->NumberOfNames; i++)
    {
        DWORD a = fn[ord[i]];
        if (a <= rva && a >= best) { best = a; bn = (const char*)(base + nm[i]); }
    }
    if (bn) _snprintf(out, cap, " (%s+0x%X)", bn, rva - best);
}

// target of the call that returns to ret: "call [imm32]", "call rel32", or the DBPro compiler's "mov reg, imm32; call reg"
static DWORD PCallTarget(DWORD ret)
{
    if (!PReadable(ret - 7, 7)) return 0;
    BYTE* b = (BYTE*)(ret - 7);
    if ((b[0] & 0xF8) == 0xB8 && b[5] == 0xFF && b[6] == (BYTE)(0xD0 | (b[0] & 7))) return *(DWORD*)(b + 1);
    if (b[1] == 0xFF && b[2] == 0x15 && PReadable(*(DWORD*)(b + 3), 4)) return **(DWORD**)(b + 3);
    if (b[2] == 0xE8) return ret + *(int*)(b + 3);
    return 0;
}

static int PCmp(const void* a, const void* b) { return (int)((const PBucket*)b)->n - (int)((const PBucket*)a)->n; }

static int HitchName(char* o, int cap, DWORD key, DWORD mod)
{
    if (mod == kCmdInProgram) return _snprintf(o, cap, "program"); if (mod == kCmdLost) return _snprintf(o, cap, "lost");
    int i = (int)mod - 1; if (i < 0 || i >= g_pModN) return _snprintf(o, cap, "?%08X", key);
    char ex[96]; PExportName(i, key, ex, sizeof ex); return _snprintf(o, cap, "%s+%X%s", g_pMods[i].name, key, ex);
}
// The main thread only leaves a request: it must not hold g_pcs, the sampler suspends it at any moment.
static volatile LONG g_hrN = 0; static struct { LONGLONG from, to; double ms; } g_hr[16];
static void HitchCheck(LONGLONG from, LONGLONG to, double ms)
{
    if (!g_profile || ms < g_hitchMs || ms > 400) return;
    int i = g_hrN & 15; g_hr[i].from = from; g_hr[i].to = to; g_hr[i].ms = ms; InterlockedIncrement(&g_hrN);
}
static void HitchReport(LONGLONG from, LONGLONG to, double ms)      // in the sampler thread
{
    static char line[3][1400]; int n = 0;
    for (int kind = 0; kind < 3; kind++)
    {
        struct { DWORD k, m; int n; } b[200]; int bn = 0; n = 0;
        for (DWORD i = g_hsN > 4096 ? g_hsN - 4096 : 0; i < g_hsN; i++)
        {
            HitchS& x = g_hs[i & 4095]; if (x.t < from || x.t > to) continue; n++;
            DWORD k = kind == 0 ? x.key : kind == 1 ? x.lkey : x.okey, m = kind == 0 ? x.mod : kind == 1 ? x.lmod : x.omod; int j = 0;
            while (j < bn && (b[j].k != k || b[j].m != m)) j++;
            if (j == bn) { if (bn == 200) continue; b[bn].k = k; b[bn].m = m; b[bn++].n = 0; } b[j].n++;
        }
        int p = 0; line[kind][0] = 0;
        for (int t = 0; t < 7 && t < bn; t++)
        {
            int best = 0; for (int j = 1; j < bn; j++) if (b[j].n > b[best].n) best = j;
            if (!b[best].n || p > 1150) break;
            p += _snprintf(line[kind] + p, 1399 - p, " %d ", b[best].n); int q = HitchName(line[kind] + p, 1399 - p, b[best].k, b[best].m); if (q < 0) break; p += q; b[best].n = 0;
        }
        line[kind][1399] = 0;
    }
    Log("hitch: frame %.1f ms, %d samples | commands:%s", ms, n, line[0]); Log("hitch:    leaf:%s", line[1]); Log("hitch:    game code:%s", line[2]);
}

static void PReport()
{
    static PBucket tmp[kPB];
    EnterCriticalSection(&g_pcs);
    DWORD total = g_pSamples;
    const char* title[2] = { "leaf (where EIP is)", "owner (first game-code frame)" };
    PBucket* tabs[2] = { g_pLeaf, g_pOwner };
    Log("profile: %u samples of the render thread", total);
    for (int t = 0; t < 2 && total; t++)
    {
        memcpy(tmp, tabs[t], sizeof(tmp));
        qsort(tmp, kPB, sizeof(PBucket), PCmp);
        // per-module totals first
        DWORD modTot[257] = { 0 };
        for (int i = 0; i < kPB && tmp[i].n; i++) modTot[tmp[i].mod < 257 ? tmp[i].mod : 0] += tmp[i].n;
        char line[512]; int k = _snprintf(line, sizeof(line), "  %s by module:", title[t]);
        for (int pass = 0; pass < 6; pass++)
        {
            int best = -1; DWORD bn = 0;
            for (int i = 0; i < 257; i++) if (modTot[i] > bn) { bn = modTot[i]; best = i; }
            if (best < 0) break;
            k += _snprintf(line + k, sizeof(line) - k, " %s %.0f%%", best == 0 ? "(no module)" : g_pMods[best - 1].name, 100.0 * bn / total);
            modTot[best] = 0;
        }
        Log("%s", line);
        for (int i = 0; i < 14 && tmp[i].n; i++)
        {
            char ex[96] = "";
            if (tmp[i].mod && !g_pMods[tmp[i].mod - 1].game) PExportName(tmp[i].mod - 1, tmp[i].key, ex, sizeof(ex));
            Log("    %5.1f%%  %s+0x%X%s", 100.0 * tmp[i].n / total, tmp[i].mod ? g_pMods[tmp[i].mod - 1].name : "(no module)", tmp[i].key, ex);
        }
    }
    if (total)
    {
        memcpy(tmp, g_pCmd, sizeof(tmp));
        qsort(tmp, kPB, sizeof(PBucket), PCmp);
        Log("  game program -> DBPro command it is inside (inclusive):");
        for (int i = 0; i < 22 && tmp[i].n; i++)
        {
            char nm[160];
            if (tmp[i].mod == kCmdInProgram) _snprintf(nm, sizeof nm, "(the program's own code)");
            else if (tmp[i].mod == kCmdLost) _snprintf(nm, sizeof nm, "(stack walk lost - frameless code)");
            else if ((tmp[i].mod & 0xFFFF) == kCmdUnresolved)
            {
                BYTE* b = (BYTE*)(tmp[i].key - 12);
                char hx[40] = "?";
                if (PReadable((DWORD)b, 12)) { int q = 0; for (int j = 0; j < 12; j++) q += _snprintf(hx + q, sizeof hx - q, "%02X", b[j]); }
                _snprintf(nm, sizeof nm, "call returning to program %08X%s, bytes before: %s", tmp[i].key, tmp[i].mod & 0x10000 ? " (stack scan)" : "", hx);
            }
            else
            {
                char ex[120]; PExportName(tmp[i].mod - 1, tmp[i].key, ex, sizeof ex);
                _snprintf(nm, sizeof nm, "%s+0x%X%s", g_pMods[tmp[i].mod - 1].name, tmp[i].key, ex);
            }
            Log("    %5.1f%%  %s", 100.0 * tmp[i].n / total, nm);
        }
    }
    if (g_pSyncN)
    {
        char line[600]; int k = _snprintf(line, sizeof line, "  inside Sync (%.1f%% of samples) by module:", 100.0 * g_pSyncN / total);
        for (int pass = 0; pass < 8; pass++)
        {
            int best = -1; DWORD bn = 0;
            for (int i = 0; i < 257; i++) if (g_pSyncMod[i] > bn) { bn = g_pSyncMod[i]; best = i; }
            if (best < 0) break;
            k += _snprintf(line + k, sizeof line - k, " %s %.0f%%", best == 0 ? "(no module)" : g_pMods[best - 1].name, 100.0 * bn / g_pSyncN);
            g_pSyncMod[best] = 0;
        }
        Log("%s", line);
        memcpy(tmp, g_pSyncLeaf, sizeof(tmp));
        qsort(tmp, kPB, sizeof(PBucket), PCmp);
        for (int i = 0; i < 16 && tmp[i].n; i++)
        {
            char ex[96] = "";
            if (tmp[i].mod) PExportName(tmp[i].mod - 1, tmp[i].key, ex, sizeof(ex));
            Log("    %5.1f%%  %s+0x%X%s", 100.0 * tmp[i].n / g_pSyncN, tmp[i].mod ? g_pMods[tmp[i].mod - 1].name : "(no module)", tmp[i].key, ex);
        }
    }
    for (int ph = 0; ph < 2 && g_pSyncN; ph++)
    {
        memcpy(tmp, ph ? g_pSyncPhase2 : g_pSyncPhase, sizeof(tmp));
        qsort(tmp, kPB, sizeof(PBucket), PCmp);
        Log(ph ? "  inside Sync, Basic3D chain levels 2/3 (return rva <- deeper return rva):" : "  inside Sync, Basic3D outermost call (return rva <- next deeper return rva):");
        for (int i = 0; i < 24 && tmp[i].n; i++)
            Log("    %5.1f%%  +0x%X <- %s%X", 100.0 * tmp[i].n / g_pSyncN, tmp[i].key, tmp[i].mod ? "+0x" : "(none)", tmp[i].mod ? tmp[i].mod - 1 : 0);
    }
    if (total)
    {
        static PPair pt[kPB];
        memcpy(pt, g_pPair, sizeof(pt));
        qsort(pt, kPB, sizeof(PPair), PPairCmp);
        Log("  library/system code <- game code that reached it:");
        for (int i = 0; i < 16 && pt[i].n; i++)
        {
            char ex[96]; PExportName(pt[i].lmod - 1, pt[i].lkey, ex, sizeof(ex));
            Log("    %5.1f%%  %s+0x%X%s  <-  %s+0x%X", 100.0 * pt[i].n / total, g_pMods[pt[i].lmod - 1].name, pt[i].lkey, ex,
                pt[i].omod ? g_pMods[pt[i].omod - 1].name : "(no module)", pt[i].okey);
        }
    }
    if (g_pFocN)
    {
        Log("  focus %s: %.1f%% of samples", g_focusName, 100.0 * g_pFocN / total);
        for (int t2 = 0; t2 < 2; t2++)
        {
            memcpy(tmp, t2 ? g_pFocOwner : g_pFocLeaf, sizeof(tmp));
            qsort(tmp, kPB, sizeof(PBucket), PCmp);
            Log(t2 ? "   owner (first game-code frame):" : "   leaf:");
            for (int i = 0; i < 18 && tmp[i].n; i++)
            {
                char ex[96] = "";
                if (tmp[i].mod) PExportName(tmp[i].mod - 1, tmp[i].key, ex, sizeof(ex));
                Log("    %5.1f%%  %s+0x%X%s", 100.0 * tmp[i].n / g_pFocN, tmp[i].mod ? g_pMods[tmp[i].mod - 1].name : "(no module)", tmp[i].key, ex);
            }
        }
    }
    memset(g_pFocLeaf, 0, sizeof(g_pFocLeaf)); memset(g_pFocOwner, 0, sizeof(g_pFocOwner)); g_pFocN = 0;
    memset(g_pLeaf, 0, sizeof(g_pLeaf)); memset(g_pOwner, 0, sizeof(g_pOwner)); memset(g_pPair, 0, sizeof(g_pPair)); memset(g_pCmd, 0, sizeof(g_pCmd)); memset(g_pSyncLeaf, 0, sizeof(g_pSyncLeaf)); memset(g_pSyncMod, 0, sizeof(g_pSyncMod)); g_pSyncN = 0; memset(g_pSyncPhase, 0, sizeof(g_pSyncPhase)); memset(g_pSyncPhase2, 0, sizeof(g_pSyncPhase2)); g_pSamples = 0;
    LeaveCriticalSection(&g_pcs);
}

static DWORD WINAPI PThread(LPVOID)
{
    g_profTid = GetCurrentThreadId();
    timeBeginPeriod(1);
    HANDLE th = 0; DWORD tid = 0, last = GetTickCount(), lastMods = 0;
    for (;;)
    {
        Sleep(g_profileMs);
        if (!g_profile) continue;
        if (g_mainTid != tid)
        {
            if (th) CloseHandle(th);
            tid = g_mainTid;
            th = tid ? OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid) : 0;
        }
        if (!th) continue;
        DWORD now = GetTickCount();
        if (now - lastMods > 5000) { EnterCriticalSection(&g_pcs); PRefreshModules(); LeaveCriticalSection(&g_pcs); lastMods = now; }
        if (g_focusName[0] && !g_focusAddr && now - lastMods < 50)
        {
            char mn[160]; strcpy(mn, g_focusName); char* c2 = strchr(mn, ':');
            if (c2) { *c2 = 0; if (HMODULE hm = GetModuleHandleA(mn)) { g_focusAddr = (DWORD)GetProcAddress(hm, c2 + 1); if (g_focusAddr) Log("profile: focus on %s at %08X", g_focusName, g_focusAddr); } }
        }
        PSample(th);
        static LONG hrDone = 0; while (hrDone < g_hrN) { int i = hrDone++ & 15; HitchReport(g_hr[i].from, g_hr[i].to, g_hr[i].ms); }
        if (now - last >= (DWORD)g_profileSec * 1000) { last = now; PReport(); }
    }
}

static void PStart()
{
    if (!g_profile) return;
    InitializeCriticalSection(&g_pcs);
    if (HMODULE core = GetModuleHandleA("dbprocore.dll")) g_syncAddr = (DWORD)GetProcAddress(core, "?Sync@@YAXXZ");
    CreateThread(0, 0, PThread, 0, 0, 0);
    Log("profile: sampler started (every %d ms, report every %d s)", g_profileMs, g_profileSec);
}
