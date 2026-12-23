// Texture loads (texlog=1): DBProImageDebug loads every image with D3DXCreateTextureFromFileExA (or from memory,
// or into a surface). Each call is timed with its file, size, format and mip/filter arguments; a summary by file
// type and the slowest loads go to the log every 200 loads and when the first frame is drawn.
static int g_texLog = 0;
// texcache (default 1): a repeat load of the same file with the same arguments gets the texture already made
// (AddRef) instead of a new one. The cache holds its own reference only while loads go on: it is emptied once
// 120 frames pass without a texture load, so textures the game frees are freed.
// texfast (default 1): a DDS whose size and format already match and whose file holds the full mip chain is
// copied as it is (filters NONE) instead of being decoded, filtered and compressed again.
static int g_texCache = 1, g_texFast = 1;
// texdisk (default 1): a texture d3dx had to rebuild (resize, mip chain, recompress: over 10 ms) is saved after the
// load as a ready DDS in %LOCALAPPDATA%\BlackHelm	excache, with its file info beside it (.inf). Next start the same
// load (same file, size, date and arguments) is served from that DDS with filters NONE - a plain copy.
static int g_texDisk = 1;
typedef HRESULT (WINAPI* PSaveTex)(LPCSTR, DWORD, void*, const void*);
static PSaveTex g_saveTex; static char g_tdDir[MAX_PATH]; static bool g_tdReady;
static void TdReport(const char* why);   // TexDefault.inc
static LONG g_tdHits, g_tdWrites, g_tdWriteFail; static double g_tdHitMs, g_tdWriteMs;
static void TexNorm(LPCSTR in, char* out);
static void LoadIoReport(); static void LoadIoFrame(); static void ModelLogReport();
static bool TexDiskKey(LPCSTR file, UINT w, UINT h, UINT mips, DWORD fmt, DWORD pool, DWORD filt, DWORD mfilt, char* dds, char* inf)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!g_tdReady || !GetFileAttributesExA(file, GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    char norm[MAX_PATH]; TexNorm(file, norm);
    unsigned long long hsh = 1469598103934665603ull;
    for (const char* p = norm; *p; p++) hsh = (hsh ^ (BYTE)*p) * 1099511628211ull;
    DWORD a[11] = { w, h, mips, fmt, pool, filt, mfilt, fa.nFileSizeLow, fa.nFileSizeHigh, fa.ftLastWriteTime.dwLowDateTime, fa.ftLastWriteTime.dwHighDateTime };
    for (int i = 0; i < 11; i++) for (int b = 0; b < 4; b++) hsh = (hsh ^ ((a[i] >> (8 * b)) & 0xFF)) * 1099511628211ull;
    const char* base = strrchr(norm, 0x5C); base = base ? base + 1 : norm;
    char nm[40]; _snprintf(nm, sizeof nm, "%.24s", base); for (char* p = nm; *p; p++) if (*p == '.' || *p == ' ') *p = '_';
    _snprintf(dds, MAX_PATH, "%s%s_%016llX.dds", g_tdDir, nm, hsh);
    _snprintf(inf, MAX_PATH, "%s%s_%016llX.inf", g_tdDir, nm, hsh);
    return true;
}
static void TexDiskInit()
{
    if (!g_texDisk) return;
    if (HMODULE dx = GetModuleHandleA("d3dx9_31.dll")) g_saveTex = (PSaveTex)GetProcAddress(dx, "D3DXSaveTextureToFileA");
    char la[MAX_PATH]; DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", la, sizeof la);
    if (!g_saveTex || !n || n >= MAX_PATH - 40) { Log("tex: disk cache off (no d3dx save or LOCALAPPDATA)"); return; }
    _snprintf(g_tdDir, sizeof g_tdDir, "%s\\BlackHelm", la); CreateDirectoryA(g_tdDir, 0);
    _snprintf(g_tdDir, sizeof g_tdDir, "%s\\BlackHelm\\texcache\\", la); CreateDirectoryA(g_tdDir, 0);
    g_tdReady = (GetFileAttributesA(g_tdDir) & FILE_ATTRIBUTE_DIRECTORY) != 0 && GetFileAttributesA(g_tdDir) != INVALID_FILE_ATTRIBUTES;
    Log("tex: disk cache %s at %s", g_tdReady ? "on" : "off (folder not made)", g_tdDir);
}
struct TexCacheE { DWORD hash; char path[MAX_PATH]; UINT w, h, mips; DWORD usage, fmt, pool, filt, mfilt, ck; void* tex; BYTE info[28]; char full[MAX_PATH]; DWORD fsize; unsigned long long chash; };
static int g_texSame = 1; static LONG g_tsHits, g_tsRead; static double g_tsMs; static LONGLONG g_tsBytes;
static TexCacheE* g_tc; static int g_tcN; static LONG g_tcHits, g_tcFast, g_tcSkip; static double g_tcFastMs; static LONG g_texLastLoadFrame;
typedef HRESULT (WINAPI* PTexFile)(void*, LPCSTR, UINT, UINT, UINT, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, void*, void*, void**);
typedef HRESULT (WINAPI* PTexMem)(void*, const void*, UINT, UINT, UINT, UINT, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, void*, void*, void**);
typedef HRESULT (WINAPI* PSurfFile)(void*, const void*, const RECT*, LPCSTR, const RECT*, DWORD, DWORD, void*);
static PTexFile g_texFileOrig; static PTexMem g_texMemOrig; static PSurfFile g_surfFileOrig;
struct TexInfo { UINT w, h, depth, mips; DWORD fmt, res, imgfmt; };   // D3DXIMAGE_INFO
struct TexKind { char ext[8]; LONG n; double ms; double mb; };
static TexKind g_tk[16]; static int g_tkN; static double g_texMs; static LONG g_texN;
struct TexSlow { double ms; char name[96]; UINT w, h, srcMips; DWORD srcFmt, fmt; int mips; DWORD filt, mfilt; };
static TexSlow g_ts[12];
static CRITICAL_SECTION g_texCs; static bool g_texReported;
struct TexSeen { DWORD hash; LONG n; double ms; char name[72]; };
static TexSeen g_txSeen[16384]; static LONG g_seenUnique, g_seenRepeat; static double g_seenRepeatMs;
static DWORD g_argW[4], g_argH[4], g_argUsage, g_argPool, g_argFmtDefault; static LONG g_argNotDefaultSize, g_argSameSize, g_ddsFullMips, g_ddsNoMips;
static void TexSeenNote(LPCSTR file, double ms)
{
    if (!file) return;
    DWORD h = 2166136261u; for (const char* p = file; *p; p++) h = (h ^ (BYTE)tolower(*p)) * 16777619u;
    if (!h) h = 1;
    for (DWORD i = h & 16383, k = 0; k < 16384; k++, i = (i + 1) & 16383)
    {
        if (g_txSeen[i].hash == h) { g_txSeen[i].n++; g_txSeen[i].ms += ms; g_seenRepeat++; g_seenRepeatMs += ms; return; }
        if (!g_txSeen[i].hash)
        {
            g_txSeen[i].hash = h; g_txSeen[i].n = 1; g_txSeen[i].ms = ms; g_seenUnique++;
            size_t L = strlen(file); _snprintf(g_txSeen[i].name, sizeof g_txSeen[i].name, "%s", L > 70 ? file + L - 70 : file);
            return;
        }
    }
}

static void TexReport(const char* why)
{
    EnterCriticalSection(&g_texCs);
    Log("tex: %s - %d loads, %.0f ms in d3dx | distinct files %d, repeat loads %d (%.0f ms)", why, g_texN, g_texMs, g_seenUnique, g_seenRepeat, g_seenRepeatMs);
    Log("tex:   args: size given (not D3DX_DEFAULT) %d, equal to file size %d | dds with full mip chain in file %d, dds without mips %d | last usage %X pool %d",
        g_argNotDefaultSize, g_argSameSize, g_ddsFullMips, g_ddsNoMips, g_argUsage, g_argPool);
    {
        static int top[15]; int nt = 0;
        for (int i = 0; i < 16384; i++)
        {
            if (g_txSeen[i].n < 2) continue;
            int p = nt < 15 ? nt++ : 14;
            if (nt == 15 && p == 14 && g_txSeen[top[14]].n >= g_txSeen[i].n) continue;
            top[p] = i;
            while (p > 0 && g_txSeen[top[p - 1]].n < g_txSeen[top[p]].n) { int x = top[p]; top[p] = top[p - 1]; top[p - 1] = x; p--; }
        }
        for (int k = 0; k < nt; k++) Log("tex:   repeated x%-4d %7.0f ms  %s", g_txSeen[top[k]].n, g_txSeen[top[k]].ms, g_txSeen[top[k]].name);
    }
    for (int i = 0; i < g_tkN; i++)
        Log("tex:   %-5s %4d loads, %7.0f ms (%.1f ms each), %.0f MB pixels", g_tk[i].ext, g_tk[i].n, g_tk[i].ms, g_tk[i].ms / g_tk[i].n, g_tk[i].mb);
    for (int i = 0; i < 12 && g_ts[i].ms > 0; i++)
        Log("tex:   slow %6.1f ms %s %ux%u src fmt %08X mips %u -> fmt %08X mips %d filter %08X mipfilter %08X",
            g_ts[i].ms, g_ts[i].name, g_ts[i].w, g_ts[i].h, g_ts[i].srcFmt, g_ts[i].srcMips, g_ts[i].fmt, g_ts[i].mips, g_ts[i].filt, g_ts[i].mfilt);
    LeaveCriticalSection(&g_texCs);
}
static void TexNote(LPCSTR file, double ms, const TexInfo* inf, DWORD fmt, int mips, DWORD filt, DWORD mfilt)
{
    const char* dot = file ? strrchr(file, '.') : 0;
    char ext[8]; _snprintf(ext, sizeof ext, "%s", dot ? dot + 1 : (file ? "?" : "mem")); _strlwr(ext);
    EnterCriticalSection(&g_texCs);
    int k = 0; while (k < g_tkN && strcmp(g_tk[k].ext, ext)) k++;
    if (k == g_tkN && g_tkN < 16) { strcpy(g_tk[g_tkN].ext, ext); g_tk[g_tkN].n = 0; g_tk[g_tkN].ms = g_tk[g_tkN].mb = 0; g_tkN++; }
    if (k < g_tkN) { g_tk[k].n++; g_tk[k].ms += ms; if (inf) g_tk[k].mb += inf->w * (double)inf->h * 4 / 1048576.0; }
    g_texN++; g_texMs += ms;
    int s = 11; if (ms > g_ts[s].ms)
    {
        while (s > 0 && ms > g_ts[s - 1].ms) { g_ts[s] = g_ts[s - 1]; s--; }
        TexSlow& t = g_ts[s]; t.ms = ms;
        const char* b = file ? strrchr(file, 0x5C) : 0; _snprintf(t.name, sizeof t.name, "%s", b ? b + 1 : (file ? file : "(memory)"));
        t.w = inf ? inf->w : 0; t.h = inf ? inf->h : 0; t.srcFmt = inf ? inf->fmt : 0; t.srcMips = inf ? inf->mips : 0;
        t.fmt = fmt; t.mips = mips; t.filt = filt; t.mfilt = mfilt;
    }
    LeaveCriticalSection(&g_texCs);
    if (g_texN % 200 == 0) TexReport("so far");
}
static double TexMs(LARGE_INTEGER a) { LARGE_INTEGER b, f; QueryPerformanceCounter(&b); QueryPerformanceFrequency(&f); return (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart; }

typedef HRESULT (WINAPI* PImgInfo)(LPCSTR, void*);
static PImgInfo g_imgInfo;
static void TexNorm(LPCSTR in, char* out)   // lower case, slash -> backslash, repeated separators collapsed
{
    int k = 0;
    for (const char* p = in; *p && k < MAX_PATH - 1; p++)
    {
        char c = (char)tolower((BYTE)*p); if (c == '/') c = 0x5C;
        if (c == 0x5C && k && out[k - 1] == 0x5C) continue;
        out[k++] = c;
    }
    out[k] = 0;
}
static DWORD TexHash(LPCSTR norm) { DWORD h = 2166136261u; for (const char* p = norm; *p; p++) h = (h ^ (BYTE)*p) * 16777619u; return h ? h : 1; }
static void TexCacheFlush()
{
    EnterCriticalSection(&g_texCs);
    int n = g_tcN;
    for (int i = 0; i < g_tcN; i++) if (g_tc[i].tex) { IUnknown* u = (IUnknown*)g_tc[i].tex; u->Release(); }
    g_tcN = 0;
    LeaveCriticalSection(&g_texCs);
    if (g_tdReady) Log("tex: disk cache: %d loads served from it (%.0f ms), %d textures written (%.0f ms), %d write failures", g_tdHits, g_tdHitMs, g_tdWrites, g_tdWriteMs, g_tdWriteFail);
    if (n) Log("tex: cache emptied (%d textures, %d repeat loads served, %d dds copied as is (%d of them smaller level) in %.0f ms)", n, g_tcHits, g_tcFast, g_tcSkip, g_tcFastMs);
    if (n) TdReport("after loading");
    if (n && g_texSame) Log("tex: same contents under another name: %d textures shared (%.1f MB of files), %d compared in full, %.0f ms", g_tsHits, g_tsBytes / 1048576.0, g_tsRead, g_tsMs);
}
static void TexFrame() { if (g_tcN && g_frameTotal - g_texLastLoadFrame > 120) TexCacheFlush(); }
static bool BmReadFile(LPCSTR p, BYTE** data, DWORD* n);   // BuildMips.inc
#include "TexDefault.inc"
// texsame (default 1): the same picture often lies in the game under several names (lightpost_01_D2.dds = 1seg_arch.dds =
// 2seg_arch.dds). While the cache above is alive, a file of the same size, loaded with the same arguments as one already
// loaded, is compared with it (a quick key, then byte by byte) and gets that texture (AddRef) if the contents are equal.
static unsigned long long TexDataHash(const BYTE* d, DWORD n)
{
    unsigned long long h = 1469598103934665603ull ^ n; DWORD i = 0;
    for (; i + 8 <= n; i += 8) { h = (h ^ *(const unsigned long long*)(d + i)) * 1099511628211ull; h ^= h >> 29; }
    for (; i < n; i++) h = (h ^ d[i]) * 1099511628211ull;
    return h ? h : 1;
}
static bool TexSameArgs(const TexCacheE& a, const TexCacheE& b)
{
    return a.w == b.w && a.h == b.h && a.mips == b.mips && a.usage == b.usage && a.fmt == b.fmt && a.pool == b.pool && a.filt == b.filt && a.mfilt == b.mfilt && a.ck == b.ck;
}
// 24 KB of the file (three places) as a quick key: only files with equal keys are read whole
static unsigned long long TexSampleHash(LPCSTR path, DWORD size)
{
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (f == INVALID_HANDLE_VALUE) return 0;
    static BYTE b[24576]; DWORD n = 0; bool ok = true;
    for (int i = 0; i < 3 && ok; i++)
    {
        DWORD rd = 0, at = size > sizeof b ? (DWORD)((unsigned long long)(size - 8192) * i / 2) : n; if (at >= size) break;
        ok = SetFilePointer(f, at, 0, FILE_BEGIN) == at && ReadFile(f, b + n, 8192, &rd, 0); n += rd;
    }
    CloseHandle(f);
    return ok ? TexDataHash(b, n) : 0;
}
// q: arguments, full path and size of the file about to be loaded; returns the index of an equal one in the cache or -1 (g_texCs held)
static int TexFindSame(TexCacheE& q)
{
    int found = -1; BYTE* d = 0; DWORD n = 0;
    for (int i = 0; i < g_tcN && found < 0; i++)
    {
        TexCacheE& e = g_tc[i];
        if (e.fsize != q.fsize || !e.full[0] || !TexSameArgs(e, q)) continue;
        if (!q.chash && !(q.chash = TexSampleHash(q.full, q.fsize))) return -1;
        if (!e.chash && !(e.chash = TexSampleHash(e.full, e.fsize))) { e.full[0] = 0; continue; }
        if (e.chash != q.chash) continue;
        if (!d && !BmReadFile(q.full, &d, &n)) return -1;
        BYTE* o = 0; DWORD on = 0; if (!BmReadFile(e.full, &o, &on)) { e.full[0] = 0; continue; }
        g_tsRead++;
        if (on == n && n == q.fsize && !memcmp(o, d, n)) found = i;
        free(o);
    }
    free(d);
    return found;
}
static HRESULT WINAPI TexFileHook(void* dev, LPCSTR file, UINT w, UINT h, UINT mips, DWORD usage, DWORD fmt, DWORD pool, DWORD filt, DWORD mfilt, DWORD ck, void* info, void* pal, void** out)
{
    TexInfo local; if (!info) info = &local; memset(info, 0, sizeof(TexInfo));
    g_texLastLoadFrame = g_frameTotal;
    DWORD hash = 0; char norm[MAX_PATH];
    if (g_texCache && file && !pal && out && strlen(file) < MAX_PATH)
    {
        TexNorm(file, norm); hash = TexHash(norm);
        EnterCriticalSection(&g_texCs);
        for (int i = 0; i < g_tcN; i++)
        {
            TexCacheE& e = g_tc[i];
            if (e.hash == hash && e.w == w && e.h == h && e.mips == mips && e.usage == usage && e.fmt == fmt && e.pool == pool &&
                e.filt == filt && e.mfilt == mfilt && e.ck == ck && !strcmp(e.path, norm))
            {
                ((IUnknown*)e.tex)->AddRef(); *out = e.tex; memcpy(info, e.info, sizeof(TexInfo)); g_tcHits++;
                LeaveCriticalSection(&g_texCs);
                if (g_texLog) TexNote(file, 0, (TexInfo*)info, fmt, (int)mips, filt, mfilt);
                return S_OK;
            }
        }
        LeaveCriticalSection(&g_texCs);
    }
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    static TexCacheE q; memset(&q, 0, sizeof q);   // loads come from the game's main thread only
    WIN32_FILE_ATTRIBUTE_DATA qa;
    if (hash && g_texSame && usage == 0 && GetFileAttributesExA(file, GetFileExInfoStandard, &qa) && !qa.nFileSizeHigh && GetFullPathNameA(file, MAX_PATH, q.full, 0) < MAX_PATH)
    {
        q.w = w; q.h = h; q.mips = mips; q.usage = usage; q.fmt = fmt; q.pool = pool; q.filt = filt; q.mfilt = mfilt; q.ck = ck; q.fsize = qa.nFileSizeLow;
        EnterCriticalSection(&g_texCs);
        int i = TexFindSame(q);
        if (i >= 0)
        {
            q.tex = g_tc[i].tex; q.hash = hash; strcpy(q.path, norm); memcpy(q.info, g_tc[i].info, sizeof(TexInfo));
            ((IUnknown*)q.tex)->AddRef(); *out = q.tex; memcpy(info, q.info, sizeof(TexInfo)); g_tsHits++; g_tsBytes += q.fsize;
            if (g_texLog) Log("tex: %s has the same contents as %s - shared", norm, g_tc[i].path);
            if (g_tcN < 4096) { ((IUnknown*)q.tex)->AddRef(); g_tc[g_tcN++] = q; }
        }
        LeaveCriticalSection(&g_texCs);
        g_tsMs += TexMs(t0);
        if (i >= 0) { if (g_texLog) TexNote(file, TexMs(t0), (TexInfo*)info, fmt, (int)mips, filt, mfilt); return S_OK; }
    }
    DWORD f2 = filt, m2 = mfilt; bool fast = false;
    if (g_texFast && g_imgInfo && file && usage == 0)
    {
        const char* dot = strrchr(file, '.');
        TexInfo fi; memset(&fi, 0, sizeof fi);
        if (dot && !_stricmp(dot, ".dds") && g_imgInfo(file, &fi) == S_OK && fi.imgfmt == 4 && fi.res == 3 /* D3DRTYPE_TEXTURE */)
        {
            UINT full = 1; for (UINT m = fi.w > fi.h ? fi.w : fi.h; m > 1; m >>= 1) full++;
            // the game asks for the file size, or for it halved k times (texture quality): with the whole mip chain
            // in the file, level k is already there - skip k levels (D3DX_SKIP_DDS_MIP_LEVELS) and copy the rest
            int skip = -1;
            if ((w == 0 || w == 0xFFFFFFFF) && (h == 0 || h == 0xFFFFFFFF)) skip = 0;
            else for (int k = 0; k < 8 && (fi.w >> k) && (fi.h >> k); k++) if (w == (fi.w >> k) && h == (fi.h >> k)) { skip = k; break; }
            bool fmtOk = fmt == 0 || fmt == fi.fmt;
            bool mipOk = fi.mips == full && (mips == 0 || mips == 0xFFFFFFFF);
            if (skip >= 0 && fmtOk && mipOk) { f2 = 1; m2 = ((DWORD)skip << 26) | 1; fast = true; g_tcSkip += skip > 0; }
        }
    }
    char tdDds[MAX_PATH], tdInf[MAX_PATH]; bool tdKey = false;
    if (g_tdReady && !fast && file && !pal && out && ck == 0 && usage == 0)
    {
        tdKey = TexDiskKey(file, w, h, mips, fmt, pool, filt, mfilt, tdDds, tdInf);
        HANDLE fi = tdKey ? CreateFileA(tdInf, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0) : INVALID_HANDLE_VALUE;
        if (fi != INVALID_HANDLE_VALUE)
        {
            BYTE saved[sizeof(TexInfo)]; DWORD rd = 0;
            BOOL ok = ReadFile(fi, saved, sizeof saved, &rd, 0) && rd == sizeof saved; CloseHandle(fi);
            TexInfo tmp;
            if (ok && TdLoad(dev, tdDds, w, h, mips, usage, fmt, pool, 1, 1, 0, &tmp, 0, out) == S_OK && *out)
            {
                memcpy(info, saved, sizeof saved); g_tdHits++; g_tdHitMs += TexMs(t0);
                if (hash)
                {
                    EnterCriticalSection(&g_texCs);
                    if (!g_tc) g_tc = (TexCacheE*)calloc(4096, sizeof(TexCacheE));
                    if (g_tc && g_tcN < 4096)
                    {
                        TexCacheE& e = g_tc[g_tcN++]; e = q;
                        e.hash = hash; strcpy(e.path, norm); e.w = w; e.h = h; e.mips = mips; e.usage = usage; e.fmt = fmt; e.pool = pool;
                        e.filt = filt; e.mfilt = mfilt; e.ck = ck; e.tex = *out; ((IUnknown*)e.tex)->AddRef(); memcpy(e.info, info, sizeof(TexInfo));
                    }
                    LeaveCriticalSection(&g_texCs);
                }
                if (g_texLog) TexNote(file, TexMs(t0), (TexInfo*)info, fmt, (int)mips, filt, mfilt);
                return S_OK;
            }
        }
    }
    // a load that goes to the disk cache is saved from the texture, so it stays MANAGED this once
    HRESULT hr = (tdKey ? g_texFileOrig : TdLoad)(dev, file, w, h, mips, usage, fmt, pool, f2, m2, ck, info, pal, out);
    if (tdKey && hr == S_OK && *out && TexMs(t0) > 10)
    {
        LARGE_INTEGER w0; QueryPerformanceCounter(&w0);
        char tmpDds[MAX_PATH]; _snprintf(tmpDds, sizeof tmpDds, "%s.tmp.dds", tdDds);
        if (g_saveTex(tmpDds, 4 /* D3DXIFF_DDS */, *out, 0) == S_OK && MoveFileExA(tmpDds, tdDds, MOVEFILE_REPLACE_EXISTING))
        {
            HANDLE fo = CreateFileA(tdInf, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0); DWORD wr = 0;
            if (fo != INVALID_HANDLE_VALUE) { WriteFile(fo, info, sizeof(TexInfo), &wr, 0); CloseHandle(fo); }
            if (wr == sizeof(TexInfo)) g_tdWrites++; else { DeleteFileA(tdInf); g_tdWriteFail++; }
        }
        else { DeleteFileA(tmpDds); g_tdWriteFail++; }
        g_tdWriteMs += TexMs(w0);
    }
    if (fast) { g_tcFast++; g_tcFastMs += TexMs(t0); }
    static LONG s_chk;
    if (fast && g_texLog && hr == S_OK && *out && s_chk < 6 && (m2 >> 26))
    {
        s_chk++;
        void** vt = *(void***)*out;
        DWORD lv = ((DWORD (__stdcall*)(void*))vt[13])(*out);
        struct { DWORD fmt, type, usage, pool, ms, mq, w, h; } d = { 0 };
        ((HRESULT (__stdcall*)(void*, UINT, void*))vt[17])(*out, 0, &d);
        Log("tex: check %s asked %ux%u -> got %ux%u, %u levels, fmt %08X, skip %u, %.1f ms", file, w, h, d.w, d.h, lv, d.fmt, m2 >> 26, TexMs(t0));
    }
    if (g_texLog > 1 && TexMs(t0) > 100) { TexInfo* in = (TexInfo*)info; Log("tex: slow %.0f ms %s | args %ux%u mips %d usage %X fmt %08X pool %d ck %08X | file %ux%u mips %u fmt %08X res %u type %u | fast %d imginfo %p",
        TexMs(t0), file, w, h, (int)mips, usage, fmt, pool, ck, in->w, in->h, in->mips, in->fmt, in->res, in->imgfmt, fast, g_imgInfo); }
    if (hash && hr == S_OK && *out)
    {
        EnterCriticalSection(&g_texCs);
        if (!g_tc) g_tc = (TexCacheE*)calloc(4096, sizeof(TexCacheE));
        if (g_tc && g_tcN < 4096)
        {
            TexCacheE& e = g_tc[g_tcN++]; e = q;
            e.hash = hash; strcpy(e.path, norm); e.w = w; e.h = h; e.mips = mips; e.usage = usage; e.fmt = fmt; e.pool = pool;
            e.filt = filt; e.mfilt = mfilt; e.ck = ck; e.tex = *out; ((IUnknown*)e.tex)->AddRef(); memcpy(e.info, info, sizeof(TexInfo));
        }
        LeaveCriticalSection(&g_texCs);
    }
    if (!g_texLog) return hr;
    double ms = TexMs(t0);
    TexInfo* in = (TexInfo*)info;
    EnterCriticalSection(&g_texCs);
    TexSeenNote(file, ms);
    g_argUsage = usage; g_argPool = pool;
    if (w != 0 && w != 0xFFFFFFFF && w != 0xFFFFFFFE) { g_argNotDefaultSize++; if (w == in->w && h == in->h) g_argSameSize++; }
    if (in->imgfmt == 4 /* D3DXIFF_DDS */) { UINT full = 1; for (UINT m = in->w > in->h ? in->w : in->h; m > 1; m >>= 1) full++; if (in->mips >= full) g_ddsFullMips++; else if (in->mips <= 1) g_ddsNoMips++; }
    LeaveCriticalSection(&g_texCs);
    TexNote(file, ms, in, fmt, (int)mips, filt, mfilt);
    return hr;
}
static HRESULT WINAPI TexMemHook(void* dev, const void* src, UINT sz, UINT w, UINT h, UINT mips, DWORD usage, DWORD fmt, DWORD pool, DWORD filt, DWORD mfilt, DWORD ck, void* info, void* pal, void** out)
{
    TexInfo local; if (!info) info = &local; memset(info, 0, sizeof(TexInfo));
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    HRESULT hr = g_texMemOrig(dev, src, sz, w, h, mips, usage, fmt, pool, filt, mfilt, ck, info, pal, out);
    TexNote(0, TexMs(t0), (TexInfo*)info, fmt, (int)mips, filt, mfilt);
    return hr;
}
// ---- surfcache=1: D3DXLoadSurfaceFromFileA of the same image file is decoded once ----
// Weapon models load their JPG textures through D3DXLoadSurfaceFromFileA again and again (Hand_D.JPG 1024x1024,
// 25-47 ms per decode, 208 loads, ~1.1 s for CloseContacts). The first load of a non-DDS file also decodes it, exactly
// (filter NONE, no color key), into a system-memory surface of the file's own size and format; this and every later
// load of that file is D3DXLoadSurfaceFromSurface from it with the caller's rectangles, filter and color key, which is
// what LoadSurfaceFromFile does after decoding. (A cache of the finished pixels was tried and dropped: the repeats go to
// mip levels of different sizes, so no two loads had the same destination.) Key: normalized path + file size + write time. Dropped 120 frames
// after the last surface load; at most 160 MB kept. surfcheck=N: the first N cached loads are also done the original
// way and compared byte for byte (if the destination can be locked).
static int g_surfCache = 1, g_surfCheck = 0;
typedef HRESULT (WINAPI* PSurfSurf)(void*, const void*, const RECT*, void*, const void*, const RECT*, DWORD, DWORD);
static PSurfSurf g_surfFromSurf;
struct SurfE { DWORD hash; char norm[MAX_PATH]; DWORD size; FILETIME t; void* surf; TexInfo info; DWORD bytes; };
static SurfE* g_sf; static int g_sfN, g_sfCap;
 static DWORD g_scBytes; static LONG g_scLastFrame, g_scHits, g_scMiss, g_scChecks, g_scCheckBad, g_scUncached; static double g_scHitMs, g_scMissMs;
static ULONG SurfRelease(void* s) { return ((ULONG(__stdcall*)(void*))(*(void***)s)[2])(s); }
static void SurfStats(const char* why)
{
    Log("surfcache %s: " "%d files kept %.1f MB; loads from memory %d (%.0f ms), decoded %d (%.0f ms), not cacheable %d; checks %d, differing %d", why,
        g_sfN, g_scBytes / 1048576.0, g_scHits, g_scHitMs, g_scMiss, g_scMissMs, g_scUncached, g_scChecks, g_scCheckBad);
}
static void SurfFlush()
{
    if (!g_sfN) return;
    if (0) Log("surfcache: %d files kept %.1f MB; loads from memory %d (%.0f ms), decoded %d (%.0f ms), not cacheable %d; checks %d, differing %d",
        g_sfN, g_scBytes / 1048576.0, g_scHits, g_scHitMs, g_scMiss, g_scMissMs, g_scUncached, g_scChecks, g_scCheckBad);
    SurfStats("released");
    for (int i = 0; i < g_sfN; i++) if (g_sf[i].surf) SurfRelease(g_sf[i].surf);
    g_sfN = 0; g_scBytes = 0; g_scHits = g_scMiss = g_scUncached = 0; g_scHitMs = g_scMissMs = 0;
}
static bool SurfCompare(void* dst, const void* pal, const RECT* dr, LPCSTR file, const RECT* sr, DWORD filt, DWORD ck)
{
    typedef HRESULT (__stdcall* PDesc)(void*, DWORD*); typedef HRESULT (__stdcall* PLock)(void*, void*, const RECT*, DWORD); typedef HRESULT (__stdcall* PUnlock)(void*);
    void** vt = *(void***)dst; DWORD desc[8]; if (((PDesc)vt[12])(dst, desc) != S_OK) return true;
    struct { INT pitch; BYTE* bits; } lr;
    if (((PLock)vt[13])(dst, &lr, 0, 0x10 /*READONLY*/) != S_OK) return true;
    DWORD rows = desc[0] >= 0x31545844 ? (desc[7] + 3) / 4 : desc[7], n = (DWORD)abs(lr.pitch) * rows; BYTE* a = (BYTE*)malloc(n); if (a) memcpy(a, lr.bits, n);
    ((PUnlock)vt[14])(dst);
    if (!a) return true;
    g_surfFileOrig(dst, pal, dr, file, sr, filt, ck, 0);
    bool same = true;
    if (((PLock)vt[13])(dst, &lr, 0, 0x10) == S_OK) { same = !memcmp(a, lr.bits, n); ((PUnlock)vt[14])(dst); }
    free(a); g_scChecks++;
    if (!same) { g_scCheckBad++; Log("surfcache: CHECK DIFFERS %s (format %08lx %lux%lu filter %08lx key %08lx)", file, desc[0], desc[6], desc[7], filt, ck); }
    return same;
}
static HRESULT SurfCached(void* dst, const void* pal, const RECT* dr, LPCSTR file, const RECT* sr, DWORD filt, DWORD ck, void* info, bool* handled)
{
    *handled = false;
    if (g_surfCheck && file && dst)
    {
        DWORD d[8] = {0}; ((HRESULT(__stdcall*)(void*, DWORD*))(*(void***)dst)[12])(dst, d);
        Log("surfcache: load %s filter %08lx key %08lx -> format %lu pool %lu %lux%lu", file, filt, ck, d[0], d[3], d[6], d[7]);
    }
    if (!g_surfCache || !g_surfFromSurf || !dst || !file || strlen(file) >= MAX_PATH) return S_OK;
    const char* ext = strrchr(file, '.'); if (ext && !_stricmp(ext, ".dds")) return S_OK;
    char norm[MAX_PATH]; TexNorm(file, norm); DWORD h = TexHash(norm);
    WIN32_FILE_ATTRIBUTE_DATA fa; if (!GetFileAttributesExA(file, GetFileExInfoStandard, &fa)) return S_OK;
    g_scLastFrame = g_frameTotal;
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    SurfE* e = 0;
    for (int i = 0; i < g_sfN; i++)
        if (g_sf[i].hash == h && g_sf[i].size == fa.nFileSizeLow && !CompareFileTime(&g_sf[i].t, &fa.ftLastWriteTime) && !strcmp(g_sf[i].norm, norm)) { e = &g_sf[i]; break; }
    bool miss = !e;
    if (!e)
    {
        TexInfo ii; if (!g_imgInfo || g_imgInfo(file, &ii) != S_OK) return S_OK;
        DWORD bpp = (ii.fmt == 21 || ii.fmt == 22 || ii.fmt == 20) ? 4 : 0;   // A8R8G8B8, X8R8G8B8, R8G8B8 decoded as 32-bit
        if (!bpp || ii.w == 0 || ii.h == 0 || ii.w > 4096 || ii.h > 4096) { g_scUncached++; return S_OK; }
        DWORD bytes = ii.w * ii.h * 4;
        if (g_scBytes + bytes > 160u * 1048576u) { g_scUncached++; return S_OK; }
        void* dev = 0; typedef HRESULT (__stdcall* PGetDev)(void*, void**);
        if (((PGetDev)(*(void***)dst)[3])(dst, &dev) != S_OK || !dev) return S_OK;
        typedef HRESULT (__stdcall* PCreateOff)(void*, UINT, UINT, DWORD, DWORD, void**, HANDLE*);
        void* s = 0; DWORD fmt = ii.fmt == 20 ? 22 : ii.fmt;
        HRESULT hr = ((PCreateOff)(*(void***)dev)[36])(dev, ii.w, ii.h, fmt, 2 /*SYSTEMMEM*/, &s, 0);
        SurfRelease(dev);
        if (hr != S_OK || !s) { g_scUncached++; return S_OK; }
        if (g_surfFileOrig(s, 0, 0, file, 0, 1 /*D3DX_FILTER_NONE*/, 0, 0) != S_OK) { SurfRelease(s); g_scUncached++; return S_OK; }
        if (g_sfN == g_sfCap) { g_sfCap = g_sfCap ? g_sfCap * 2 : 64; g_sf = (SurfE*)realloc(g_sf, g_sfCap * sizeof(SurfE)); }
        e = &g_sf[g_sfN++]; e->hash = h; strcpy(e->norm, norm); e->size = fa.nFileSizeLow; e->t = fa.ftLastWriteTime; e->surf = s; e->info = ii; e->bytes = bytes;
        g_scBytes += bytes;
        if (g_surfCheck) Log("surfcache: decoded %s %ux%u", file, ii.w, ii.h);
    }
    HRESULT hr = g_surfFromSurf(dst, pal, dr, e->surf, 0, sr, filt, ck);
    if (hr != S_OK) { if (g_surfCheck) Log("surfcache: from-surface failed %08lx %s", hr, file); return S_OK; }   // not handled: caller falls back to the original
    if (info) memcpy(info, &e->info, sizeof(TexInfo));
    *handled = true;
    double ms = TexMs(t0); if (miss) { g_scMiss++; g_scMissMs += ms; } else { g_scHits++; g_scHitMs += ms; }
    if (g_scChecks < g_surfCheck) SurfCompare(dst, pal, dr, file, sr, filt, ck);
    return hr;
}
static HRESULT WINAPI SurfFileHook(void* dst, const void* pal, const RECT* dr, LPCSTR file, const RECT* sr, DWORD filt, DWORD ck, void* info)
{
    TexInfo local; void* inf = info ? info : &local; memset(inf, 0, sizeof(TexInfo));
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    bool handled; HRESULT hr = SurfCached(dst, pal, dr, file, sr, filt, ck, inf, &handled);
    if (!handled) hr = g_surfFileOrig(dst, pal, dr, file, sr, filt, ck, inf);
    if (g_surfCheck >= 2 && hr == S_OK && file && dst)   // diag: dump what the engine got, one file per destination size
    {
        DWORD d[8] = {0}; void** vt = *(void***)dst; ((HRESULT(__stdcall*)(void*, DWORD*))vt[12])(dst, d);
        struct { INT pitch; BYTE* bits; } lr;
        if (d[0] == 21 && ((HRESULT(__stdcall*)(void*, void*, const RECT*, DWORD))vt[13])(dst, &lr, 0, 0x10) == S_OK)
        {
            char dir[MAX_PATH], name[MAX_PATH], path[MAX_PATH]; _snprintf(dir, sizeof dir, "%sbh_surfdump", g_dir); CreateDirectoryA(dir, 0);
            _snprintf(name, sizeof name, "%s", file); for (char* c = name; *c; c++) if (*c == 0x5C || *c == '/' || *c == ':') *c = '_';
            _snprintf(path, sizeof path, "%s/%s_%lu.raw", dir, name, d[6]);
            FILE* f = fopen(path, "wb"); if (f) { for (DWORD y = 0; y < d[7]; y++) fwrite(lr.bits + y * lr.pitch, 4, d[6], f); fclose(f); }
            ((HRESULT(__stdcall*)(void*))vt[14])(dst);
        }
    }
    if (g_texLog) { char tag[MAX_PATH + 8]; _snprintf(tag, sizeof tag, "%s.surface", file ? file : "(null)"); TexNote(tag, TexMs(t0), (TexInfo*)inf, 0, 0, filt, 0); }
    return hr;
}
static void TexFirstFrame() { if (g_texLog && g_texN) TexReport("level loaded (first frame drawn)"); FsReport(); FxLoadReport(); SsReport(); LoadIoReport(); ModelLogReport(); if (g_surfCache) SurfStats("at first frame"); }
static void TexFramePublic() { TexFrame(); if (g_sfN && g_frameTotal - g_scLastFrame > 120) SurfFlush(); LoadIoFrame(); }
static void TexInstall()
{
    if (!g_texLog && !g_texCache && !g_texFast && !g_texDisk && !g_surfCache) return;
    InitializeCriticalSection(&g_texCs);
    TexDiskInit();
    if (HMODULE dx = GetModuleHandleA("d3dx9_31.dll")) g_imgInfo = (PImgInfo)GetProcAddress(dx, "D3DXGetImageInfoFromFileA");
    HMODULE im = GetModuleHandleA("DBProImageDebug.dll");
    if (!im) { Log("tex: DBProImageDebug.dll not loaded"); return; }
    HookIat((BYTE*)im, "d3dx9_31.dll", "D3DXCreateTextureFromFileExA", (void*)TexFileHook, (void**)&g_texFileOrig);
    if (g_texLog) HookIat((BYTE*)im, "d3dx9_31.dll", "D3DXCreateTextureFromFileInMemoryEx", (void*)TexMemHook, (void**)&g_texMemOrig);
    if (g_texLog || g_surfCache)
    {
        if (HMODULE dx = GetModuleHandleA("d3dx9_31.dll")) g_surfFromSurf = (PSurfSurf)GetProcAddress(dx, "D3DXLoadSurfaceFromSurface");
        HookIat((BYTE*)im, "d3dx9_31.dll", "D3DXLoadSurfaceFromFileA", (void*)SurfFileHook, (void**)&g_surfFileOrig);
    }
    Log("tex: texture loads hooked: timing %d, repeat cache %d, dds copied as is %d, surface cache %d", g_texLog, g_texCache, g_texFast, g_surfCache);
}
