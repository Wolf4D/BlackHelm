// Code placed in the slack of the DBPro exe stub's .text (VA 0x415400+). No relocations allowed:
// imports and stub functions are called through absolute addresses, strings live at fixed addresses (STR_*).
#include <windows.h>
#define IMP(t, a) (*(t*)(a))
typedef DWORD (WINAPI* tGetModuleFileNameA)(HMODULE, LPSTR, DWORD);
typedef HANDLE (WINAPI* tFindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA);
typedef BOOL (WINAPI* tFindNextFileA)(HANDLE, LPWIN32_FIND_DATAA);
typedef BOOL (WINAPI* tFindClose)(HANDLE);
typedef BOOL (WINAPI* tCreateDirectoryA)(LPCSTR, LPSECURITY_ATTRIBUTES);
typedef HANDLE (WINAPI* tCreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI* tCloseHandle)(HANDLE);
typedef BOOL (WINAPI* tDeleteFileA)(LPCSTR);
typedef int (__cdecl* twsprintfA)(LPSTR, LPCSTR, ...);
#define pGetModuleFileNameA IMP(tGetModuleFileNameA, 0x416048)
#define pFindFirstFileA IMP(tFindFirstFileA, 0x416050)
#define pFindNextFileA IMP(tFindNextFileA, 0x4160dc)
#define pFindClose IMP(tFindClose, 0x4160cc)
#define pCreateDirectoryA IMP(tCreateDirectoryA, 0x4160fc)
#define pCreateFileA IMP(tCreateFileA, 0x41604c)
#define pCloseHandle IMP(tCloseHandle, 0x416018)
#define pDeleteFileA IMP(tDeleteFileA, 0x416038)
#define pwsprintfA IMP(twsprintfA, 0x4161bc)
#define NAME ((char*)0x41b430)        // folder name, relative to %TEMP% (stub's cwd when choosing)
#define FULL ((char*)0x41b328)        // full folder path, set by the stub after choosing
#define FLAG (*(volatile BYTE*)0x41d980)  // 1 = folder already complete, skip extraction
#define STR_NAME ((const char*)0x415400)  // "dbpbh_%08x_%08x"
#define STR_ALL  ((const char*)0x415410)  // "%s\*"
#define STR_MARK ((const char*)0x415418)  // "%s\bh_%d"
#define STR_JOIN ((const char*)0x415428)  // "%s\%s"
#define STR_BHALL ((const char*)0x415430) // "%s\bh_*"
typedef void (__fastcall* tCopyPck)(void* self, int edx, const char* exe, const char* pck);
typedef char (__fastcall* tUnpack)(void* self, int edx, const char* pck);

// files in the folder that are not markers (bh_*)
static __forceinline int CountFiles(const char* dir, WIN32_FIND_DATAA* fd, char* buf)
{
    int n = 0; pwsprintfA(buf, STR_ALL, dir);
    HANDLE h = pFindFirstFileA(buf, fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (fd->cFileName[0] == 'b' && fd->cFileName[1] == 'h' && fd->cFileName[2] == '_') continue;
        n++;
    } while (pFindNextFileA(h, fd));
    pFindClose(h);
    return n;
}

// replaces the stub's "pick a new dbpdataN folder" (0x401810)
void __cdecl ChooseFolder(void)
{
    WIN32_FIND_DATAA fd; char buf[300];
    FLAG = 0;
    pGetModuleFileNameA(0, buf, 260);
    HANDLE h = pFindFirstFileA(buf, &fd);
    DWORD size = 0, time = 0;
    if (h != INVALID_HANDLE_VALUE) { size = fd.nFileSizeLow; time = fd.ftLastWriteTime.dwLowDateTime; pFindClose(h); }
    pwsprintfA(NAME, STR_NAME, size, time);
    pCreateDirectoryA(NAME, 0);
    int n = CountFiles(NAME, &fd, buf);
    pwsprintfA(buf, STR_MARK, NAME, n);
    h = pFindFirstFileA(buf, &fd);
    if (h != INVALID_HANDLE_VALUE) { pFindClose(h); FLAG = 1; }
}

// replaces "copy the exe overlay into _virtual.pck" (call 0x402730)
void __fastcall CopyPck(void* self, int edx, const char* exe, const char* pck)
{
    if (!FLAG) ((tCopyPck)0x402730)(self, edx, exe, pck);
}

// replaces "unpack _virtual.pck into the folder" (call 0x402960); afterwards writes the marker bh_<file count>
char __fastcall Unpack(void* self, int edx, const char* pck)
{
    WIN32_FIND_DATAA fd; char buf[300];
    if (FLAG) return 1;
    // drop old markers first, so a marker exists only for a complete extraction
    pwsprintfA(buf, STR_BHALL, FULL);
    HANDLE h = pFindFirstFileA(buf, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do { pwsprintfA(buf, STR_JOIN, FULL, fd.cFileName); pDeleteFileA(buf); } while (pFindNextFileA(h, &fd));
        pFindClose(h);
    }
    char ok = ((tUnpack)0x402960)(self, edx, pck);
    if (!ok) return ok;
    int n = CountFiles(FULL, &fd, buf);
    pwsprintfA(buf, STR_MARK, FULL, n);
    h = pCreateFileA(buf, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) pCloseHandle(h);
    return ok;
}
