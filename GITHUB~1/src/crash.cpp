// 0.3: crash report.
//
// While the game runs we keep, in memory only:
//   - the last 64 files the game opened through its file system (fs::open), with time and thread;
//   - every archive and folder mounted (the game's and ours);
//   - the current map, guessed from the map files being opened ("maps/<name>/...").
// If the game crashes, we write randomiser_crash_<date>_<time>.log next to the game exe with what
// went wrong and where, the call stack, the registers, and the lists above. Then the crash is passed
// on unchanged to the game's own crash handler, which writes its minidump to Dying Light\dumps.
//
// Two Windows mechanisms are used:
//   - an "unhandled exception filter": called when nothing in the game handled the error, i.e. a real
//     crash. This writes the full report. The game installs its own during startup, so we install
//     ours again after the DLC sweep, in front of it, and call the game's one afterwards.
//   - a "vectored exception handler": sees every serious error first, even ones the game then handles
//     itself. It only writes one line to randomiser_hook.log (at most 20), as a hint.

#define PSAPI_VERSION 2
#include "hook.h"
#include <psapi.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

// ---------------------------------------------------------------- what we remember while the game runs

struct OpenedFile { ULONGLONG tick; DWORD tid; char path[180]; };
static OpenedFile     g_recent[64];
static volatile LONG64 g_recentCount;
static SRWLOCK        g_recentLock = SRWLOCK_INIT;

struct Mounted { bool ours; char path[200]; };
static Mounted        g_mounts[128];
static volatile LONG  g_mountCount;

struct Spawned { ULONGLONG tick; DWORD tid; char how[24]; char preset[120]; };
static Spawned        g_spawned[32];
static volatile LONG64 g_spawnedCount;

// Called by spawn_watch.cpp for every AI spawn it sees (no locks: a torn entry only garbles one line).
void NoteSpawn(const char* how, const char* preset)
{
    LONG64 n = InterlockedIncrement64(&g_spawnedCount) - 1;
    Spawned& e = g_spawned[n % ARRAYSIZE(g_spawned)];
    e.tick = GetTickCount64();
    e.tid = GetCurrentThreadId();
    strncpy_s(e.how, how, _TRUNCATE);
    strncpy_s(e.preset, preset, _TRUNCATE);
}

static char           g_map[64];
static volatile LONG  g_mapLines;
static char           g_userRoot[MAX_PATH * 3];   // Documents\DyingLight, from fs::init

void NoteUserFolder(const char* root) { if (root) strncpy_s(g_userRoot, root, _TRUNCATE); }

void NoteMount(const char* path, bool ours)
{
    LONG i = InterlockedIncrement(&g_mountCount) - 1;
    if (i >= (LONG)ARRAYSIZE(g_mounts)) return;
    g_mounts[i].ours = ours;
    strncpy_s(g_mounts[i].path, path, _TRUNCATE);
}

// "data/maps/slums/x.y" or "maps/slums/x.y" -> "slums"
static void NoteMapFrom(const char* path)
{
    const char* p = path;
    for (; *p; ++p)
        if (_strnicmp(p, "maps/", 5) == 0 || _strnicmp(p, "maps\\", 5) == 0) break;
    if (!*p) return;
    p += 5;
    char name[64];
    size_t n = 0;
    while (p[n] && p[n] != '/' && p[n] != '\\' && n < sizeof(name) - 1) { name[n] = p[n]; ++n; }
    name[n] = 0;
    if (!n || !p[n]) return;   // a file directly in maps/, not a map folder
    if (_stricmp(name, g_map) == 0) return;
    strcpy_s(g_map, name);
    if (InterlockedIncrement(&g_mapLines) <= 50) Log("Map: now loading files of map \"%s\"", name);
}

void NoteFileOpened(const char* file)
{
    if (!file) return;
    char path[180];
    SafeStr(file, path, sizeof(path));
    LONG64 n = InterlockedIncrement64(&g_recentCount) - 1;
    AcquireSRWLockExclusive(&g_recentLock);
    OpenedFile& e = g_recent[n % ARRAYSIZE(g_recent)];
    e.tick = GetTickCount64();
    e.tid  = GetCurrentThreadId();
    strcpy_s(e.path, path);
    NoteMapFrom(path);
    ReleaseSRWLockExclusive(&g_recentLock);
}

// ---------------------------------------------------------------- report writing (no heap use)

static HANDLE g_out = INVALID_HANDLE_VALUE;

static void Out(const char* fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(line, sizeof(line) - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(line);
    line[n++] = '\r';
    line[n++] = '\n';
    DWORD w;
    WriteFile(g_out, line, (DWORD)n, &w, nullptr);
}

static const char* CodeName(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:      return "access violation (bad memory read/write)";
    case EXCEPTION_STACK_OVERFLOW:        return "stack overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION:   return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION:      return "privileged instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:    return "integer divide by zero";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_IN_PAGE_ERROR:         return "in-page error (could not read from disk)";
    case 0xC0000374:                      return "heap corruption";
    case 0xC0000409:                      return "stack buffer overrun / fast fail";
    case 0xE06D7363:                      return "C++ exception not caught";
    case EXCEPTION_BREAKPOINT:            return "breakpoint";
    default:                              return "other";
    }
}

static void WriteStack(CONTEXT ctx)
{
    Out("");
    Out("Call stack (crash point first):");
    char at[256];
    for (int i = 0; i < 48; ++i) {
        Out("  %2d  %s", i, Where((void*)ctx.Rip, at, sizeof(at)));
        DWORD64 base = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
        if (!rf) {   // leaf function: return address is on top of the stack
            ctx.Rip = *(DWORD64*)ctx.Rsp;
            ctx.Rsp += 8;
        } else {
            void* handlerData = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, rf, &ctx, &handlerData, &frame, nullptr);
        }
        if (!ctx.Rip) break;
    }
}

static void WriteModules()
{
    HMODULE mods[512];
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) return;
    DWORD count = needed / sizeof(HMODULE);
    if (count > ARRAYSIZE(mods)) count = ARRAYSIZE(mods);
    Out("");
    Out("Game modules (base, size, build stamp, file):");
    for (DWORD i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH];
        if (!GetModuleFileNameW(mods[i], path, MAX_PATH)) continue;
        if (_wcsnicmp(path, g_gameDir, wcslen(g_gameDir)) != 0) continue;
        MODULEINFO mi = {};
        GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi));
        char u8[MAX_PATH * 3];
        const wchar_t* name = wcsrchr(path, L'\\');
        Out("  0x%016llX 0x%08lX 0x%08lX %s", (unsigned long long)(ULONG_PTR)mi.lpBaseOfDll, mi.SizeOfImage,
            GetPeTimestamp(mods[i]), U8(name ? name + 1 : path, u8, sizeof(u8)));
    }
}

static void WriteCrashReport(EXCEPTION_POINTERS* ep)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t file[MAX_PATH];
    _snwprintf_s(file, MAX_PATH, _TRUNCATE, L"%srandomiser_crash_%04u-%02u-%02u_%02u-%02u-%02u.log",
                 g_gameDir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    g_out = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_out == INVALID_HANDLE_VALUE) return;

    EXCEPTION_RECORD* er = ep->ExceptionRecord;
    CONTEXT* c = ep->ContextRecord;
    char at[256];
    ULONGLONG now = GetTickCount64();

    Out("Dying Light Script Hook Randomiser %s - crash report", HOOK_VERSION);
    Out("Time: %04u-%02u-%02u %02u:%02u:%02u   Game build: 0x%08lX%s   Thread: %lu",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetPeTimestamp(GetModuleHandleW(nullptr)),
        g_buildKnown ? " (1.55.0)" : "", GetCurrentThreadId());
    Out("");
    Out("What:  0x%08lX %s", er->ExceptionCode, CodeName(er->ExceptionCode));
    Out("Where: %s", Where(er->ExceptionAddress, at, sizeof(at)));
    if ((er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || er->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
        er->NumberParameters >= 2) {
        ULONG_PTR kind = er->ExceptionInformation[0], addr = er->ExceptionInformation[1];
        Out("       tried to %s address 0x%llX%s", kind == 0 ? "read" : kind == 1 ? "write" : "execute",
            (unsigned long long)addr, addr < 0x10000 ? "  (near zero: a missing object, \"null pointer\")" : "");
    }
    Out("Last map: %s", g_map[0] ? g_map : "(none seen yet)");

    if (er->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
        Out("");
        Out("(stack overflow: the rest of the report is skipped, there is no room left to work in)");
    } else {
        __try {
            Out("");
            Out("Registers:");
            Out("  RAX %016llX  RBX %016llX  RCX %016llX  RDX %016llX", c->Rax, c->Rbx, c->Rcx, c->Rdx);
            Out("  RSI %016llX  RDI %016llX  RBP %016llX  RSP %016llX", c->Rsi, c->Rdi, c->Rbp, c->Rsp);
            Out("  R8  %016llX  R9  %016llX  R10 %016llX  R11 %016llX", c->R8, c->R9, c->R10, c->R11);
            Out("  R12 %016llX  R13 %016llX  R14 %016llX  R15 %016llX", c->R12, c->R13, c->R14, c->R15);
            Out("  RIP %016llX", c->Rip);
            WriteStack(*c);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Out("  (call stack incomplete)");
        }

        Out("");
        LONG64 st = g_spawnedCount;
        LONG64 sf = st > (LONG64)ARRAYSIZE(g_spawned) ? st - ARRAYSIZE(g_spawned) : 0;
        Out("Last enemies and characters spawned (%lld of %lld; seconds before the crash, thread, how, preset):", st - sf, st);
        for (LONG64 i = sf; i < st; ++i) {
            const Spawned& e = g_spawned[i % ARRAYSIZE(g_spawned)];
            Out("  %7.2f  %6lu  %-22s %s", (double)(now - e.tick) / 1000.0, e.tid, e.how, e.preset);
        }

        Out("");
        LONG mc = g_mountCount;
        if (mc > (LONG)ARRAYSIZE(g_mounts)) mc = ARRAYSIZE(g_mounts);
        Out("Archives and folders mounted (%ld, in order; later ones win):", mc);
        for (LONG i = 0; i < mc; ++i) Out("  %s %s", g_mounts[i].ours ? "[ours]" : "      ", g_mounts[i].path);

        Out("");
        LONG64 total = g_recentCount;
        LONG64 first = total > (LONG64)ARRAYSIZE(g_recent) ? total - ARRAYSIZE(g_recent) : 0;
        Out("Last files the game opened (%lld of %lld; seconds before the crash, thread, file):", total - first, total);
        bool locked = TryAcquireSRWLockShared(&g_recentLock) != 0;   // never wait: the crash may be inside the lock
        for (LONG64 i = first; i < total; ++i) {
            const OpenedFile& e = g_recent[i % ARRAYSIZE(g_recent)];
            Out("  %7.2f  %6lu  %s", (double)(now - e.tick) / 1000.0, e.tid, e.path);
        }
        if (locked) ReleaseSRWLockShared(&g_recentLock);

        __try { WriteModules(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    Out("");
    Out("The game also writes its own log and a minidump:");
    Out("  %s\\out\\logs  (newest crash_*.log; the game names every log that way)", g_userRoot[0] ? g_userRoot : "Documents\\DyingLight");
    char u8[MAX_PATH * 3];
    Out("  %sdumps", U8(g_gameDir, u8, sizeof(u8)));
    CloseHandle(g_out);
    g_out = INVALID_HANDLE_VALUE;

    Log("CRASH: 0x%08lX %s at %s. Report: %s", er->ExceptionCode, CodeName(er->ExceptionCode),
        Where(er->ExceptionAddress, at, sizeof(at)), U8(file, u8, sizeof(u8)));
}

// ---------------------------------------------------------------- the handlers

static LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter;
static volatile LONG g_reported;
static volatile LONG g_hints;

// 0.15.2: after a crash the game wrote its dump and then never closed: the user had to end it in Task Manager, with
// the mouse still locked to the game (a hidden error window behind the full-screen game; 25 Nov, crash while going
// from the Slums to the main menu after "AutosaveOnQuitGame"). So once our report is written and the game's own
// handler has written its dump, the process ends. A watchdog ends it too if the game's handler hangs.
static DWORD g_crashCode;
static DWORD WINAPI CrashWatchdog(LPVOID)
{
    Sleep(15000);
    TerminateProcess(GetCurrentProcess(), g_crashCode);
    return 0;
}

static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep)
{
    if (!InterlockedExchange(&g_reported, 1)) {
        __try { WriteCrashReport(ep); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {   // free the mouse at once (user32 isn't linked)
        using ClipFn = BOOL(WINAPI*)(const RECT*);
        if (auto clip = (ClipFn)GetProcAddress(u32, "ClipCursor")) clip(nullptr);
    }
    g_crashCode = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 1;
    HANDLE wd = CreateThread(nullptr, 0, CrashWatchdog, nullptr, 0, nullptr);
    if (wd) CloseHandle(wd);
    LONG r = EXCEPTION_CONTINUE_SEARCH;
    if (g_prevFilter) { __try { r = g_prevFilter(ep); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    (void)r;
    Log("Crash: the game's own crash dump is done; closing the game now.");
    TerminateProcess(GetCurrentProcess(), g_crashCode);
    return EXCEPTION_EXECUTE_HANDLER;
}

static bool IsSerious(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_STACK_OVERFLOW: case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION: case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_IN_PAGE_ERROR: case 0xC0000374: case 0xC0000409:
        return true;
    default:
        return false;
    }
}

static LONG CALLBACK FirstChance(EXCEPTION_POINTERS* ep)
{
    EXCEPTION_RECORD* er = ep->ExceptionRecord;
    if (!IsSerious(er->ExceptionCode)) return EXCEPTION_CONTINUE_SEARCH;
    // Our own careful reads (SafeStr) are expected to fault sometimes; not worth a line.
    HMODULE m = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)er->ExceptionAddress, &m) && m == g_self)
        return EXCEPTION_CONTINUE_SEARCH;
    LONG n = InterlockedIncrement(&g_hints);
    if (n <= 20) {
        char at[256];
        Log("Error 0x%08lX (%s) at %s, thread %lu. If the game handles it, nothing happens.%s",
            er->ExceptionCode, CodeName(er->ExceptionCode), Where(er->ExceptionAddress, at, sizeof(at)),
            GetCurrentThreadId(), n == 20 ? " (no more of these lines)" : "");
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void InstallCrashHandler()
{
    static volatile LONG vehOnce;
    if (!InterlockedExchange(&vehOnce, 1)) AddVectoredExceptionHandler(0, FirstChance);

    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(CrashFilter);
    if (prev != CrashFilter) g_prevFilter = prev;
    char at[256];
    Log("Crash report: ready%s%s", g_prevFilter ? ", in front of the game's own crash handler at " : "",
        g_prevFilter ? Where((void*)g_prevFilter, at, sizeof(at)) : "");
}
