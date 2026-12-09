// Door-aware zone culling (zones=1). Included from BlackHelm.cpp.
// Room graph from Files\levelbank\testlevel\map.fpmb (standard FPSC build output):
//   cells (layer, x, y) of the 21x41x41 grid; world x = cx*100, z = -cy*100, y = layer*100.
//   horizontal link: no tile wall on either side (BASE_WALLS by tile + rotation) or an opening found in the engine
//   universe (a portal on that wall edge, or a BSP area passing through it = window / hole);
//   vertical link l -> l+1 when the upper cell is empty or has symbol 1.
//   Edges of CLOSED doors (portalblock=1, door on a 100-grid line) are cut.
// A portal is skipped when every sample point just past it lies in a cell that is not connected to the eye's cell.
// Unknown / outside the grid = visible (conservative).

static bool g_zones = false;
static const int ZL = 21, ZC = 41, ZR = 41;
static const int GX = ZC + 2, GY = ZR + 2;                   // padded grid: index x+1, y+1
static unsigned int g_cell[ZL][GY][GX];                       // mapid (0 = empty)
static unsigned char g_wallE[ZL][GY][GX];                     // 1 = wall between (x,y) and (x+1,y)
static unsigned char g_wallS[ZL][GY][GX];                     // 1 = wall between (x,y) and (x,y+1)
static unsigned char g_up[ZL][GY][GX];                        // 1 = (l,x,y) open to (l+1,x,y)
static int g_comp[ZL][GY][GX];
static bool g_zReady = false;
static BYTE* g_zUniverse = 0;
static volatile LONG g_zDoorGen = 1;                          // bumped by BH_PortalBlock
static LONG g_zBuiltGen = 0;
static volatile LONG g_statZone = 0;

static const unsigned char kBaseWalls[16][4] = {
    {0,0,0,0},{1,1,1,1},{1,0,1,1},{1,0,0,1},{1,0,1,0},{1,0,0,0},{0,0,0,0},{0,0,0,0},
    {0,0,0,0},{0,0,0,0},{0,0,0,0},{0,0,0,0},{1,0,0,0},{1,0,0,0},{1,0,0,0},{1,0,0,1} };

static unsigned int ZCell(int l, int x, int y)
{
    if (l < 0 || l >= ZL || x < -1 || x > ZC || y < -1 || y > ZR) return 0;
    return g_cell[l][y + 1][x + 1];
}
// side 0 top (y-1), 1 right (x+1), 2 bottom (y+1), 3 left
static bool ZWall(unsigned int id, int side)
{
    if (!id) return false;
    int t = id & 0xF, rot = (id >> 12) & 3;
    if (t <= 0 || t == 6) return false;
    return kBaseWalls[t][(side - rot + 4) & 3] != 0;
}
static bool ZInGrid(int l, int x, int y) { return l >= 0 && l < ZL && x >= -1 && x <= ZC && y >= -1 && y <= ZR; }

static bool ZLoadFpmb()
{
    char path[MAX_PATH]; _snprintf(path, MAX_PATH, "%sFiles/levelbank/testlevel/map.fpmb", g_dir);
    FILE* f = fopen(path, "rb");
    if (!f) { Log("zones: %s not found - zone culling off", path); return false; }
    int hdr[2] = { 0, 0 };
    fread(hdr, 4, 2, f);
    memset(g_cell, 0, sizeof(g_cell));
    int n = hdr[1], used = 0;
    if (n > ZL * ZC * ZR) n = ZL * ZC * ZR;
    for (int i = 0; i < n; i++)
    {
        int pair[2];
        if (fread(pair, 4, 2, f) != 2) break;
        unsigned int id = (unsigned int)pair[1];
        if (!id || ((id >> 20) & 0xFFF) == 0) continue;
        int l = i % ZL, r = i / ZL, x = r % ZC, y = r / ZC;
        g_cell[l][y + 1][x + 1] = id; used++;
    }
    fclose(f);
    for (int l = 0; l < ZL; l++)
        for (int y = -1; y <= ZR; y++)
            for (int x = -1; x <= ZC; x++)
            {
                unsigned int a = ZCell(l, x, y);
                g_wallE[l][y + 1][x + 1] = (x < ZC) && (ZWall(a, 1) || ZWall(ZCell(l, x + 1, y), 3));
                g_wallS[l][y + 1][x + 1] = (y < ZR) && (ZWall(a, 2) || ZWall(ZCell(l, x, y + 1), 0));
                unsigned int u = ZCell(l + 1, x, y);
                g_up[l][y + 1][x + 1] = (l + 1 < ZL) && (u == 0 || ((u >> 4) & 0x3F) == 1);
            }
    Log("zones: map.fpmb loaded, %d cells with segments", used);
    return true;
}

static int ZOpen(int l, int x, int y, int side)   // clear a wall on the edge (l,x,y)-side(1|2); returns 1 if it was a wall
{
    if (!ZInGrid(l, x, y)) return 0;
    unsigned char* w = side == 1 ? &g_wallE[l][y + 1][x + 1] : &g_wallS[l][y + 1][x + 1];
    if (!*w) return 0;
    *w = 0; return 1;
}

// openings: portals lying on wall edges, and wall edges strictly inside a BSP area box (area+0x00 min, +0x0c max)
static int ZOpeningsImpl(BYTE* u)
{
    BYTE** ab = *(BYTE***)(u + 0x1b4 + 0x0c);
    BYTE** ae = *(BYTE***)(u + 0x1b4 + 0x10);
    int na = (int)(ae - ab), opened = 0;
    if (na <= 0 || na > 100000) return -1;
    const float m = 5.0f;
    for (int i = 0; i < na; i++)
    {
        BYTE* a = ab[i]; if (!a) continue;
        const float* mn = (const float*)a; const float* mx = (const float*)(a + 0x0c);
        int l0 = (int)floorf(mn[1] / 100.0f), l1 = (int)ceilf(mx[1] / 100.0f);
        for (int l = l0; l < l1; l++)
        {
            if (fminf(mx[1], l * 100.0f + 100.0f) - fmaxf(mn[1], l * 100.0f) <= m) continue;
            // grid lines x = gx*100 strictly inside the box
            for (int gx = (int)ceilf((mn[0] + m) / 100.0f); gx <= (int)floorf((mx[0] - m) / 100.0f); gx++)
                for (int row = (int)floorf(-mx[2] / 100.0f); row < (int)ceilf(-mn[2] / 100.0f); row++)
                    if (fminf(-mn[2], row * 100.0f + 100.0f) - fmaxf(-mx[2], row * 100.0f) > m) opened += ZOpen(l, gx - 1, row, 1);
            // grid lines z = -gy*100 strictly inside the box
            for (int gy = (int)ceilf((-mx[2] + m) / 100.0f); gy <= (int)floorf((-mn[2] - m) / 100.0f); gy++)
                for (int col = (int)floorf(mn[0] / 100.0f); col < (int)ceilf(mx[0] / 100.0f); col++)
                    if (fminf(mx[0], col * 100.0f + 100.0f) - fmaxf(mn[0], col * 100.0f) > m) opened += ZOpen(l, col, gy - 1, 2);
        }
        BYTE** pb = *(BYTE***)(a + 0x70 + 0x0c);
        BYTE** pe = *(BYTE***)(a + 0x70 + 0x10);
        int np = (int)(pe - pb);
        for (int k = 0; k < np && k < 1000; k++)
        {
            BYTE* p = pb[k]; if (!p) continue;
            const float* q = (const float*)(p + 0x3c);
            float lo[3] = { q[0], q[1], q[2] }, hi[3] = { q[0], q[1], q[2] };
            for (int c = 1; c < 4; c++) for (int d = 0; d < 3; d++) { lo[d] = fminf(lo[d], q[c * 3 + d]); hi[d] = fmaxf(hi[d], q[c * 3 + d]); }
            int pl0 = (int)floorf(lo[1] / 100.0f), pl1 = (int)ceilf(hi[1] / 100.0f);
            for (int l = pl0; l < pl1; l++)
            {
                if (fminf(hi[1], l * 100.0f + 100.0f) - fmaxf(lo[1], l * 100.0f) <= 1.0f) continue;
                float gxf = lo[0] / 100.0f, gyf = -lo[2] / 100.0f;
                if (hi[0] - lo[0] < 1.0f && fabsf(gxf - floorf(gxf + 0.5f)) < 0.01f)
                {
                    int gx = (int)floorf(gxf + 0.5f);
                    for (int row = (int)floorf(-hi[2] / 100.0f); row < (int)ceilf(-lo[2] / 100.0f); row++)
                        if (fminf(-lo[2], row * 100.0f + 100.0f) - fmaxf(-hi[2], row * 100.0f) > 1.0f) opened += ZOpen(l, gx - 1, row, 1);
                }
                else if (hi[2] - lo[2] < 1.0f && fabsf(gyf - floorf(gyf + 0.5f)) < 0.01f)
                {
                    int gy = (int)floorf(gyf + 0.5f);
                    for (int col = (int)floorf(lo[0] / 100.0f); col < (int)ceilf(hi[0] / 100.0f); col++)
                        if (fminf(hi[0], col * 100.0f + 100.0f) - fmaxf(lo[0], col * 100.0f) > 1.0f) opened += ZOpen(l, col, gy - 1, 2);
                }
            }
        }
    }
    return opened;
}

static unsigned char g_cutE[ZL][GY][GX], g_cutS[ZL][GY][GX];

// closed door -> cut the cell edges covered by its rectangle (needs b.rect)
static int ZCutDoor(const Blocker& b)
{
    if (!b.rect) return 0;
    int l = (int)floorf(b.y0 / 100.0f + 0.5f), n = 0;
    if (l < 0 || l >= ZL) return 0;
    float lo = b.lc - b.half, hi = b.lc + b.half;
    if (b.axis == 0)        // plane x = const, lateral world z (rows: -z/100)
    {
        int gx = (int)floorf(b.plane / 100.0f + 0.5f);
        for (int row = (int)floorf(-hi / 100.0f); row < (int)ceilf(-lo / 100.0f); row++)
            if (fminf(-lo, row * 100.0f + 100.0f) - fmaxf(-hi, row * 100.0f) > 5.0f && ZInGrid(l, gx - 1, row))
            { g_cutE[l][row + 1][gx] = 1; n++; }
    }
    else                    // plane z = const, lateral world x
    {
        int gy = (int)floorf(-b.plane / 100.0f + 0.5f);
        for (int col = (int)floorf(lo / 100.0f); col < (int)ceilf(hi / 100.0f); col++)
            if (fminf(hi, col * 100.0f + 100.0f) - fmaxf(lo, col * 100.0f) > 5.0f && ZInGrid(l, col, gy - 1))
            { g_cutS[l][gy][col + 1] = 1; n++; }
    }
    return n;
}

static int g_zStack[ZL * GY * GX];
static int ZRebuild()
{
    memset(g_cutE, 0, sizeof(g_cutE)); memset(g_cutS, 0, sizeof(g_cutS));
    int cuts = 0, doors = 0;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < kMaxBlockers; i++) if (g_blk[i].used) { int c = ZCutDoor(g_blk[i]); cuts += c; if (c) doors++; }
    LeaveCriticalSection(&g_cs);
    memset(g_comp, 0xff, sizeof(g_comp));
    int nc = 0;
    const int S = GY * GX;
    for (int start = 0; start < ZL * S; start++)
    {
        int* cp = &g_comp[0][0][0];
        if (cp[start] >= 0) continue;
        int sp = 0; g_zStack[sp++] = start; cp[start] = nc;
        while (sp)
        {
            int k = g_zStack[--sp];
            int l = k / S, r = k % S, yy = r / GX, xx = r % GX;
            int nb[6]; int m = 0;
            if (xx + 1 < GX && !g_wallE[l][yy][xx] && !g_cutE[l][yy][xx]) nb[m++] = k + 1;
            if (xx > 0 && !g_wallE[l][yy][xx - 1] && !g_cutE[l][yy][xx - 1]) nb[m++] = k - 1;
            if (yy + 1 < GY && !g_wallS[l][yy][xx] && !g_cutS[l][yy][xx]) nb[m++] = k + GX;
            if (yy > 0 && !g_wallS[l][yy - 1][xx] && !g_cutS[l][yy - 1][xx]) nb[m++] = k - GX;
            if (l + 1 < ZL && g_up[l][yy][xx]) nb[m++] = k + S;
            if (l > 0 && g_up[l - 1][yy][xx]) nb[m++] = k - S;
            for (int j = 0; j < m; j++) if (cp[nb[j]] < 0) { cp[nb[j]] = nc; g_zStack[sp++] = nb[j]; }
        }
        nc++;
    }
    Log("zones: rebuilt, %d closed doors on the grid (%d edges cut), %d components", doors, cuts, nc);
    return nc;
}

static int ZCompAt(float x, float y, float z)
{
    int l = (int)floorf(y / 100.0f), cx = (int)floorf(x / 100.0f), cy = (int)floorf(-z / 100.0f);
    if (!ZInGrid(l, cx, cy)) return -1;
    return g_comp[l][cy + 1][cx + 1];
}

// prepare on first use per universe; rebuild after door changes
static bool ZPrepare()
{
    BYTE* u = *(BYTE**)(g_base + RVA_UNIVERSE_PTR);
    if (!u) return false;
    if (u != g_zUniverse)
    {
        g_zUniverse = u; g_zReady = false; g_zBuiltGen = 0;
        if (ZLoadFpmb())
        {
            int op = -1;
            __try { op = ZOpeningsImpl(u); }
            __except (EXCEPTION_EXECUTE_HANDLER) { op = -2; }
            if (op < 0) Log("zones: universe walk failed (%d) - zone culling off", op);
            else { Log("zones: %d wall edges opened from engine areas/portals (windows, holes)", op); g_zReady = true; }
        }
    }
    if (!g_zReady) return false;
    LONG gen = g_zDoorGen;
    if (gen != g_zBuiltGen) { g_zBuiltGen = gen; ZRebuild(); }
    return true;
}

// true = every sample just past the planar portal is in a component the eye cannot reach
static bool ZoneBlocked(const float* eye, const float* c, const float* h)
{
    if (!g_zones || !eye || !ZPrepare()) return false;
    int ce = ZCompAt(eye[0], eye[1], eye[2]);
    if (ce < 0) return false;
    int n = -1;
    for (int a = 0; a < 3; a++) if (h[a] < 0.5f) { if (n >= 0) return false; n = a; }
    if (n < 0) return false;                         // not planar
    float d = c[n] - eye[n];
    if (fabsf(d) < 1.0f) return false;
    int a1 = n == 0 ? 1 : 0, a2 = n == 2 ? 1 : 2;
    float p[3]; p[n] = c[n] + (d > 0 ? 5.0f : -5.0f);
    int s1 = (int)ceilf(h[a1] / 25.0f), s2 = (int)ceilf(h[a2] / 25.0f);
    for (int i = 0; i <= s1; i++)
        for (int j = 0; j <= s2; j++)
        {
            float t1 = s1 ? -1.0f + 2.0f * i / s1 : 0.0f, t2 = s2 ? -1.0f + 2.0f * j / s2 : 0.0f;
            p[a1] = c[a1] + t1 * fmaxf(h[a1] - 2.0f, 0.0f);
            p[a2] = c[a2] + t2 * fmaxf(h[a2] - 2.0f, 0.0f);
            int cp = ZCompAt(p[0], p[1], p[2]);
            if (cp < 0 || cp == ce) return false;
        }
    return true;
}
