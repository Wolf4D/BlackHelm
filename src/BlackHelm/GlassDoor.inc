// glassdoors=1 (default): a door whose model has see-through texels (glass, holes) does not block portals.
// BH_PortalBlock asks GdIsGlass() before it creates a blocker. The answer is kept per door (e + position), so the
// check runs once per door, when its script first closes it at level start. The object list is scanned at most
// once per frame: all doors that register in the same frame share one scan.
//
// Door -> object: the engine places the entity's object exactly at the entity position, which the script passes
// to BH_PortalBlock, so the objects within 1 unit of it are the door. Every DBPro object of the level has the mesh
// flag transparency on (FPSC sets it), so the flag says nothing: the diffuse texture (stage 0) of each mesh is read
// instead. One mip level no wider than 256 is locked read-only and its alpha decoded (A8R8G8B8 / A1R5G5B5 / A4R4G4B4,
// DXT1 punch-through, DXT3, DXT5). The door counts as glass when at least 0.5% of the texels have alpha < 128.
// The answer is kept per texture during one scan.
//
// Engine layout (DBProBasic3DDebug, from SetTransparency / SetAlphaTest):
//   object list  [g_base+0xBBC00] (sObject*[id]); sObject +0 mesh count, +8 sMesh** list
//   sMesh +0x37C texture count, +0x388 sTexture array (stride 0x148: name[256], +0x104 IDirect3DTexture9*)

static int g_glassDoors = 1;

struct GdTex { void* t; int glass; int pct10; };          // pct10 = see-through texels in 0.1 %
static GdTex g_gdTex[512]; static int g_gdTexN = 0;
struct GdDoor { int e; float x, y, z; int glass; };
static GdDoor g_gdDoor[256]; static int g_gdDoorN = 0;

static int GdTexGlass(IDirect3DTexture9* t, int* pct10)
{
    for (int i = 0; i < g_gdTexN; i++) if (g_gdTex[i].t == t) { *pct10 = g_gdTex[i].pct10; return g_gdTex[i].glass; }
    int glass = 0, pct = 0;
    D3DSURFACE_DESC d; UINT lv = 0, levels = t->GetLevelCount();
    if (SUCCEEDED(t->GetLevelDesc(0, &d)))
    {
        while (lv + 1 < levels && (d.Width >> lv) > 256) lv++;
        D3DSURFACE_DESC dl; D3DLOCKED_RECT r;
        D3DFORMAT f = d.Format;
        bool alphaFmt = f == D3DFMT_A8R8G8B8 || f == D3DFMT_A1R5G5B5 || f == D3DFMT_A4R4G4B4 ||
                        f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5;
        if (alphaFmt && SUCCEEDED(t->GetLevelDesc(lv, &dl)) && SUCCEEDED(t->LockRect(lv, &r, 0, D3DLOCK_READONLY)))
        {
            __try
            {
                UINT w = dl.Width, h = dl.Height, total = 0, clear = 0;
                if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_A1R5G5B5 || f == D3DFMT_A4R4G4B4)
                {
                    for (UINT y = 0; y < h; y++)
                    {
                        BYTE* row = (BYTE*)r.pBits + y * r.Pitch;
                        for (UINT x = 0; x < w; x++)
                        {
                            int a = f == D3DFMT_A8R8G8B8 ? row[x * 4 + 3]
                                  : f == D3DFMT_A1R5G5B5 ? ((((WORD*)row)[x] & 0x8000) ? 255 : 0)
                                  : (((WORD*)row)[x] >> 12) * 17;
                            total++; clear += a < 128;
                        }
                    }
                }
                else
                {
                    UINT bw = (w + 3) / 4, bh = (h + 3) / 4;
                    for (UINT by = 0; by < bh; by++)
                    {
                        BYTE* row = (BYTE*)r.pBits + by * r.Pitch;
                        for (UINT bx = 0; bx < bw; bx++)
                        {
                            total += 16;
                            if (f == D3DFMT_DXT1)
                            {
                                BYTE* b = row + bx * 8; WORD c0 = *(WORD*)b, c1 = *(WORD*)(b + 2); DWORD ix = *(DWORD*)(b + 4);
                                if (c0 <= c1) for (int k = 0; k < 16; k++) clear += ((ix >> (k * 2)) & 3) == 3;
                            }
                            else if (f == D3DFMT_DXT2 || f == D3DFMT_DXT3)
                            {
                                BYTE* b = row + bx * 16;
                                for (int k = 0; k < 16; k++) clear += ((b[k >> 1] >> ((k & 1) * 4)) & 15) < 8;
                            }
                            else
                            {
                                BYTE* b = row + bx * 16; int a0 = b[0], a1 = b[1], pal[8]; pal[0] = a0; pal[1] = a1;
                                if (a0 > a1) for (int k = 1; k < 7; k++) pal[k + 1] = ((7 - k) * a0 + k * a1) / 7;
                                else { for (int k = 1; k < 5; k++) pal[k + 1] = ((5 - k) * a0 + k * a1) / 5; pal[6] = 0; pal[7] = 255; }
                                unsigned __int64 ix = 0; memcpy(&ix, b + 2, 6);
                                for (int k = 0; k < 16; k++) clear += pal[(ix >> (k * 3)) & 7] < 128;
                            }
                        }
                    }
                }
                pct = total ? (int)((unsigned __int64)clear * 1000 / total) : 0;
                glass = pct >= 5;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { glass = 0; pct = 0; }
            t->UnlockRect(lv);
        }
    }
    if (g_gdTexN < 512) { g_gdTex[g_gdTexN].t = t; g_gdTex[g_gdTexN].glass = glass; g_gdTex[g_gdTexN].pct10 = pct; g_gdTexN++; }
    *pct10 = pct; return glass;
}

// objects of the level with a see-through texture: built at most once per frame
struct GdObj { int id; float x, y, z; int pct10; const char* tex; };
static GdObj g_gdObj[1024]; static int g_gdObjN = 0; static LONG g_gdBuiltFrame = -1;

static void GdBuild()
{
    g_gdObjN = 0; g_gdTexN = 0;   // textures may be freed and reallocated between level loads
    HMODULE m = GetModuleHandleA("DBProBasic3DDebug.dll"); if (!m) return;
    typedef DWORD (*PosFn)(int); typedef int (*ExFn)(int);
    PosFn px = (PosFn)GetProcAddress(m, "?GetXPositionEx@@YAKH@Z"), py = (PosFn)GetProcAddress(m, "?GetYPositionEx@@YAKH@Z"), pz = (PosFn)GetProcAddress(m, "?GetZPositionEx@@YAKH@Z");
    ExFn ex = (ExFn)GetProcAddress(m, "?GetExist@@YAHH@Z");
    BYTE** objs = *(BYTE***)(g_base + 0xBBC00);
    if (!px || !py || !pz || !ex || !objs) return;
    LARGE_INTEGER a, b, q; QueryPerformanceCounter(&a);
    int seen = 0;
    for (int id = 1; id < 200000; id++)
    {
        if (!ex(id)) continue;
        BYTE* o = objs[id]; if (!o) continue; seen++;
        int nm = *(int*)o; BYTE** ml = *(BYTE***)(o + 8);
        int best = 0; const char* tex = 0;
        for (int k = 0; k < nm && k < 64 && ml; k++)
        {
            BYTE* me = ml[k]; if (!me) continue;
            int nt = *(int*)(me + 0x37C); BYTE* ta = *(BYTE**)(me + 0x388);
            if (nt < 1 || !ta) continue;
            IDirect3DTexture9* t = *(IDirect3DTexture9**)(ta + 0x104);
            if (!t) continue;
            int pct; if (GdTexGlass(t, &pct) && pct > best) { best = pct; tex = (const char*)ta; }
        }
        if (best && g_gdObjN < 1024)
        {
            DWORD xb = px(id), yb = py(id), zb = pz(id); GdObj& g = g_gdObj[g_gdObjN++];
            g.id = id; memcpy(&g.x, &xb, 4); memcpy(&g.y, &yb, 4); memcpy(&g.z, &zb, 4); g.pct10 = best; g.tex = tex;
        }
    }
    QueryPerformanceCounter(&b); QueryPerformanceFrequency(&q);
    Log("glassdoors: %d objects, %d see-through, %d textures checked, %.2f ms", seen, g_gdObjN, g_gdTexN, (b.QuadPart - a.QuadPart) * 1000.0 / q.QuadPart);
}

static bool GdIsGlass(int e, float x, float y, float z)
{
    if (!g_glassDoors || !g_base) return false;
    for (int i = 0; i < g_gdDoorN; i++)
        if (g_gdDoor[i].e == e && g_gdDoor[i].x == x && g_gdDoor[i].y == y && g_gdDoor[i].z == z) return g_gdDoor[i].glass != 0;
    if (g_gdBuiltFrame != g_frameTotal) { g_gdBuiltFrame = g_frameTotal; GdBuild(); }
    int glass = 0;
    for (int i = 0; i < g_gdObjN; i++)
    {
        GdObj& g = g_gdObj[i];
        if (fabsf(g.x - x) <= 1 && fabsf(g.y - y) <= 1 && fabsf(g.z - z) <= 1)
        {
            glass = 1;
            Log("glassdoors: e=%d pos=(%.1f %.1f %.1f) is see-through (object %d, %s, %.1f%% clear texels): portal not blocked",
                e, x, y, z, g.id, g.tex ? g.tex : "?", g.pct10 / 10.0);
            break;
        }
    }
    if (g_gdDoorN < 256) { GdDoor& d = g_gdDoor[g_gdDoorN++]; d.e = e; d.x = x; d.y = y; d.z = z; d.glass = glass; }
    return glass != 0;
}
