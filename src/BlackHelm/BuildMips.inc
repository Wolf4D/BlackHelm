#include <float.h>
// buildmips (default 1): while the engine builds a standalone game (FPSC-Game.exe -b / -bl<N>), every DDS it copies
// into the build (DBProFileDebug CopyFileA) that lacks a full mip chain gets one: d3dx loads the copy with the top
// level as is (filter NONE) and builds the lower levels (D3DX_DEFAULT mip filter, as the game did at load), and the
// copy is replaced only if the new file has the same size and format, the full chain, and a byte-identical top
// level. Source files are never touched. In the game the texfast path then takes the level it needs from the file.
static int g_buildMips = 1;
static bool g_bmBuild;
typedef BOOL (WINAPI* PCopyFileA)(LPCSTR, LPCSTR, BOOL);
static PCopyFileA g_bmCopyOrig;
typedef HRESULT (WINAPI* PBmInfo)(LPCSTR, void*);
typedef HRESULT (WINAPI* PBmLoad)(void*, LPCSTR, UINT, UINT, UINT, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, void*, void*, void**);
typedef HRESULT (WINAPI* PBmSave)(LPCSTR, DWORD, void*, const void*);
static PBmInfo g_bmInfo; static PBmLoad g_bmLoad; static PBmSave g_bmSave;
static void* g_bmDev; static bool g_bmDevTried;
static LONG g_bmDds, g_bmDone, g_bmHad, g_bmFail; static double g_bmMs; static LONGLONG g_bmBytes;
struct BmInfo { UINT w, h, depth, mips; DWORD fmt, res, imgfmt; };

static void* BmDevice()
{
    if (g_bmDevTried) return g_bmDev;
    g_bmDevTried = true;
    char sys[MAX_PATH]; GetSystemDirectoryA(sys, MAX_PATH); strcat(sys, "\\d3d9.dll");   // system d3d9: a tool device, no wrapper
    HMODULE d9 = LoadLibraryA(sys);
    typedef void* (WINAPI* PCreate9)(UINT);
    PCreate9 c9 = d9 ? (PCreate9)GetProcAddress(d9, "Direct3DCreate9") : 0;
    void* d3d = c9 ? c9(32) : 0;
    if (!d3d) { Log("buildmips: Direct3DCreate9 failed"); return 0; }
    HWND wnd = CreateWindowA("STATIC", "bh_mips", WS_POPUP, 0, 0, 8, 8, 0, 0, 0, 0);
    struct { UINT bw, bh; DWORD bf; UINT bc; DWORD ms, mq, swap; HWND w; BOOL win, ads; DWORD adsf, flags; UINT rate, pi; } pp = { 8, 8, 0, 1, 0, 0, 1 /* DISCARD */, wnd, TRUE, FALSE, 0, 0, 0, 0 };
    void** vt = *(void***)d3d;
    typedef HRESULT (WINAPI* PCreateDev)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
    for (DWORD type = 4 /* NULLREF */; ; type = 1 /* HAL */)
    {
        HRESULT hr = ((PCreateDev)vt[16])(d3d, 0, type, wnd, 0x20 /* SOFTWARE_VERTEXPROCESSING */ | 0x2 /* FPU_PRESERVE */, &pp, &g_bmDev);
        Log("buildmips: tool device %s -> %08X", type == 4 ? "NULLREF" : "HAL", hr);
        if (hr == S_OK || type == 1) break;
    }
    return g_bmDev;
}
static DWORD BmTopBytes(const BYTE* hdr, UINT w, UINT h)
{
    DWORD pfFlags = *(DWORD*)(hdr + 80), four = *(DWORD*)(hdr + 84), bits = *(DWORD*)(hdr + 88);
    if (pfFlags & 4)   // FOURCC
    {
        DWORD blk = four == MAKEFOURCC('D', 'X', 'T', '1') ? 8 : (four == MAKEFOURCC('D', 'X', 'T', '2') || four == MAKEFOURCC('D', 'X', 'T', '3') ||
                    four == MAKEFOURCC('D', 'X', 'T', '4') || four == MAKEFOURCC('D', 'X', 'T', '5')) ? 16 : 0;
        return blk ? ((w + 3) / 4 ? (w + 3) / 4 : 1) * ((h + 3) / 4 ? (h + 3) / 4 : 1) * blk : 0;
    }
    return bits ? w * h * (bits / 8) : 0;
}
static bool BmReadFile(LPCSTR p, BYTE** data, DWORD* n)
{
    HANDLE f = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return false;
    *n = GetFileSize(f, 0); *data = (BYTE*)malloc(*n ? *n : 1); DWORD rd = 0;
    bool ok = *data && ReadFile(f, *data, *n, &rd, 0) && rd == *n; CloseHandle(f);
    if (!ok) { free(*data); *data = 0; }
    return ok;
}
static void BmProcess(LPCSTR dst)
{
    BmInfo fi; memset(&fi, 0, sizeof fi);
    HRESULT ih = g_bmInfo(dst, &fi);
    if (ih != S_OK || fi.imgfmt != 4 || fi.res != 3) { if (ih != S_OK || fi.imgfmt == 4) Log("buildmips: not a plain DDS texture (info %08X, type %u, resource %u): %s", ih, fi.imgfmt, fi.res, dst); return; }
    InterlockedIncrement(&g_bmDds);
    UINT full = 1; for (UINT m = fi.w > fi.h ? fi.w : fi.h; m > 1; m >>= 1) full++;
    if (fi.mips >= full) { g_bmHad++; return; }
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    const char* why = 0;
    void* dev = BmDevice(); void* tex = 0;
    char tmp[MAX_PATH + 8]; _snprintf(tmp, sizeof tmp, "%s.bhmips", dst);
    BYTE *a = 0, *b = 0; DWORD an = 0, bn = 0;
    if (!dev) why = "no device";
    else if (g_bmLoad(dev, dst, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFF, 0, 0, 3 /* SCRATCH */, 1 /* NONE */, 0xFFFFFFFF, 0, 0, 0, &tex) != S_OK || !tex) why = "load";
    else if (g_bmSave(tmp, 4 /* DDS */, tex, 0) != S_OK) why = "save";
    if (tex) ((IUnknown*)tex)->Release();
    if (!why)
    {
        BmInfo ni; memset(&ni, 0, sizeof ni);
        if (g_bmInfo(tmp, &ni) != S_OK || ni.w != fi.w || ni.h != fi.h || ni.fmt != fi.fmt || ni.mips != full) why = "result size/format/levels";
        else if (!BmReadFile(dst, &a, &an) || !BmReadFile(tmp, &b, &bn) || an < 128 || bn < 128) why = "read back";
        else
        {
            DWORD top = BmTopBytes(a, fi.w, fi.h);
            if (!top || an < 128 + top || bn < 128 + top || *(DWORD*)(a + 84) == MAKEFOURCC('D', 'X', '1', '0')) why = "top level size";
            else if (memcmp(a + 128, b + 128, top)) why = "top level differs";
        }
    }
    free(a); free(b);
    if (!why && !MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING)) why = "replace";
    if (why) { DeleteFileA(tmp); g_bmFail++; Log("buildmips: kept as is (%s): %s", why, dst); }
    else { g_bmDone++; g_bmBytes += bn - an; }
    LARGE_INTEGER t1, f; QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f); g_bmMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
    if ((g_bmDone + g_bmFail) % 50 == 0)
        Log("buildmips: %d dds copied, %d got mip chains (+%.0f MB, %.1f s), %d had them, %d kept as is", g_bmDds, g_bmDone, g_bmBytes / 1048576.0, g_bmMs / 1000, g_bmHad, g_bmFail);
}
// buildtex (default 1): a model texture that is not DDS/PNG/TGA (JPG, BMP) is loaded by DBProImage's GetTextureCore
// level by level: D3DXCreateTexture (A8R8G8B8, full chain), then for each level D3DXLoadSurfaceFromFileA from the whole
// file (level 0 filter POINT, the rest D3DX_DEFAULT, color key opaque black). For a 1024x1024 JPG that is ~125 ms per
// load. While the build copies a .dbo (CopyFileA), every texture name in it (DBO codes 0xA1 and 0x8D) that ends in .jpg/.bmp,
// has no folder part, and whose image lies beside the source .dbo (and no DDS of the same name does) is turned into a
// DDS in the build folder made by exactly those calls, and the name in the copied .dbo is changed to .dds (same
// length). In the game the DDS path loads it with the file's own format and size, and texfast copies the levels as
// they are: the same pixels without the 11 decodes and filterings. Only power-of-two sizes up to 4096. Sources and
// the image file itself are untouched.
static int g_buildTex = 1;
typedef HRESULT (WINAPI* PBtCreate)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI* PBtSurfFile)(void*, const void*, const RECT*, LPCSTR, const RECT*, DWORD, DWORD, void*);
static PBtCreate g_btCreate; static PBtSurfFile g_btSurf;
static LONG g_btMade, g_btFail, g_btDbo, g_btNames, g_btKept; static double g_btMs; static LONGLONG g_btBytes;
static char (*g_btDone)[MAX_PATH]; static int g_btDoneN, g_btDoneCap;
static bool BtDoneHas(const char* p) { for (int i = 0; i < g_btDoneN; i++) if (!_stricmp(g_btDone[i], p)) return true; return false; }
static bool BtMake(LPCSTR src, LPCSTR dds)
{
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    const char* why = 0; BmInfo fi; memset(&fi, 0, sizeof fi);
    UINT full = 1;
    void* tex = 0; char tmp[MAX_PATH + 8]; _snprintf(tmp, sizeof tmp, "%s.bhtmp", dds);
    if (g_bmInfo(src, &fi) != S_OK || fi.res != 3) why = "image info";
    else if (!fi.w || !fi.h || (fi.w & (fi.w - 1)) || (fi.h & (fi.h - 1)) || fi.w > 4096 || fi.h > 4096) why = "size not a power of two up to 4096";
    else
    {
        for (UINT m = fi.w > fi.h ? fi.w : fi.h; m > 1; m >>= 1) full++;
        void* dev = BmDevice();
        if (!dev) why = "no device";
        else if (g_btCreate(dev, fi.w, fi.h, 0, 0, 21 /* A8R8G8B8 */, 3 /* SCRATCH */, &tex) != S_OK || !tex) why = "create";
        else
        {
            void** vt = *(void***)tex;
            UINT n = ((UINT(__stdcall*)(void*))vt[13])(tex);   // GetLevelCount
            if (n != full) why = "level count";
            // the game's device is made without FPU_PRESERVE, so d3dx filters the levels with the x87 unit at single
            // precision; the same here, or a few pixels come out 1 apart
            unsigned int cw0 = _controlfp(0, 0); _controlfp(_PC_24, _MCW_PC);
            for (UINT i = 0; i < n && !why; i++)
            {
                void* s = 0;
                if (((HRESULT(__stdcall*)(void*, UINT, void**))vt[18])(tex, i, &s) != S_OK || !s) { why = "level"; break; }
                if (g_btSurf(s, 0, 0, src, 0, i ? 0xFFFFFFFF : 2 /* POINT */, 0xFF000000, 0) != S_OK) why = "load level";
                ((IUnknown*)s)->Release();
            }
            _controlfp(cw0, _MCW_PC);
            if (!why && g_bmSave(tmp, 4 /* DDS */, tex, 0) != S_OK) why = "save";
            ((IUnknown*)tex)->Release();
        }
    }
    if (!why)
    {
        BmInfo ni; memset(&ni, 0, sizeof ni);
        if (g_bmInfo(tmp, &ni) != S_OK || ni.w != fi.w || ni.h != fi.h || ni.fmt != 21 || ni.mips != full || ni.imgfmt != 4) why = "result size/format/levels";
        else if (!MoveFileExA(tmp, dds, MOVEFILE_REPLACE_EXISTING)) why = "rename";
    }
    LARGE_INTEGER t1, f; QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f); g_btMs += (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
    if (why) { DeleteFileA(tmp); g_btFail++; Log("buildtex: %s left as is (%s)", src, why); return false; }
    WIN32_FILE_ATTRIBUTE_DATA fa; if (GetFileAttributesExA(dds, GetFileExInfoStandard, &fa)) g_btBytes += fa.nFileSizeLow;
    if (g_btDoneN == g_btDoneCap) { g_btDoneCap = g_btDoneCap ? g_btDoneCap * 2 : 64; g_btDone = (char(*)[MAX_PATH])realloc(g_btDone, g_btDoneCap * MAX_PATH); }
    strcpy(g_btDone[g_btDoneN++], dds); g_btMade++;
    Log("buildtex: %s -> %ux%u A8R8G8B8, %u levels", dds, fi.w, fi.h, full);
    return true;
}
// dst: the copied .dbo; srcDir / dstDir end with a backslash
static void BtDbo(LPCSTR dst, LPCSTR srcDir, LPCSTR dstDir)
{
    BYTE* d = 0; DWORD n = 0;
    if (!BmReadFile(dst, &d, &n)) return;
    InterlockedIncrement(&g_btDbo);
    int changed = 0;
    for (DWORD j = 0; j + 12 < n; j++)
    {
        DWORD code = *(DWORD*)(d + j); if (code != 0xA1 && code != 0x8D) continue;   // the two texture-name fields of a DBO
        DWORD len = *(DWORD*)(d + j + 8);
        if (*(DWORD*)(d + j + 4) != len + 4 || len < 5 || len >= 200 || j + 12 + len > n) continue;
        char name[256]; memcpy(name, d + j + 12, len); name[len] = 0;
        bool ok = true; for (DWORD k = 0; k < len; k++) if ((BYTE)name[k] < 0x20 || (BYTE)name[k] >= 0x7F || name[k] == '\\' || name[k] == '/' || name[k] == ':') ok = false;
        const char* ext = name + len - 4;
        if (!ok || (_stricmp(ext, ".jpg") && _stricmp(ext, ".bmp"))) continue;
        g_btNames++;
        char base[256]; memcpy(base, name, len - 4); base[len - 4] = 0;
        char img[MAX_PATH], srcDds[MAX_PATH], dds[MAX_PATH];
        _snprintf(img, sizeof img, "%s%s", srcDir, name); _snprintf(srcDds, sizeof srcDds, "%s%s.dds", srcDir, base); _snprintf(dds, sizeof dds, "%s%s.dds", dstDir, base);
        bool have = BtDoneHas(dds);
        if (!have)
        {
            if (GetFileAttributesA(img) == INVALID_FILE_ATTRIBUTES) { g_btKept++; continue; }   // texture found elsewhere by the engine: leave the name
            if (GetFileAttributesA(srcDds) != INVALID_FILE_ATTRIBUTES) { g_btKept++; Log("buildtex: %s kept (a DDS of that name exists)", img); continue; }
            have = BtMake(img, dds);
        }
        if (!have) continue;
        memcpy(d + j + 12 + len - 4, ".dds", 4); changed++;
    }
    if (changed)
    {
        char tmp[MAX_PATH + 8]; _snprintf(tmp, sizeof tmp, "%s.bhtmp", dst);
        HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0); DWORD wr = 0;
        bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, d, n, &wr, 0) && wr == n;
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if (ok && MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING)) Log("buildtex: %s - %d texture names now .dds", dst, changed);
        else { DeleteFileA(tmp); Log("buildtex: %s - could not rewrite, kept as is", dst); }
    }
    free(d);
}
static void BtCopied(LPCSTR src, LPCSTR dst)
{
    const char* e = strrchr(dst, '.'); if (!e || _stricmp(e, ".dbo")) return;
    char sd[MAX_PATH], dd[MAX_PATH];   // folders of both paths, '/' taken as a separator too; a bare name means the current folder
    _snprintf(sd, sizeof sd, "%s", src); for (char* c = sd; *c; c++) if (*c == '/') *c = 0x5C;
    _snprintf(dd, sizeof dd, "%s", dst); for (char* c = dd; *c; c++) if (*c == '/') *c = 0x5C;
    char* s = strrchr(sd, 0x5C); if (s) s[1] = 0; else sd[0] = 0;
    s = strrchr(dd, 0x5C); if (s) s[1] = 0; else dd[0] = 0;
    BtDbo(dst, sd, dd);
}
static bool BtInit(HMODULE dx)
{
    g_btCreate = (PBtCreate)GetProcAddress(dx, "D3DXCreateTexture");
    g_btSurf = (PBtSurfFile)GetProcAddress(dx, "D3DXLoadSurfaceFromFileA");
    return g_btCreate && g_btSurf;
}
// buildvweap (default 1): vweap.dbo is the weapon model a character holds. The engine loads it anew for every character
// and every active gun (no sharing), and never plays its animation, yet some models carry the whole first-person
// animation (pistol226: 6.6 MB of keys, 0.18 MB of model; 42 copies = 277 MB in CloseContacts). While the build copies a
// vweap.dbo, the animation block (top-level code 2) of the copy is replaced by an empty one, as models without animation
// have it. Only if the pose stays the same: every animated limb exists and its first key (frame 0) equals the limb's own
// matrix; only matrix keys, no unknown fields. Otherwise the copy is kept as is. Source files are untouched.
static int g_buildVweap = 1;
static LONG g_vwSeen, g_vwDone, g_vwKept; static LONGLONG g_vwBytes;
struct VwLimb { const BYTE* name; DWORD len; const BYTE* mat; };
struct VwLimbs { VwLimb* p; int n, cap; };
static bool VwChunk(const BYTE* d, DWORD& o, DWORD e, DWORD* code, DWORD* at, DWORD* size)   // next [code][size][data] in d[o..e)
{
    if (e - o < 8) return false;
    *code = *(const DWORD*)(d + o); *size = *(const DWORD*)(d + o + 4);
    if (!*code || *size > e - o - 8) return false;
    *at = o + 8; o += 8 + *size;
    return true;
}
static bool VwEnd(const BYTE* d, DWORD o, DWORD e) { return e - o == 8 && !*(const DWORD*)(d + o) && !*(const DWORD*)(d + o + 4); }   // every block closes with 8 zero bytes
static bool VwName(const BYTE* d, DWORD at, DWORD size, const BYTE** name, DWORD* len)
{
    if (size < 4 || *(const DWORD*)(d + at) > size - 4) return false;
    *len = *(const DWORD*)(d + at); *name = d + at + 4;
    while (*len && !(*name)[*len - 1]) --*len;
    return true;
}
static bool VwReadLimbs(const BYTE* d, DWORD o, DWORD e, VwLimbs& L, int depth)
{
    if (depth > 2000) return false;
    DWORD c, at, sz; VwLimb l = { 0, 0, 0 };
    while (VwChunk(d, o, e, &c, &at, &sz))
    {
        if (c == 101 && !VwName(d, at, sz, &l.name, &l.len)) return false;
        if (c == 102) { if (sz != 64) return false; l.mat = d + at; }
        if ((c == 104 || c == 105) && !VwReadLimbs(d, at, at + sz, L, depth + 1)) return false;   // child, sibling
    }
    if (!VwEnd(d, o, e)) return false;
    if (l.name && l.mat)
    {
        if (L.n == L.cap) { int cap = L.cap ? L.cap * 2 : 128; VwLimb* p = (VwLimb*)realloc(L.p, cap * sizeof(VwLimb)); if (!p) return false; L.p = p; L.cap = cap; }
        L.p[L.n++] = l;
    }
    return true;
}
static const char* VwCheckAnim(const BYTE* d, DWORD o, DWORD e, const VwLimbs& L)   // 0 = removing the keys keeps the pose
{
    DWORD c, at, sz;
    for (;;)   // the animations are a chain: each one holds the next (code 220)
    {
        const BYTE* name = 0; DWORD len = 0, keys = 0, mat = 0, matSize = 0, next = 0, nextSize = 0;
        while (VwChunk(d, o, e, &c, &at, &sz))
        {
            if (c == 211) { if (!VwName(d, at, sz, &name, &len)) return "animation name"; }
            else if (c == 212 || c == 214 || c == 216) { if (sz != 4 || *(const DWORD*)(d + at)) return "position/rotation/scale keys"; }
            else if (c == 218) { if (sz != 4) return "key count"; keys = *(const DWORD*)(d + at); }
            else if (c == 219) { mat = at; matSize = sz; }
            else if (c == 220) { next = at; nextSize = sz; }
            else return "unknown animation field";
        }
        if (!VwEnd(d, o, e)) return "damaged animation block";
        if (keys)
        {
            if (!mat || matSize / 132 != keys || matSize % 132) return "matrix key size";   // time, matrix, interpolation matrix
            int found = 0; const float* k = (const float*)(d + mat + 4);
            for (int i = 0; i < L.n; i++)
            {
                if (L.p[i].len != len || memcmp(L.p[i].name, name ? name : (const BYTE*)"", len)) continue;
                found++; const float* m = (const float*)L.p[i].mat;
                for (int j = 0; j < 16; j++) if (!(fabsf(m[j] - k[j]) <= 0.001f)) return "first frame differs from the model pose";
            }
            if (!found) return "animated limb not in the model";
        }
        if (!next) return 0;
        o = next; e = next + nextSize;
    }
}
static void VwDbo(LPCSTR dst)
{
    BYTE* d = 0; DWORD n = 0; if (!BmReadFile(dst, &d, &n)) return;
    g_vwSeen++;
    const char* why = 0; DWORD o = 24, c, at, sz, anim = 0, animSize = 0; int anims = 0; VwLimbs L = { 0, 0, 0 };
    if (n < 32 || memcmp(d, "\x08\0\0\0MAGICDBO", 12)) why = "not a DBO file";
    while (!why && VwChunk(d, o, n, &c, &at, &sz))
    {
        if (c == 1 && !VwReadLimbs(d, at, at + sz, L, 0)) why = "limb data";
        if (c == 2) { anims++; anim = at; animSize = sz; }
    }
    if (!why && (anims != 1 || animSize <= 8)) { free(L.p); free(d); return; }   // no animation: nothing to do
    if (!why)
    {
        DWORD p = anim, e = anim + animSize;
        while (!why && VwChunk(d, p, e, &c, &at, &sz))
        {
            if (c == 203) why = VwCheckAnim(d, at, at + sz, L);
            else if (c != 201 && c != 202) why = "unknown animation set field";
        }
        if (!why && !VwEnd(d, p, e)) why = "damaged animation set";
    }
    free(L.p);
    if (!why)
    {
        DWORD cut = animSize - 8, tail = anim + animSize;
        *(DWORD*)(d + anim - 4) = 8; memset(d + anim, 0, 8); memmove(d + anim + 8, d + tail, n - tail);
        char tmp[MAX_PATH + 8]; _snprintf(tmp, sizeof tmp, "%s.bhtmp", dst);
        HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0); DWORD wr = 0;
        bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, d, n - cut, &wr, 0) && wr == n - cut;
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if (ok && MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING)) { g_vwDone++; g_vwBytes += cut; Log("buildvweap: %s - unused animation removed, %u -> %u bytes", dst, n, n - cut); }
        else { DeleteFileA(tmp); why = "could not rewrite"; }
    }
    if (why) { g_vwKept++; Log("buildvweap: kept as is (%s): %s", why, dst); }
    free(d);
}
static bool VwIs(LPCSTR p)
{
    const char* b = p; for (const char* c = p; *c; c++) if (*c == '/' || *c == 0x5C) b = c + 1;
    return !_stricmp(b, "vweap.dbo");
}
static BOOL WINAPI BmCopy(LPCSTR src, LPCSTR dst, BOOL failIfExists)
{
    BOOL r = g_bmCopyOrig(src, dst, failIfExists);
    if (r && dst && g_buildMips) { const char* d = strrchr(dst, '.'); if (d && !_stricmp(d, ".dds")) BmProcess(dst); }
    if (r && src && dst && g_buildTex && g_btCreate) BtCopied(src, dst);
    if (r && dst && g_buildVweap && VwIs(dst)) VwDbo(dst);
    // the built game's exe is this (patched) engine, which loads BlackHelm.dll: put the DLL and a default ini beside it
    if (r && src && dst)
    {
        const char* sb = strrchr(src, 0x5C); sb = sb ? sb + 1 : src;
        const char* dd = strrchr(dst, '.');
        if (!_stricmp(sb, "FPSC-Game.exe") && dd && !_stricmp(dd, ".exe"))
        {
            char dir[MAX_PATH]; _snprintf(dir, sizeof dir, "%s", dst); char* e = strrchr(dir, 0x5C); if (e) e[1] = 0; else dir[0] = 0;
            char me[MAX_PATH], to[MAX_PATH], ini[MAX_PATH];
            _snprintf(me, sizeof me, "%sBlackHelm.dll", g_dir); _snprintf(to, sizeof to, "%sBlackHelm.dll", dir); _snprintf(ini, sizeof ini, "%sBlackHelm.ini", dir);
            BOOL okDll = g_bmCopyOrig(me, to, FALSE);
            if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES) WritePrivateProfileStringA("BlackHelm", "log", "1", ini);
            Log("buildmips: game exe %s - BlackHelm.dll put beside it: %s", dst, okDll ? "ok" : "FAILED");
        }
    }
    return r;
}
static void BmReport()
{
    if (g_bmBuild && g_bmCopyOrig)
    {
        Log("buildmips: done - %d dds copied, %d got mip chains (+%.0f MB, %.1f s), %d had them, %d kept as is", g_bmDds, g_bmDone, g_bmBytes / 1048576.0, g_bmMs / 1000, g_bmHad, g_bmFail);
        Log("buildtex: done - %d .dbo copied, %d jpg/bmp names, %d DDS made (%.1f MB, %.1f s), %d failed, %d left (no image beside the model or a DDS exists)", g_btDbo, g_btNames, g_btMade, g_btBytes / 1048576.0, g_btMs / 1000, g_btFail, g_btKept);
        Log("buildvweap: done - %d vweap.dbo copied, %d without their animation (-%.1f MB), %d kept as is", g_vwSeen, g_vwDone, g_vwBytes / 1048576.0, g_vwKept);
    }
}
static void BmInstall()
{
    const char* cl = GetCommandLineA();
    g_bmBuild = strstr(cl, " -b") != 0;   // -b / -bl<N>: standalone build
    if (!g_bmBuild || (!g_buildMips && !g_buildTex && !g_buildVweap)) return;
    HMODULE fm = GetModuleHandleA("DBProFileDebug.dll"), dx = LoadLibraryA("d3dx9_31.dll");
    if (!fm || !dx) { Log("buildmips: DBProFileDebug.dll or d3dx9_31.dll not loaded - off"); return; }
    g_bmInfo = (PBmInfo)GetProcAddress(dx, "D3DXGetImageInfoFromFileA");
    g_bmLoad = (PBmLoad)GetProcAddress(dx, "D3DXCreateTextureFromFileExA");
    g_bmSave = (PBmSave)GetProcAddress(dx, "D3DXSaveTextureToFileA");
    if (!g_bmInfo || !g_bmLoad || !g_bmSave) { Log("buildmips: d3dx exports missing - off"); return; }
    if (g_buildTex && !BtInit(dx)) { Log("buildtex: d3dx exports missing - off"); g_buildTex = 0; }
    HookIat((BYTE*)fm, "KERNEL32.dll", "CopyFileA", (void*)BmCopy, (void**)&g_bmCopyOrig);
    Log("buildmips: standalone build (%s) - DDS copied into the build get full mip chains: %d; jpg/bmp model textures made DDS: %d; vweap.dbo without animation: %d", cl, g_buildMips, g_buildTex, g_buildVweap);
}
// test entry: rundll32 BlackHelm.dll,BH_MipsTest <folder>  - processes every .dds under that folder (in place, recursive) as the build would
static void BmWalk(const char* folder)
{
    char pat[MAX_PATH]; _snprintf(pat, sizeof pat, "%s\\*", folder);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char p[MAX_PATH]; _snprintf(p, sizeof p, "%s\\%s", folder, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) BmWalk(p);
        else { const char* d = strrchr(fd.cFileName, '.'); if (d && !_stricmp(d, ".dds")) BmProcess(p); }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
extern "C" void CALLBACK BH_MipsTest(HWND, HINSTANCE, LPSTR folder, int)
{
    _snprintf(g_dir, MAX_PATH, "%s\\", folder); g_log = true;
    Log("buildmips: test pass over %s", folder);
    HMODULE dx = LoadLibraryA("d3dx9_31.dll");
    g_bmInfo = (PBmInfo)GetProcAddress(dx, "D3DXGetImageInfoFromFileA");
    g_bmLoad = (PBmLoad)GetProcAddress(dx, "D3DXCreateTextureFromFileExA");
    g_bmSave = (PBmSave)GetProcAddress(dx, "D3DXSaveTextureToFileA");
    g_bmBuild = true; g_bmCopyOrig = CopyFileA;
    BmWalk(folder);
    BmReport();
}

// test entry: rundll32 BlackHelm.dll,BH_TexTest <folder> - every .dbo under that folder is treated in place as the build would
static void BtWalk(const char* folder)
{
    char pat[MAX_PATH]; _snprintf(pat, sizeof pat, "%s\\*", folder);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char p[MAX_PATH]; _snprintf(p, sizeof p, "%s\\%s", folder, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) BtWalk(p);
        else { const char* d = strrchr(fd.cFileName, '.'); if (d && !_stricmp(d, ".dbo")) { char dir[MAX_PATH]; _snprintf(dir, sizeof dir, "%s\\", folder); BtDbo(p, dir, dir); } }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
extern "C" void CALLBACK BH_TexTest(HWND, HINSTANCE, LPSTR folder, int)
{
    _snprintf(g_dir, MAX_PATH, "%s\\", folder); g_log = true;
    Log("buildtex: test pass over %s", folder);
    HMODULE dx = LoadLibraryA("d3dx9_31.dll");
    g_bmInfo = (PBmInfo)GetProcAddress(dx, "D3DXGetImageInfoFromFileA");
    g_bmSave = (PBmSave)GetProcAddress(dx, "D3DXSaveTextureToFileA");
    BtInit(dx);
    g_bmBuild = true; g_bmCopyOrig = CopyFileA; g_buildMips = 0;
    BtWalk(folder);   // the report comes at process detach
}

// test entry: rundll32 BlackHelm.dll,BH_VweapTest <folder> - every vweap.dbo under that folder is treated in place as the build would
static void VwWalk(const char* folder)
{
    char pat[MAX_PATH]; _snprintf(pat, sizeof pat, "%s\\*", folder);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char p[MAX_PATH]; _snprintf(p, sizeof p, "%s\\%s", folder, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) VwWalk(p); else if (VwIs(p)) VwDbo(p);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
extern "C" void CALLBACK BH_VweapTest(HWND, HINSTANCE, LPSTR folder, int)
{
    _snprintf(g_dir, MAX_PATH, "%s\\", folder); g_log = true;
    Log("buildvweap: test pass over %s", folder);
    VwWalk(folder);
    Log("buildvweap: done - %d vweap.dbo, %d without their animation (-%.1f MB), %d kept as is", g_vwSeen, g_vwDone, g_vwBytes / 1048576.0, g_vwKept);
}
