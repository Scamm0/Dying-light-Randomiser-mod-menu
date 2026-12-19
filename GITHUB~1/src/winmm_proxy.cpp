// Dying Light Script Hook Randomiser
// Proxy winmm.dll: loads with the game, forwards every winmm function to Windows' own
// winmm.dll (see winmm_stubs.asm), and writes randomiser_hook.log next to the game exe.
// It also watches how the game mounts its archives (fs_watch.cpp), mounts <game>\RandomiserHook\
// above the game and its DLC (fs_mount.cpp), and writes a crash report if the game crashes (crash.cpp).
// No network, no saves, no game files changed.

#define PSAPI_VERSION 2
#include "hook.h"
#include <psapi.h>
#include <stdio.h>
#include <stdarg.h>
static HANDLE   g_log = INVALID_HANDLE_VALUE;
static SRWLOCK  g_logLock = SRWLOCK_INIT;
HMODULE  g_self = nullptr;
bool     g_buildKnown = false;
bool     g_verbose = false;
wchar_t  g_gameDir[MAX_PATH];   // folder of the game exe, with trailing backslash

// ---------------------------------------------------------------- log helpers

// No FlushFileBuffers: data passed to WriteFile is kept by Windows even if the game crashes,
// and flushing every line cost 30-80 ms each (measured in game, 0.1.0).
static void LogRaw(const char* text, int len)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    AcquireSRWLockExclusive(&g_logLock);
    DWORD written = 0;
    WriteFile(g_log, text, (DWORD)len, &written, nullptr);
    ReleaseSRWLockExclusive(&g_logLock);
}

void Log(const char* fmt, ...)
{
    char line[2048];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "[%02u:%02u:%02u.%03u] ",
                        t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    if (n < 0) n = 0;
    va_list ap;
    va_start(ap, fmt);
    int m = _vsnprintf_s(line + n, sizeof(line) - n - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    n = (m < 0) ? (int)strlen(line) : n + m;
    line[n++] = '\r';
    line[n++] = '\n';
    LogRaw(line, n);
}

// Wide path -> UTF-8 for the log.
const char* U8(const wchar_t* w, char* buf, int size)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, size, nullptr, nullptr)) buf[0] = 0;
    return buf;
}

// ---------------------------------------------------------------- file / module info

// File version from the version resource, e.g. "1.49.0.0". Returns false if none.
static bool GetFileVersionString(const wchar_t* path, char* out, size_t outSize)
{
    DWORD dummy = 0;
    DWORD size = GetFileVersionInfoSizeW(path, &dummy);
    if (!size) return false;
    void* data = HeapAlloc(GetProcessHeap(), 0, size);
    if (!data) return false;
    bool ok = false;
    VS_FIXEDFILEINFO* ffi = nullptr;
    UINT len = 0;
    if (GetFileVersionInfoW(path, 0, size, data) &&
        VerQueryValueW(data, L"\\", (void**)&ffi, &len) && ffi && len >= sizeof(*ffi)) {
        _snprintf_s(out, outSize, _TRUNCATE, "%u.%u.%u.%u",
                    HIWORD(ffi->dwFileVersionMS), LOWORD(ffi->dwFileVersionMS),
                    HIWORD(ffi->dwFileVersionLS), LOWORD(ffi->dwFileVersionLS));
        ok = true;
    }
    HeapFree(GetProcessHeap(), 0, data);
    return ok;
}

// Build time stamp stored in a loaded module's PE header. Changes with every game update,
// so later versions of the hook will use it to recognise the game build.
DWORD GetPeTimestamp(HMODULE mod)
{
    auto dos = (IMAGE_DOS_HEADER*)mod;
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto nt = (IMAGE_NT_HEADERS*)((BYTE*)mod + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt->FileHeader.TimeDateStamp;
}

static bool StartsWithI(const wchar_t* s, const wchar_t* prefix)
{
    size_t n = wcslen(prefix);
    return _wcsnicmp(s, prefix, n) == 0;
}

// Lists every module loaded from the game folder (engine, gamedll, filesystem...),
// plus every winmm.dll so we can see both the proxy and the real one.
static void LogModules(const char* when)
{
    HMODULE mods[1024];
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) {
        Log("Module list (%s): EnumProcessModules failed, error %lu", when, GetLastError());
        return;
    }
    DWORD count = needed / sizeof(HMODULE);
    if (count > ARRAYSIZE(mods)) count = ARRAYSIZE(mods);
    Log("Module list (%s): %lu modules loaded in total. From the game folder, and any winmm.dll:", when, count);
    Log("    %-18s %-10s %-10s %-16s %s", "base", "size", "built", "file version", "path");

    int shown = 0;
    for (DWORD i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH];
        if (!GetModuleFileNameW(mods[i], path, MAX_PATH)) continue;
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name ? name + 1 : path;
        bool inGame = StartsWithI(path, g_gameDir);
        bool isWinmm = _wcsicmp(name, L"winmm.dll") == 0;
        if (!inGame && !isWinmm) continue;

        MODULEINFO mi = {};
        GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi));
        char ver[64] = "-";
        GetFileVersionString(path, ver, sizeof(ver));
        char u8[MAX_PATH * 3];
        Log("    0x%016llX 0x%08lX 0x%08lX %-16s %s%s",
            (unsigned long long)(ULONG_PTR)mi.lpBaseOfDll, mi.SizeOfImage,
            GetPeTimestamp(mods[i]), ver, U8(path, u8, sizeof(u8)),
            mods[i] == g_self ? "   <- this proxy" : "");
        ++shown;
    }
    Log("    (%d shown)", shown);
}

// ---------------------------------------------------------------- forwarding to the real winmm.dll

struct WinmmExport { const char* name; WORD ordinal; };
static const WinmmExport kExports[] = {
#include "winmm_exports.inc"
};
// Filled here, used by the jump stubs in winmm_stubs.asm (same order as kExports).
extern "C" void* winmm_targets[ARRAYSIZE(kExports)];

static HMODULE g_real = nullptr;

// Only reached if Windows' winmm.dll lacks a function this proxy was built with
// (a much newer or older Windows). Returns MMSYSERR_NOTSUPPORTED instead of crashing.
static UINT WINAPI MissingWinmmFunction() { return 8; }

static bool LoadRealWinmm()
{
    // Always the copy in the Windows System32 folder, whatever drive Windows is on.
    wchar_t sys[MAX_PATH], real[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    _snwprintf_s(real, MAX_PATH, _TRUNCATE, L"%s\\winmm.dll", sys);
    g_real = LoadLibraryW(real);
    char u8[MAX_PATH * 3];
    if (!g_real) {
        Log("ERROR: could not load the real winmm.dll from %s (error %lu). The game cannot start with this proxy.",
            U8(real, u8, sizeof(u8)), GetLastError());
        return false;
    }
    int missing = 0;
    for (size_t i = 0; i < ARRAYSIZE(kExports); ++i) {
        FARPROC f = kExports[i].name ? GetProcAddress(g_real, kExports[i].name)
                                     : GetProcAddress(g_real, MAKEINTRESOURCEA(kExports[i].ordinal));
        if (!f) {
            Log("WARNING: real winmm.dll has no %s (ordinal %u)", kExports[i].name ? kExports[i].name : "[no name]",
                kExports[i].ordinal);
            f = (FARPROC)MissingWinmmFunction;
            ++missing;
        }
        winmm_targets[i] = (void*)f;
    }
    Log("Real winmm.dll loaded from %s at 0x%016llX. %d of %d functions forwarded.",
        U8(real, u8, sizeof(u8)), (unsigned long long)(ULONG_PTR)g_real,
        (int)ARRAYSIZE(kExports) - missing, (int)ARRAYSIZE(kExports));
    return true;
}

// ---------------------------------------------------------------- startup report

static DWORD WINAPI ReportThread(LPVOID)
{
    // Runs outside the Windows loader lock, so it is safe to read version resources here.
    wchar_t exe[MAX_PATH];
    char u8[MAX_PATH * 3];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    char ver[64] = "unknown (no version resource)";
    GetFileVersionString(exe, ver, sizeof(ver));
    Log("Game exe:      %s", U8(exe, u8, sizeof(u8)));
    Log("Game version:  %s, exe built 0x%08lX", ver, GetPeTimestamp(GetModuleHandleW(nullptr)));

    LogModules("at start");
    return 0;
}

static void OpenLog()
{
    // Log goes next to the game exe: <game folder>\randomiser_hook.log, replaced every launch.
    GetModuleFileNameW(nullptr, g_gameDir, MAX_PATH);
    wchar_t* slash = wcsrchr(g_gameDir, L'\\');
    if (slash) slash[1] = 0;
    wchar_t logPath[MAX_PATH];
    _snwprintf_s(logPath, MAX_PATH, _TRUNCATE, L"%srandomiser_hook.log", g_gameDir);
    g_log = CreateFileW(logPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        OpenLog();

        wchar_t self[MAX_PATH];
        char u8[MAX_PATH * 3];
        GetModuleFileNameW(inst, self, MAX_PATH);
        SYSTEMTIME t;
        GetLocalTime(&t);
        Log("Dying Light Script Hook Randomiser %s (winmm proxy) loaded, %04u-%02u-%02u, process id %lu",
            HOOK_VERSION, t.wYear, t.wMonth, t.wDay, GetCurrentProcessId());
        Log("Proxy file:    %s", U8(self, u8, sizeof(u8)));
        Log("This version mounts the RandomiserHook folder above the game and its DLC, and writes a crash report if the game crashes.");
        if (!LoadRealWinmm()) return FALSE;

        // Keep the proxy loaded until the game exits: the game now calls into it (watchers,
        // crash handler), so it must never be unloaded early.
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           (LPCWSTR)&DllMain, &pinned);

        // Game build check. Watching by function name works on any build; later steps that
        // change behaviour will only run on builds listed here.
        DWORD exeStamp = GetPeTimestamp(GetModuleHandleW(nullptr));
        g_buildKnown = (exeStamp == 0x6A4A8E37);   // Dying Light 1.55.0
        Log("Game build 0x%08lX: %s", exeStamp,
            g_buildKnown ? "recognised (1.55.0)" : "not a known Dying Light build (only watching, nothing mounted)");

        // Optional: RandomiserHook\verbose.txt turns on a line for every file system call.
        wchar_t verbose[MAX_PATH];
        _snwprintf_s(verbose, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\verbose.txt", g_gameDir);
        g_verbose = GetFileAttributesW(verbose) != INVALID_FILE_ATTRIBUTES;
        if (g_verbose) Log("Verbose log: on (RandomiserHook\\verbose.txt found)");

        InstallFsWatch();
        InstallSpawnWatch();     // research only, off unless RandomiserHook\trace_spawns.txt exists
        InstallCrowdSwap();      // off unless RandomiserHook\crowds.txt exists; must come after the spawn trace
        InstallRandomRolls();    // off unless RandomiserHook\random_rolls.txt or trace_rand.txt exists
        InstallLootAny();        // off unless RandomiserHook\loot_anything.txt exists
        InstallItemsAny();       // off unless RandomiserHook\items_anything.txt exists
        InstallPlacedAny();      // off unless RandomiserHook\placed_anything.txt exists (before the trace)
        InstallBuildTrace();     // research: off unless RandomiserHook\trace_items.txt exists
        InstallShopsAny();
        InstallInstantLoading(); // off unless RandomiserHook\instant_loading.txt exists
        InstallFov();
        InstallUiText();         // off unless RandomiserHook\ui_text.txt exists            // off unless RandomiserHook\fov.txt exists
        InstallRewardsAny();     // off unless RandomiserHook\rewards_anything.txt exists
        InstallEncounterSwap();  // off unless RandomiserHook\encounters.txt exists (after the spawn trace)       // off unless RandomiserHook\shops_anything.txt exists (after the trace)
        InstallDialogueLive();   // off unless RandomiserHook\dialogue_live.txt exists
        InstallXpRandom();       // off unless RandomiserHook\xp_random.txt exists
        InstallSafeZones();      // off unless RandomiserHook\safezone_zombies.txt exists (after the encounter swap)
        StartModSettings();      // DK_ModSettings tab (only if DK_ModSettings.asi is in the game folder)
        InstallCrashHandler();   // installed again after the DLC sweep, in front of the game's own handler

        HANDLE th = CreateThread(nullptr, 0, ReportThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
        else Log("Could not start the report thread, error %lu", GetLastError());
    } else if (reason == DLL_PROCESS_DETACH) {
        SpawnWatchLevelChange("(game closing)");
        RandomRollsLevelChange("(game closing)");
        Log(reserved ? "Game is closing. Proxy unloaded." : "Proxy unloaded (FreeLibrary).");
        if (!reserved && g_real) FreeLibrary(g_real);   // only safe when not exiting the process
        if (g_log != INVALID_HANDLE_VALUE) {
            CloseHandle(g_log);
            g_log = INVALID_HANDLE_VALUE;
        }
    }
    return TRUE;
}
