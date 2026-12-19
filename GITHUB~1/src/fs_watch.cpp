// Watches the game's calls into filesystem_x64_rwdi.dll:
//   fs::init        (from DyingLightGame.exe)   logged
//   fs::add_source  (from engine_x64_rwdi.dll)  successful mounts logged; every call if verbose
//   fs::rem_source  (from engine_x64_rwdi.dll)  logged (the game was never seen calling it)
//   fs::open        (from engine and gamedll)   not logged; remembered for crash reports, and used
//                                               to spot the end of the DLC sweep (see below)
// Every call is passed on unchanged.
//
// How: each game module has an "import table", a list of addresses of the functions it uses in
// other DLLs. We replace those entries with our own functions, which note the call and then call
// the original. Nothing in the game's code is changed, and the game files on disk are untouched.

#include "hook.h"
#include <intrin.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#pragma intrinsic(_ReturnAddress)

static const char* kFsDll = "filesystem_x64_rwdi.dll";

// Decorated (MSVC) names of the functions, exactly as exported by filesystem_x64_rwdi.dll.
static const char* kInitName   = "?init@fs@@YA_NPEBDW4ENUM@FFSAddSourceFlags@@0_N2PEAPEBD@Z";
static const char* kAddName    = "?add_source@fs@@YA_NPEBDW4ENUM@FFSAddSourceFlags@@@Z";
static const char* kRemNameStr = "?rem_source@fs@@YA_NPEBD@Z";
static const char* kRemNamePtr = "?rem_source@fs@@YA_NPEAVCFSSource@@@Z";
static const char* kOpenName   = "?open@fs@@YAPEAUSFsFile@@PEBDW4TYPE@EFSMode@@W4FLAGS@FFSOpenFlags@@@Z";

using InitFn   = bool (*)(const char*, int, const char*, bool, bool, const char**); // fs::init
using AddFn    = bool (*)(const char*, int);         // fs::add_source(path, FFSAddSourceFlags)
using RemStrFn = bool (*)(const char*);              // fs::rem_source(path)
using RemPtrFn = bool (*)(void*);                    // fs::rem_source(CFSSource*)
using OpenFn   = void* (*)(const char*, int, int);   // fs::open(path, EFSMode, FFSOpenFlags)

static InitFn   g_origInit;
static AddFn    g_origAdd;
static RemStrFn g_origRemStr;
static RemPtrFn g_origRemPtr;
static OpenFn   g_origOpenEngine;
static OpenFn   g_origOpenGame;
static volatile LONG g_addCalls, g_addFailed;

// ---------------------------------------------------------------- helpers

// Copies a C string from game memory without crashing if the pointer is bad.
const char* SafeStr(const char* p, char* out, size_t n)
{
    if (!p) { strcpy_s(out, n, "(null)"); return out; }
    __try {
        strncpy_s(out, n, p, _TRUNCATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(out, n, "(unreadable)");
    }
    return out;
}

// "engine_x64_rwdi.dll+0x1234AB" for a code address, so it can be found again in the game code.
const char* Where(const void* addr, char* out, size_t n)
{
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH];
    char u8[MAX_PATH * 3];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)addr, &m) && GetModuleFileNameW(m, path, MAX_PATH)) {
        const wchar_t* name = wcsrchr(path, L'\\');
        _snprintf_s(out, n, _TRUNCATE, "%s+0x%llX", U8(name ? name + 1 : path, u8, sizeof(u8)),
                    (unsigned long long)((const BYTE*)addr - (const BYTE*)m));
    } else {
        _snprintf_s(out, n, _TRUNCATE, "0x%p", addr);
    }
    return out;
}

// ---------------------------------------------------------------- end of the DLC sweep
// The engine mounts every DLC from one function, on one thread, in one go (measured: ~400 calls in
// under a second, about 20 s after start). We remember which code made the DW_DLC calls. The first
// time that thread opens a file while that code is no longer on its call stack, the sweep is over:
// we mount our own sources there, so they end up above all DLC (a source added later wins).

struct CodeRange { ULONG_PTR begin, end; };
static CodeRange      g_sweepCode[4];
static volatile LONG  g_sweepCodeCount;
static volatile DWORD g_sweepThread;
static volatile LONG  g_sweepDone;

static void NoteSweepCaller(void* ret)
{
    ULONG_PTR base = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry((ULONG_PTR)ret, &base, nullptr);
    if (!rf) return;
    CodeRange r = { base + rf->BeginAddress, base + rf->EndAddress };
    LONG n = g_sweepCodeCount;
    for (LONG i = 0; i < n; ++i) if (g_sweepCode[i].begin == r.begin) return;
    if (n >= (LONG)ARRAYSIZE(g_sweepCode)) return;
    g_sweepCode[n] = r;
    g_sweepCodeCount = n + 1;
    char at[256];
    if (g_verbose)
        Log("Sweep: DLC mounting code at %s (%llu bytes), thread %lu",
            Where((void*)r.begin, at, sizeof(at)), (unsigned long long)(r.end - r.begin), GetCurrentThreadId());
}

static bool SweepCodeOnStack()
{
    void* frames[64];
    USHORT n = RtlCaptureStackBackTrace(1, ARRAYSIZE(frames), frames, nullptr);
    for (USHORT i = 0; i < n; ++i)
        for (LONG j = 0; j < g_sweepCodeCount; ++j)
            if ((ULONG_PTR)frames[i] >= g_sweepCode[j].begin && (ULONG_PTR)frames[i] < g_sweepCode[j].end)
                return true;
    return false;
}

static void CheckSweepEnded()
{
    if (g_sweepDone || !g_sweepThread || GetCurrentThreadId() != g_sweepThread) return;
    if (SweepCodeOnStack()) return;
    if (InterlockedExchange(&g_sweepDone, 1)) return;
    Log("Game finished mounting: %ld mount attempts, %ld succeeded (failures are DLC this PC doesn't have)",
        g_addCalls, g_addCalls - g_addFailed);
    if (g_buildKnown) MountModSources((void*)g_origAdd);
    else Log("Mount: skipped, this game build was not tested with this version");
    InstallCrashHandler();   // again: the game sets its own crash handler during startup; we go in front of it
}

// ---------------------------------------------------------------- the watchers

static bool WatchInit(const char* root, int flags, const char* second, bool b1, bool b2, const char** list)
{
    char s1[512], s2[512];
    bool ok = g_origInit(root, flags, second, b1, b2, list);
    NoteUserFolder(SafeStr(root, s1, sizeof(s1)));
    Log("Game started its file system: fs::init(\"%s\", 0x%X, \"%s\") = %s",
        SafeStr(root, s1, sizeof(s1)), flags, SafeStr(second, s2, sizeof(s2)), ok ? "true" : "false");
    return ok;
}

static bool WatchAdd(const char* path, int flags)
{
    char s[512], at[256];
    SafeStr(path, s, sizeof(s));
    // early paks (RandomiserHook\Early): after the base game's DW\Data folder, or at the latest before the first DLC
    bool dlc = strstr(s, "/DW_DLC") || strstr(s, "\\DW_DLC");
    if (dlc && g_buildKnown) MountEarlySources((void*)g_origAdd);
    if (!g_sweepDone && dlc) {
        if (!g_sweepThread) g_sweepThread = GetCurrentThreadId();
        if (GetCurrentThreadId() == g_sweepThread) NoteSweepCaller(_ReturnAddress());
    }
    ULONGLONG t0 = GetTickCount64();
    bool ok = g_origAdd(path, flags);
    InterlockedIncrement(&g_addCalls);
    if (!ok) InterlockedIncrement(&g_addFailed);
    if (ok) NoteMount(s, false);
    // the game writes this one with mixed slashes ("...\Dying Light\DW/Data"), so either slash counts (0.18.1: 0.17.2
    // only matched one kind, missed it, and mounted the early paks at the first DLC, after the menus had loaded)
    { size_t L = strlen(s);
      if (ok && g_buildKnown && L >= 8 && (s[L - 8] == '/' || s[L - 8] == '\\') && _strnicmp(s + L - 7, "DW", 2) == 0 &&
          (s[L - 5] == '/' || s[L - 5] == '\\') && _stricmp(s + L - 4, "Data") == 0)
          MountEarlySources((void*)g_origAdd); }
    if (g_verbose)
        Log("fs::add_source(\"%s\", 0x%X) = %s, %llu ms, from %s", s, flags, ok ? "true" : "false",
            GetTickCount64() - t0, Where(_ReturnAddress(), at, sizeof(at)));
    else if (ok)
        Log("Game mounted: %s", s);
    return ok;
}

static bool WatchRemStr(const char* path)
{
    char s[512], at[256];
    SafeStr(path, s, sizeof(s));
    bool ok = g_origRemStr(path);
    Log("Game unmounted: fs::rem_source(\"%s\") = %s, from %s", s, ok ? "true" : "false",
        Where(_ReturnAddress(), at, sizeof(at)));
    return ok;
}

static bool WatchRemPtr(void* src)
{
    char at[256];
    bool ok = g_origRemPtr(src);
    Log("Game unmounted: fs::rem_source(object %p) = %s, from %s", src, ok ? "true" : "false",
        Where(_ReturnAddress(), at, sizeof(at)));
    return ok;
}

// 0.11.3: two main menus. The DLC map fix pak holds menu_lvl_new.startprop (light: without The Following's
// archives, so The Following can load after it) and menu_lvl_new_full.startprop (every extra archive). An archive a
// map has loaded can't be dropped on the next map (engine+0xD35EE), and wasteland_final can't load on The Following's
// own map (engine+0xD47D5), so: after Harran or a DLC side map the menu must be the full one; at game start and after
// The Following, the light one. The menu doesn't announce itself with "Changing level", so the choice is made when
// the game opens the menu's start file: the last level played (g_level) decides.
static char    g_level[128];          // the level being loaded or played, from "Changing level ... to <x>"
static volatile LONG g_menuLines;
static bool    g_menuFullLoaded;      // the menu now loaded is the full one (Harran's archives stay in memory)

static const char* MenuRedirect(const char* file, char* buf, size_t n)
{
    if (!file) return nullptr;
    size_t len = strnlen(file, 300);
    static const char kTail[] = "menu_lvl_new.startprop";
    const size_t tl = sizeof(kTail) - 1;
    if (len < tl || _stricmp(file + len - tl, kTail) != 0) return nullptr;
    bool full = g_level[0] && _strnicmp(g_level, "wasteland", 9) != 0 && _stricmp(g_level, "menu_lvl_new") != 0;
    g_menuFullLoaded = full;
    if (InterlockedIncrement(&g_menuLines) <= 20)
        Log("Menu: last map \"%s\": %s main menu", g_level[0] ? g_level : "(game start)", full ? "full (keeps Harran's archives)" : "light");
    static const char kExt[] = ".startprop";                       // 10 chars
    static const char kFull[] = "_full.startprop";                 // 15 chars
    if (!full || len - 10 + sizeof(kFull) > n) return nullptr;
    memcpy(buf, file, len - 10);                                   // ".../menu_lvl_new"
    memcpy(buf + len - 10, kFull, sizeof(kFull));                  // ".../menu_lvl_new_full.startprop" + NUL
    (void)kExt;
    return buf;
}

static void* WatchOpenEngine(const char* file, int mode, int flags)
{
    CheckSweepEnded();
    NoteFileOpened(file);
    char alt[320];
    const char* menu = MenuRedirect(file, alt, sizeof(alt));
    if (menu) { void* m = g_origOpenEngine(menu, mode, flags); if (m) return m; Log("Menu: %s not found; normal menu used", menu); }
    void* r = g_origOpenEngine(file, mode, flags);
    TraceFileAccess("engine fs::open", file, r != nullptr, _ReturnAddress());
    return r;
}

static void* WatchOpenGame(const char* file, int mode, int flags)
{
    CheckSweepEnded();
    NoteFileOpened(file);
    char alt[320];
    const char* menu = MenuRedirect(file, alt, sizeof(alt));
    if (menu) { void* m = g_origOpenGame(menu, mode, flags); if (m) return m; Log("Menu: %s not found; normal menu used", menu); }
    void* r = g_origOpenGame(file, mode, flags);
    TraceFileAccess("gamedll fs::open", file, r != nullptr, _ReturnAddress());
    return r;
}

// ---------------------------------------------------------------- level changes (0.4)
// gamedll writes ">>>>> <%d> Changing level from <%s> to <%s>" to the game log through _CLog
// (filesystem_x64_rwdi.dll) just before it loads a level. We watch gamedll's calls to _CLog, read
// the level names from that one message, apply the per-map rules, then pass the message on with
// _CLogV (the same function, taking the argument list as a va_list), so the game log is unchanged.

using CLogVFn = void (*)(int, const char*, const char*, int, int, int, const char*, va_list);
static SRWLOCK g_levelLock = SRWLOCK_INIT;

void CurrentLevel(char* out, size_t n)
{
    AcquireSRWLockShared(&g_levelLock);
    strcpy_s(out, n, g_level);
    ReleaseSRWLockShared(&g_levelLock);
}
static void*   g_origCLog;
static CLogVFn g_clogV;

// Quick exit (0.5.3): when the player quits to the desktop, the engine writes its session summary
// ("Time of playing game: %fs", frames, "Average FPS: %f") and then tears everything down. With the 2.0
// mod's extra archives loaded, that tear-down crashes while unloading archives (engine+0x741951 <
// +0x407560 < +0x400D2C, 21 Nov), and 8 of 102 old quit logs crashed there. Nothing is saved or loaded
// after the summary (checked in all 102 logs), so we can end the process right after it. Opt-in:
// only with RandomiserHook\quick_exit.txt (the user thinks the crash seen was Alt+F4), recognised build only.
static volatile LONG g_quitArmed;
static bool g_quickExit = false;

static void QuickExitNow()
{
    Log("Game is quitting to the desktop: ending the process now, skipping the shutdown clean-up "
        "(it can crash while unloading archives). This is normal.");
    TerminateProcess(GetCurrentProcess(), 0);
}

static void WatchCLog(int level, const char* category, const char* file, int line, int filter, int mode,
                      const char* fmt, ...)
{
    va_list ap;
    if (g_quitArmed && g_quickExit) {
        // Let the rest of the summary through ("Updated frames", "Average FPS", the dashes), then stop.
        bool partOfSummary = fmt && (strstr(fmt, "frames") || strstr(fmt, "FPS") || strncmp(fmt, "----", 4) == 0);
        if (!partOfSummary) QuickExitNow();
        va_start(ap, fmt);
        g_clogV(level, category, file, line, filter, mode, fmt, ap);
        va_end(ap);
        if (strstr(fmt, "Average FPS")) InterlockedIncrement(&g_quitArmed);   // dashes line follows; then any line ends it
        if (g_quitArmed >= 2 && strncmp(fmt, "----", 4) == 0) QuickExitNow();
        return;
    }
    if (fmt && fmt[0] == 'T' && strncmp(fmt, "Time of playing game", 20) == 0 && g_buildKnown && g_quickExit)
        InterlockedExchange(&g_quitArmed, 1);
    if (fmt && fmt[0] == '>' && strstr(fmt, "Changing level from <")) {
        va_start(ap, fmt);
        int id = va_arg(ap, int);
        const char* from = va_arg(ap, const char*);
        const char* to   = va_arg(ap, const char*);
        va_end(ap);
        char a[128], b[128];
        SafeStr(from, a, sizeof(a));
        SafeStr(to, b, sizeof(b));
        Log("Level change: \"%s\" -> \"%s\" (before loading)", a, b);
        AcquireSRWLockExclusive(&g_levelLock);
        if (_strnicmp(b, "wasteland", 9) == 0 && g_menuFullLoaded)
            Log("Menu: WARNING: going to The Following from a main menu that still holds Harran's archives. This is "
                "likely to crash while loading (engine+0xD35EE / +0xD47D5): quit to the desktop and start the game again "
                "before going to The Following.");
        strcpy_s(g_level, b);
        ReleaseSRWLockExclusive(&g_levelLock);
        (void)id;
        ApplyMapRules(b);
        SpawnWatchLevelChange(b);
        CrowdSwapLevelChange(b);
        RandomRollsLevelChange(b);
        LootAnyLevelChange(b);
        ItemsAnyLevelChange(b);
        PlacedAnyLevelChange(b);
        FovLevelChange(b);
        DialogueLiveLevelChange(b);
        SafeZonesLevelChange(b);
        XpRandomLevelChange(b);
        ShopsAnyLevelChange(b);
        EncounterSwapLevelChange(b);
    }
    va_start(ap, fmt);
    g_clogV(level, category, file, line, filter, mode, fmt, ap);
    va_end(ap);
}

// ---------------------------------------------------------------- import table patching

// Replaces one entry in `mod`'s import table (functions it takes from `dll`).
// Returns the original function address, or null if not found.
static void* PatchImport(HMODULE mod, const char* modName, const char* dll, const char* func, void* replacement)
{
    HMODULE target = GetModuleHandleA(dll);
    void* real = target ? (void*)GetProcAddress(target, func) : nullptr;
    if (!mod || !real) return nullptr;
    BYTE* base = (BYTE*)mod;
    auto nt  = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;

    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp((const char*)(base + imp->Name), dll) != 0) continue;
        auto iat   = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        auto names = imp->OriginalFirstThunk ? (IMAGE_THUNK_DATA*)(base + imp->OriginalFirstThunk) : nullptr;
        for (size_t i = 0; iat[i].u1.Function; ++i) {
            // Find the entry by name (so a second hook on the same import chains onto the first),
            // or by address when the module has no name list.
            bool match;
            if (names && !IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal)) {
                auto byName = (IMAGE_IMPORT_BY_NAME*)(base + names[i].u1.AddressOfData);
                match = strcmp((const char*)byName->Name, func) == 0;
            } else {
                match = (void*)iat[i].u1.Function == real;
            }
            if (!match) continue;
            void* current = (void*)iat[i].u1.Function;   // the real function, or an earlier hook of ours
            HMODULE owner = nullptr;
            if (current != real &&
                !(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     (LPCWSTR)current, &owner) && owner == g_self)) {
                Log("Watch: WARNING %s's import of %s points somewhere unexpected (not bound yet, or another mod); left alone",
                    modName, func);
                return nullptr;
            }
            DWORD old;
            if (!VirtualProtect(&iat[i].u1.Function, sizeof(void*), PAGE_READWRITE, &old)) {
                Log("Watch: could not unprotect %s's import table, error %lu", modName, GetLastError());
                return nullptr;
            }
            iat[i].u1.Function = (ULONG_PTR)replacement;
            VirtualProtect(&iat[i].u1.Function, sizeof(void*), old, &old);
            return current;
        }
    }
    return nullptr;
}

void* PatchImportPublic(HMODULE mod, const char* modName, const char* dll, const char* func, void* replacement)
{
    return PatchImport(mod, modName, dll, func, replacement);
}

void InstallFsWatch()
{
    HMODULE exe     = GetModuleHandleW(nullptr);
    HMODULE engine  = GetModuleHandleW(L"engine_x64_rwdi.dll");
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!GetModuleHandleA(kFsDll)) {
        Log("Watch: %s is not loaded (not the game?), nothing watched", kFsDll);
        return;
    }

    g_origInit       = (InitFn)  PatchImport(exe,     "DyingLightGame.exe",   kFsDll, kInitName,   (void*)WatchInit);
    g_origAdd        = (AddFn)   PatchImport(engine,  "engine_x64_rwdi.dll",  kFsDll, kAddName,    (void*)WatchAdd);
    g_origRemStr     = (RemStrFn)PatchImport(engine,  "engine_x64_rwdi.dll",  kFsDll, kRemNameStr, (void*)WatchRemStr);
    g_origRemPtr     = (RemPtrFn)PatchImport(engine,  "engine_x64_rwdi.dll",  kFsDll, kRemNamePtr, (void*)WatchRemPtr);
    g_origOpenEngine = (OpenFn)  PatchImport(engine,  "engine_x64_rwdi.dll",  kFsDll, kOpenName,   (void*)WatchOpenEngine);
    g_origOpenGame   = (OpenFn)  PatchImport(gamedll, "gamedll_x64_rwdi.dll", kFsDll, kOpenName,   (void*)WatchOpenGame);

    // Level changes: gamedll's log calls. Only if the pass-on version (_CLogV) exists too.
    g_clogV = (CLogVFn)GetProcAddress(GetModuleHandleA(kFsDll),
        "?_CLogV@@YAXW4TYPE@ELevel@Log@@PEBD1HW4ENUM@CLFilterAction@@W44CLLineMode@@1PEAD@Z");
    static const char* kCLogName = "?_CLog@@YAXW4TYPE@ELevel@Log@@PEBD1HW4ENUM@CLFilterAction@@W44CLLineMode@@1ZZ";
    void* engineCLog = nullptr;
    if (g_clogV) {
        g_origCLog = PatchImport(gamedll, "gamedll_x64_rwdi.dll", kFsDll, kCLogName, (void*)WatchCLog);
        engineCLog = PatchImport(engine, "engine_x64_rwdi.dll", kFsDll, kCLogName, (void*)WatchCLog);   // session summary
    }
    wchar_t quick[MAX_PATH];
    _snwprintf_s(quick, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\quick_exit.txt", g_gameDir);
    g_quickExit = GetFileAttributesW(quick) != INVALID_FILE_ATTRIBUTES;
    Log("Quick exit on quit to desktop: %s", !engineCLog ? "unavailable" : !g_buildKnown ? "off (game build not recognised)"
        : g_quickExit ? "on (RandomiserHook\\quick_exit.txt)" : "off");

    int ok = !!g_origInit + !!g_origAdd + !!g_origRemStr + !!g_origRemPtr + !!g_origOpenEngine + !!g_origOpenGame + !!g_origCLog;
    if (ok == 7) Log("Watch: all 7 file system and log calls watched");
    else Log("Watch: only %d of 7 watched (init %d, add_source %d, rem_source %d/%d, open %d/%d, level changes %d)", ok,
             !!g_origInit, !!g_origAdd, !!g_origRemStr, !!g_origRemPtr, !!g_origOpenEngine, !!g_origOpenGame, !!g_origCLog);
}
