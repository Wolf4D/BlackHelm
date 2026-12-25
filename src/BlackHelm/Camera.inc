// camfx (default 0, a game design option; the start value, FPI camfx=1 / camfx=0 switches it in the game): camera motion computed from the player's real movement, as in Half-Life 1.
//   roll   the view leans to the side the player really moves to (camroll = degrees at camrollspeed units per second)
//   bob    the view rises and falls with the distance walked, not with time (cambob = units at camrollspeed)
//   land   a dip after a fall, by the speed of the landing (camland = scale)
// The offset is put on the camera right before Sync and taken off right after it, so the script (aiming, shots, sounds) never sees it.
// The held weapon is placed in the world by the script for the camera without the offset. It is drawn with that camera's view matrix
// (CfDrawBegin/End around DrawObject), so it stays where it was on the screen, moving only by camweapon * bob.
// The keys are read again when BlackHelm.ini changes, so they can be tuned while the game runs.
static bool g_cfLog = false;
static float g_cfRoll = 1, g_cfSpeed = 150, g_cfBob = 1, g_cfLand = 1, g_cfWeapon = 0.4f;
static bool g_cfReady = false; static char g_cfIni[MAX_PATH]; static BYTE* g_cfOde = 0;
static BYTE* (*g_cfData)(int) = 0; static int (*g_cfExist)(int) = 0; static DWORD (*g_cfPos[3])(int) = { 0, 0, 0 };
struct CfCam { int id; float pos[3], ang[3]; D3DMATRIX was, now, gun; };
static CfCam g_cfCam[8]; static float g_cfEye[3];
static D3DMATRIX g_cfKeep; static DWORD g_cfDone = 0, g_cfWrong = 0, g_cfGuns = 0;   // counters for camlog

static float CfNum(const char* key, float def) { char b[32]; GetPrivateProfileStringA("BlackHelm", key, "", b, sizeof b, g_cfIni); return *b ? (float)atof(b) : def; }
static void CfSettings(bool first)
{
    static FILETIME seen; static DWORD at = 0; WIN32_FILE_ATTRIBUTE_DATA a; DWORD now = GetTickCount();
    if (!first && now - at < 1000) return;
    at = now; if (!GetFileAttributesExA(g_cfIni, GetFileExInfoStandard, &a)) return;
    if (!first && !CompareFileTime(&a.ftLastWriteTime, &seen)) return;
    seen = a.ftLastWriteTime;
    g_cfRoll = CfNum("camroll", 1); g_cfSpeed = CfNum("camrollspeed", 150); g_cfBob = CfNum("cambob", 1); g_cfLand = CfNum("camland", 1); g_cfWeapon = CfNum("camweapon", 0.4f);
    if (!(g_cfSpeed > 1)) g_cfSpeed = 1;
    g_cfLog = CfNum("camlog", 0) != 0;
    static int was = 0; int on = CfNum("camfx", 0) != 0; if (!first && on != was) g_camFx = on; was = on;      // the script's camfx= stays until the line in the file changes
    Log("camera: roll %.2f at speed %.0f, bob %.2f, landing %.2f, weapon %.2f", g_cfRoll, g_cfSpeed, g_cfBob, g_cfLand, g_cfWeapon);
}
static bool CfReady() { return g_cfReady; }
static bool g_cfLogOn() { return g_cfLog; }
static BYTE* CfPlayer()                   // the player's body, 0 outside of a level
{
    BYTE* a = *(BYTE**)(g_cfOde + 0x7C42C), *e = *(BYTE**)(g_cfOde + 0x7C430);
    for (; a < e; a += 220) if (*(int*)(a + 0x10) == 0xFFFE) return *(BYTE**)(a + 4);
    return 0;
}
static float CfF(DWORD v) { float f; memcpy(&f, &v, 4); return f; }

// The engine's camera angle Z turns the view around the Z axis of the world (its order is X, Y, Z): a roll for a player looking along Z, a nod for one
// looking along X. (That is also why a script cannot roll the view with $CAZ.) So the view matrix itself is turned here, around the line of sight, and given
// to the camera as its own rotation matrix (+0x11C = 1: use the matrix at +0x120, the view matrix without the position). SetRotate switches back to angles.
static void CfTurn(BYTE* c, const D3DMATRIX& view, float roll, float nod)
{
    float a = roll * 0.0174532925f, b = nod * 0.0174532925f, sa = sinf(a), ca = cosf(a), sb = sinf(b), cb = cosf(b); D3DMATRIX m; memset(&m, 0, 64); m._44 = 1;
    for (int i = 0; i < 3; i++)
    {
        float x = view.m[i][0], y = view.m[i][1], z = view.m[i][2], y1 = y * cb - z * sb, z1 = y * sb + z * cb;
        m.m[i][0] = x * ca - y1 * sa; m.m[i][1] = x * sa + y1 * ca; m.m[i][2] = z1;
    }
    memcpy(c + 0x120, &m, 64); c[0x11C] = 1;
}
static void CfBefore()                    // right before Sync
{
    static LARGE_INTEGER last; static float at[3], v[3], roll = 0, amp = 0, way = 0, dip = 0, dipV = 0, fall = 0, top = 0; static bool have = false; static float on = 0;
    g_cmN = 0; CfSettings(false); if ((!g_camFx || !g_optOn) && on < 0.01f) { have = false; on = 0; return; }
    LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); float dt = (float)((double)(t.QuadPart - last.QuadPart) / f.QuadPart); last = t;
    BYTE* body = CfPlayer(); BYTE* cam = g_cfData(0);
    if (!body || !cam || cam[0x11C]) { have = false; return; }
    float p[3]; memcpy(p, body + 0x98, 12); for (int i = 0; i < 3; i++) g_cfEye[i] = CfF(g_cfPos[i](0));
    float dx = g_cfEye[0] - p[0], dz = g_cfEye[2] - p[2];
    if (!(dx * dx + dz * dz < 60 * 60)) { have = false; return; }              // a cut scene, not the player's eyes
    if (!have || !(dt < 0.25f)) { memcpy(at, p, 12); memset(v, 0, 12); roll = amp = dip = dipV = fall = 0; have = true; return; }
    if (dt < 0.0005f) dt = 0.0005f;
    float raw[3], d2 = 0; for (int i = 0; i < 3; i++) { raw[i] = (p[i] - at[i]) / dt; d2 += (p[i] - at[i]) * (p[i] - at[i]); at[i] = p[i]; }
    if (d2 > 60 * 60) { memset(raw, 0, 12); fall = 0; }                          // moved by the script (teleport)
    float k = 1 - expf(-dt / 0.05f); for (int i = 0; i < 3; i++) v[i] += (raw[i] - v[i]) * k;
    float yaw = *(float*)(cam + 0x164) * 0.0174532925f, speed = sqrtf(v[0] * v[0] + v[2] * v[2]), side = v[0] * cosf(yaw) - v[2] * sinf(yaw);
    if (speed > top) top = speed;
    on += ((g_camFx && g_optOn ? 1.0f : 0.0f) - on) * (1 - expf(-dt / 0.1f));                // switched on and off smoothly
    // roll: by the speed to the side, with a short delay
    float want = side / g_cfSpeed; want = (want > 1 ? 1 : want < -1 ? -1 : want) * g_cfRoll;
    roll += (want - roll) * (1 - expf(-dt / 0.07f));
    // bob: one wave for every 95 units of the way; fades out in the air and at a stop
    bool air = fabsf(v[1]) > 60; float a = air ? 0 : speed / g_cfSpeed; if (a > 1.3f) a = 1.3f;
    amp += (a - amp) * (1 - expf(-dt / 0.12f)); way += speed * dt; if (way > 190) way -= 190;
    float ph = way * (6.2831853f / 95), bobY = sinf(ph) * amp * g_cfBob * on, bobX = sinf(ph * 0.5f) * amp * g_cfBob * 0.5f * on;
    // landing: the highest speed down is remembered; when the fall stops, it pushes a damped spring (back in ~0.35 s)
    if (v[1] < -60) { if (-v[1] > fall) fall = -v[1]; }
    if (fall > 0 && raw[1] > -20) { if (fall > 90) { dipV -= (fall > 700 ? 700 : fall) * 0.25f * g_cfLand; if (g_cfLog) Log("camera: landing at %.0f units/s", fall); } fall = 0; v[1] = 0; }
    float left = dt; while (left > 0) { float s = left > 0.004f ? 0.004f : left; dipV += (-dip * 196 - dipV * 28) * s; dip += dipV * s; left -= s; }
    if (dip < -14) { dip = -14; if (dipV < 0) dipV = 0; }
    float turn = roll * on, dive = dip * on;
    static DWORD said = 0;
    if (g_cfLog && GetTickCount() - said > 250) { said = GetTickCount(); Log("camera: speed %.0f side %.0f up %.0f top %.0f | yaw %.0f roll %.2f bob %.2f dip %.2f | cameras put back %u, wrong %u, weapon draws %u", speed, side, v[1], top, yaw * 57.29578f, turn, bobY, dive, g_cfDone, g_cfWrong, g_cfGuns); }
    if (fabsf(turn) < 0.005f && fabsf(bobY) + fabsf(bobX) + fabsf(dive) < 0.003f) return;

    float ox = bobX * cosf(yaw), oy = bobY + dive, oz = -bobX * sinf(yaw), base[3]; memcpy(base, cam + 0x160, 12);
    for (int id = 0; id < 8; id++)                                             // camera 0 and those that stand in the same place (3 draws the weapon)
    {
        if (id && !g_cfExist(id)) continue;
        BYTE* c = g_cfData(id); if (!c || c[0x11C]) continue;
        CfCam& q = g_cfCam[g_cmN]; q.id = id; bool same = true;
        for (int i = 0; i < 3; i++) { q.pos[i] = CfF(g_cfPos[i](id)); q.ang[i] = *(float*)(c + 0x160 + i * 4); same = same && fabsf(q.pos[i] - g_cfEye[i]) < 0.05f && fabsf(q.ang[i] - base[i]) < 0.05f; }
        if (!same) continue;
        g_rotCam(id, q.ang[0], q.ang[1], q.ang[2]); memcpy(&q.was, c + 0x40, 64);
        CfTurn(c, q.was, turn, dive * 0.15f); g_posCam(id, q.pos[0] + ox, q.pos[1] + oy, q.pos[2] + oz); memcpy(&q.now, c + 0x40, 64);
        q.gun = q.was; q.gun._42 += bobY * g_cfWeapon + dive * 0.12f; q.gun._41 += bobX * g_cfWeapon;
        g_cmN++;
    }
}
static void CfAfter()                     // right after Sync
{
    for (int i = 0; i < g_cmN; i++) { CfCam& q = g_cfCam[i]; g_posCam(q.id, q.pos[0], q.pos[1], q.pos[2]); g_rotCam(q.id, q.ang[0], q.ang[1], q.ang[2]); if (g_cfLog) { g_cfDone++; BYTE* c = g_cfData(q.id); g_cfWrong += c[0x11C] || memcmp(c + 0x40, &q.was, 64) || memcmp(c + 0x160, q.ang, 12); } }
    g_cmN = 0;
}
// Around DrawObject. The weapon and what belongs to it: a shown object, not locked to the screen (+0x492), whose place is within 20 units of the eye:
// nothing else comes that near, the player's sphere has a radius of 21.
static bool CfDrawBegin(BYTE* obj)
{
    if (!g_cmN || obj[0x492] || obj == (*(BYTE***)(g_base + 0xBBC00))[0xFE63]) return false;      // 0xFE63 = the sky, it turns with the view
    const float* w = (const float*)(obj + 0x338); float x = w[0] - g_cfEye[0], y = w[1] - g_cfEye[1], z = w[2] - g_cfEye[2], d = x * x + y * y + z * z;
    if (g_cfLog && d < 80 * 80)
    {
        static BYTE* seen[64]; static int n = 0; int i = 0; for (; i < n; i++) if (seen[i] == obj) break;
        if (i == n && n < 64) { seen[n++] = obj; Log("camera: object %d is %.1f from the eye (%.1f %.1f %.1f)", ObjIdOf(obj), sqrtf(d), x, y, z); }
    }
    if (!(d < 20 * 20)) return false;
    IDirect3DDevice9* dev = *(IDirect3DDevice9**)(g_base + 0xBBC54); if (!dev || FAILED(dev->GetTransform(D3DTS_VIEW, &g_cfKeep))) return false;
    for (int i = 0; i < g_cmN; i++) if (!memcmp(&g_cfKeep, &g_cfCam[i].now, 64)) { dev->SetTransform(D3DTS_VIEW, &g_cfCam[i].gun); g_cfGuns++; return true; }
    return false;
}
static void CfDrawEnd() { IDirect3DDevice9* dev = *(IDirect3DDevice9**)(g_base + 0xBBC54); dev->SetTransform(D3DTS_VIEW, &g_cfKeep); }
// FPI camfx=1 / camfx=0 (tools/patch_camfx.py); the value is a float
extern "C" __declspec(dllexport) void __cdecl BH_CamFx(DWORD value, DWORD, DWORD, DWORD, DWORD)
{
    static DWORD said = 0; int on = CfF(value) != 0;
    if (on != g_camFx && (!said || GetTickCount() - said > 500)) said = GetTickCount(), Log("camera: switched %s by the script%s", on ? "on" : "off", g_cfReady ? "" : " (not available)"); g_camFx = on;
}
static void CfInstall()
{
    if (g_cfBuild) return;
    HMODULE c = GetModuleHandleA("DBProCameraDebug.dll"); g_cfOde = (BYTE*)GetModuleHandleA("DBProODEDebug.dll");
    if (c)
    {
        g_cfData = (BYTE* (*)(int))GetProcAddress(c, "?GetInternalData@@YAPAXH@Z"); g_cfExist = (int (*)(int))GetProcAddress(c, "?GetExistEx@@YAHH@Z");
        g_cfPos[0] = (DWORD (*)(int))GetProcAddress(c, "?GetXPositionEx@@YAKH@Z"); g_cfPos[1] = (DWORD (*)(int))GetProcAddress(c, "?GetYPositionEx@@YAKH@Z"); g_cfPos[2] = (DWORD (*)(int))GetProcAddress(c, "?GetZPositionEx@@YAKH@Z");
    }
    if (!g_cfOde || !g_cfData || !g_cfExist || !g_cfPos[0] || !g_cfPos[1] || !g_cfPos[2] || !g_posCam || !g_rotCam || !g_syncTramp) { Log("camera: functions not found, left as is"); return; }
    CfSettings(true); g_cfReady = true;
}
