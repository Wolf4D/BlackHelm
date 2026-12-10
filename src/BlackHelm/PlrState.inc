// FPI actions `saveplrstate` / `loadplrstate` (engine patch tools/patch_plrstate.py) -> BH_PlrState.
// Carries the player's state between levels when every level is a fresh start of the exe (notes/02):
// health, lives, armour, the weapons in slots 1..10 (by gun name), the ammo and clip arrays, and the names of
// collected entities (keys, inventory). File: plrstate.ini next to the exe, plain `key=value` text.
//
// The cave passes a table with the addresses of the engine globals used here (DBPro globals are not contiguous).
// DBPro arrays: the variable holds a table of element pointers, [table-0x10] = element count.
// Weapons are given the way the `giveplrweapon` action does it (0x2287e0): gun name -> var_131c, call 0x363d42
// (finds the gun, loads it if the level does not have it; id -> var_1435), then for a free slot: var_4ad6 = id,
// var_2a23 = slot, call 0x27fb86. The DLL calls those engine subroutines at codebase + offset.
// Keys and inventory are entities with the collected flag (entityelement +0x57c), matched by name (+0x110), the
// way `plrhaskey` checks them (0x413334). On load, entities of the new level with a carried name are marked
// collected, so a key carries over only if the next level has an entity of the same name.

enum { PS_ACT_SAVE = 1901, PS_ACT_LOAD = 1902, PS_ACT_PRELOAD = 1903, PS_L_FINDGUN = 0x363d42, PS_L_GIVE = 0x27fb86 };
// indexes into the variable address table the cave passes (same order as PS_VARS in tools/patch_plrstate.py)
enum {
    PS_PLAYER,      // var_595  player(1): +0x3C health, +0x40 lives
    PS_ARMOUR,      // var_904
    PS_WSLOT,       // var_759  weaponslot(1..10): +4 got (gun id)
    PS_AMMO,        // var_749  weaponammo(), int
    PS_CLIP,        // var_751  weaponclipammo(), int
    PS_GUN,         // var_489  gun(id): +0x10 needed on this level (loaded at level load), +0x24 name$
    PS_GUNNAME,     // var_131c string: gun to find
    PS_GUNID,       // var_1435 found gun id
    PS_GIVEID,      // var_4ad6 gun id to give
    PS_SLOT,        // var_2a23 slot to give into
    PS_ENTEL,       // var_411  entityelement(): +0x110 name$, +0x57c collected
    PS_ENTCOUNT,    // var_11d4
    PS_NVARS
};

static DWORD** g_psVar = 0; static DWORD g_psBase = 0;
static DWORD& PsVar(int n) { return *g_psVar[n]; }
static int PsCount(int var) { BYTE* t = (BYTE*)PsVar(var); return t ? *(int*)(t - 0x10) : 0; }
static BYTE* PsElem(int var, int i) { BYTE* t = (BYTE*)PsVar(var); if (!t || i < 0 || i >= *(int*)(t - 0x10)) return 0; return ((BYTE**)t)[i]; }

static void PsCallEngine(DWORD off)
{
    DWORD target = g_psBase + off;
    __asm { pushad
            call dword ptr [target]
            popad }
}

static void PsSetString(int var, const char* s)
{
    typedef DWORD (*EqFn)(DWORD, DWORD);
    static EqFn eq = (EqFn)GetProcAddress(GetModuleHandleA("dbprocore.dll"), "?EquateSS@@YAKKK@Z");
    if (eq) PsVar(var) = eq(PsVar(var), (DWORD)s);
}

static void PsPath(char* p) { _snprintf(p, MAX_PATH, "%splrstate.ini", g_dir); }

static void PsSave()
{
    char path[MAX_PATH]; PsPath(path);
    FILE* f = fopen(path, "w"); if (!f) { Log("plrstate: cannot write %s", path); return; }
    BYTE* pl = PsElem(PS_PLAYER, 1);
    int health = pl ? *(int*)(pl + 0x3c) : 0, lives = pl ? *(int*)(pl + 0x40) : 0, armour = (int)PsVar(PS_ARMOUR);
    fprintf(f, "health=%d\nlives=%d\narmour=%d\n", health, lives, armour);
    int guns = 0;
    for (int s = 1; s <= 10; s++)
    {
        BYTE* ws = PsElem(PS_WSLOT, s); int id = ws ? *(int*)(ws + 4) : 0;
        BYTE* g = id > 0 ? PsElem(PS_GUN, id) : 0; const char* name = g ? *(const char**)(g + 0x24) : 0;
        if (name && *name) { fprintf(f, "slot%d=%s\n", s, name); guns++; }
    }
    for (int k = 0; k < 2; k++)
    {
        int var = k ? PS_CLIP : PS_AMMO, n = PsCount(var);
        fprintf(f, "%s=", k ? "clip" : "ammo");
        for (int i = 0; i < n; i++) { BYTE* e = PsElem(var, i); fprintf(f, "%s%d", i ? "," : "", e ? *(int*)e : 0); }
        fprintf(f, "\n");
    }
    int keys = 0, ne = (int)PsVar(PS_ENTCOUNT);
    fprintf(f, "collected=");
    for (int e = 1; e <= ne; e++)
    {
        BYTE* el = PsElem(PS_ENTEL, e); if (!el || !*(int*)(el + 0x57c)) continue;
        const char* name = *(const char**)(el + 0x110); if (!name || !*name) continue;
        fprintf(f, "%s%s", keys++ ? "|" : "", name);
    }
    fprintf(f, "\n");
    fclose(f);
    Log("plrstate: saved health %d lives %d armour %d, %d weapons, %d collected entities -> %s", health, lives, armour, guns, keys, path);
}

// Level load (hook before the engine's gun load loop, 0x298fa2): mark the carried guns as needed on this level so the
// engine loads them like guns placed on the map. A gun given at run time without this is loaded half way (a second
// copy of the HUD model stays visible).
static void PsPreload()
{
    char path[MAX_PATH]; PsPath(path);
    FILE* f = fopen(path, "r"); if (!f) return;
    char line[512]; int marked = 0, n = PsCount(PS_GUN);
    while (fgets(line, sizeof line, f))
    {
        int s; char* nl = strpbrk(line, "\r\n"); if (nl) *nl = 0;
        char* eq = strchr(line, '='); if (!eq || sscanf(line, "slot%d=", &s) != 1) continue;
        const char* want = eq + 1; bool found = false;
        for (int id = 1; id < n; id++)
        {
            BYTE* g = PsElem(PS_GUN, id); const char* name = g ? *(const char**)(g + 0x24) : 0;
            if (!name || _stricmp(name, want)) continue;
            found = true;
            if (*(int*)(g + 0x10) != 1) { *(int*)(g + 0x10) = 1; marked++; }
        }
        if (!found) Log("plrstate: preload: gun %s not in gamecore\\guns", want);
    }
    fclose(f);
    Log("plrstate: preload: marked %d carried guns to load with the level", marked);
}

static void PsLoad()
{
    char path[MAX_PATH]; PsPath(path);
    FILE* f = fopen(path, "r"); if (!f) { Log("plrstate: no %s, nothing loaded", path); return; }
    static char line[16384];
    int health = -1, lives = -1, armour = -1, given = 0, keys = 0;
    char slotName[11][128] = {};
    static char ammo[8192], clip[8192], coll[8192]; ammo[0] = clip[0] = coll[0] = 0;
    while (fgets(line, sizeof line, f))
    {
        char* nl = strpbrk(line, "\r\n"); if (nl) *nl = 0;
        char* eq = strchr(line, '='); if (!eq) continue; *eq = 0; const char* val = eq + 1;
        int s;
        if (!strcmp(line, "health")) health = atoi(val);
        else if (!strcmp(line, "lives")) lives = atoi(val);
        else if (!strcmp(line, "armour")) armour = atoi(val);
        else if (sscanf(line, "slot%d", &s) == 1 && s >= 1 && s <= 10) _snprintf(slotName[s], 127, "%s", val);
        else if (!strcmp(line, "ammo")) _snprintf(ammo, sizeof ammo - 1, "%s", val);
        else if (!strcmp(line, "clip")) _snprintf(clip, sizeof clip - 1, "%s", val);
        else if (!strcmp(line, "collected")) _snprintf(coll, sizeof coll - 1, "%s", val);
    }
    fclose(f);
    // weapons: into the saved slot when it is free, else the first free slot; skip a gun the player already has
    for (int s = 1; s <= 10; s++)
    {
        if (!slotName[s][0]) continue;
        bool have = false; int freeSlot = 0;
        for (int t = 1; t <= 10; t++)
        {
            BYTE* ws = PsElem(PS_WSLOT, t); int id = ws ? *(int*)(ws + 4) : 0;
            BYTE* g = id > 0 ? PsElem(PS_GUN, id) : 0; const char* name = g ? *(const char**)(g + 0x24) : 0;
            if (name && !_stricmp(name, slotName[s])) have = true;
            if (ws && id == 0 && (!freeSlot || t == s)) freeSlot = t;
        }
        if (have || !freeSlot) { Log("plrstate: %s %s", slotName[s], have ? "already carried" : "- no free slot"); continue; }
        PsSetString(PS_GUNNAME, slotName[s]);
        PsVar(PS_GUNID) = 0;
        PsCallEngine(PS_L_FINDGUN);
        int id = (int)PsVar(PS_GUNID);
        if (id <= 0) { Log("plrstate: gun %s not found", slotName[s]); continue; }
        BYTE* gd = PsElem(PS_GUN, id);
        if (!gd || *(int*)(gd + 0x10) != 1) { Log("plrstate: gun %s was not loaded with the level (exe without the preload patch?) - not given", slotName[s]); continue; }
        PsVar(PS_GIVEID) = id; PsVar(PS_SLOT) = freeSlot;
        PsCallEngine(PS_L_GIVE);
        given++;
        Log("plrstate: gave %s (gun %d) into slot %d", slotName[s], id, freeSlot);
    }
    // ammo after the weapons (giving sets the gun's default ammo)
    for (int k = 0; k < 2; k++)
    {
        int var = k ? PS_CLIP : PS_AMMO, n = PsCount(var), i = 0;
        for (char* p = k ? clip : ammo; *p && i < n; i++)
        {
            BYTE* e = PsElem(var, i); if (e) *(int*)e = atoi(p);
            p = strchr(p, ','); if (!p) break; p++;
        }
    }
    BYTE* pl = PsElem(PS_PLAYER, 1);
    if (pl && health > 0) *(int*)(pl + 0x3c) = health;
    if (pl && lives >= 0) *(int*)(pl + 0x40) = lives;
    if (armour >= 0) PsVar(PS_ARMOUR) = (DWORD)armour;
    // collected entities: mark the ones of this level with a carried name
    int ne = (int)PsVar(PS_ENTCOUNT);
    for (char* p = coll; *p; )
    {
        char* q = strchr(p, '|'); if (q) *q = 0;
        for (int e = 1; e <= ne; e++)
        {
            BYTE* el = PsElem(PS_ENTEL, e); if (!el) continue;
            const char* name = *(const char**)(el + 0x110);
            if (name && !_stricmp(name, p) && !*(int*)(el + 0x57c)) { *(int*)(el + 0x57c) = 1; keys++; }
        }
        if (!q) break; p = q + 1;
    }
    Log("plrstate: loaded health %d lives %d armour %d, gave %d weapons, marked %d entities collected", health, lives, armour, given, keys);
}

extern "C" __declspec(dllexport) void __cdecl BH_PlrState(DWORD id, DWORD base, DWORD table, DWORD count, DWORD)
{
    Log("plrstate: action %u (frame %ld)", id, g_frameTotal);
    if (count != PS_NVARS || !table) { Log("plrstate: variable table mismatch (%u, want %d) - engine patch and DLL differ", count, PS_NVARS); return; }
    g_psVar = (DWORD**)table; g_psBase = base;
    __try { if (id == PS_ACT_SAVE) PsSave(); else if (id == PS_ACT_LOAD) PsLoad(); else if (id == PS_ACT_PRELOAD) PsPreload(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("plrstate: exception %08X", GetExceptionCode()); }
}
