// loader.c - "Zombies Aren't Real multiplayer mod loader (stands in for dbghelp.dll)".
//
// The game imports exactly one function from dbghelp.dll (MiniDumpWriteDump, for crash dumps). Windows looks for dbghelp.dll next to the exe first, so a file with that
// name and that export placed next to the exe gets loaded at start-up, before the game's own code runs. This file is that stand-in. It does two things only:
//   1. exports MiniDumpWriteDump and forwards it (lazily) to the real %SystemRoot%\System32\dbghelp.dll, so crash dumps keep working;
//   2. when it is loaded into a process, loads <exe folder>\mods\zar-multiplayer\zar-multiplayer.dll if that file exists and the file <exe folder>\mods\zar-multiplayer\DISABLED does not exist.
// No hooks, no sockets, no files written, no threads, no registry, nothing else. (The mod DLL decides by itself, from its zar.ini, whether it does anything: with role = off it
// does nothing at all.) Loading from DllMain is deliberate: the game reads its command line right after start-up, so the mod has to be present before that.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const WCHAR kMod[] = L"\\mods\\zar-multiplayer\\zar-multiplayer.dll";
static const WCHAR kOff[] = L"\\mods\\zar-multiplayer\\DISABLED";

static void put(WCHAR *dst, const WCHAR *src) { while ((*dst = *src++) != 0) dst++; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(h);
    WCHAR path[MAX_PATH + 40];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);                 // the exe's own folder
    if (n == 0 || n >= MAX_PATH) return TRUE;
    while (n > 0 && path[n - 1] != L'\\') n--;
    if (n == 0) return TRUE;
    path[n - 1] = 0;                                                    // folder without the trailing backslash
    WCHAR *end = path; while (*end) end++;
    put(end, kOff);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return TRUE;   // switched off
    put(end, kMod);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return TRUE;   // mod folder not there: do nothing
    LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    return TRUE;
}

static FARPROC g_real;
__declspec(dllexport) BOOL WINAPI MiniDumpWriteDump(HANDLE p, DWORD id, HANDLE f, int type, void *a, void *b, void *c) {
    if (!g_real) {
        WCHAR path[MAX_PATH + 16];
        UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (n && n < MAX_PATH) {
            put(path + n, L"\\dbghelp.dll");
            HMODULE m = LoadLibraryW(path);
            if (m) g_real = GetProcAddress(m, "MiniDumpWriteDump");
        }
    }
    if (!g_real) { SetLastError(ERROR_PROC_NOT_FOUND); return FALSE; }
    return ((BOOL (WINAPI *)(HANDLE, DWORD, HANDLE, int, void *, void *, void *))g_real)(p, id, f, type, a, b, c);
}
