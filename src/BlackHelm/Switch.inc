// optkey (default F3, needs debugkey=1): all speed-ups that act while the game runs off and on at once, to see what they give in the same place.
// The movement and camera options (plrinertia, plrgravity, plrjump, camfx) go off and on with them, as far as BlackHelm.ini switches them on.
// Off = the hooks hand every call to the engine's own code. Not touched: bug fixes (plrpush, jumpfix, seamfix) and what
// was done while the level loaded (textures, effects, memory, buildmips...): that cannot be taken back without a restart.
// optauto=N (test): switches by itself every N seconds. The log gets the average FPS of each stretch, without its first second.
static int g_optKey = VK_F3, g_optAuto = 0; static int g_optFrames = 0; static DWORD g_optT0 = 0, g_optAt = 0;
static void OptSwitch()
{
    DWORD now = GetTickCount(); char was[64] = "";
    if (g_optT0 && now - g_optT0 >= 1000) _snprintf(was, sizeof was, " (until now %.1f FPS over %.0f s)", g_optFrames * 1000.0 / (now - g_optT0), (now - g_optT0) / 1000.0);
    g_optOn = !g_optOn; g_optAt = now; g_optT0 = 0;
    g_ecTick = now - 2000;          // effcache: the values written while it was off are not known, start empty
    g_peekEmptyAt = 0;
    if (g_fineTimer) { if (g_optOn) timeBeginPeriod(1); else timeEndPeriod(1); }
    CoresSwitch();
    Log("optimizations, movement and camera %s%s", g_optOn ? "ON" : "OFF", was);
}
static bool OptKeyDown(int vk)
{
    if (!g_debugKey || !vk || !(GetAsyncKeyState(vk) & 0x8000)) return false;
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid); return pid == GetCurrentProcessId();
}
static void OptPoll()               // once per frame, between two frames
{
    if (!g_debugKey && g_optAuto <= 0) return;
    DWORD now = GetTickCount(); if (!g_optAt) g_optAt = now;
    if (!g_optT0) { if (now - g_optAt >= 1000) { g_optT0 = now; g_optFrames = 0; } } else g_optFrames++;
    static bool down = false; bool key = OptKeyDown(g_optKey);
    if ((key && !down) || (g_optAuto > 0 && now - g_optAt >= (DWORD)g_optAuto * 1000)) OptSwitch();
    down = key;
}
