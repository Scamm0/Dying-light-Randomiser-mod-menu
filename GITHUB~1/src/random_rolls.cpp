// 0.6 research: truly random rolls.
//
// gamedll and the engine take their random numbers from the C runtime's rand() (ucrt, through
// api-ms-win-crt-utility-l1-1-0.dll). In ucrt every thread has its own rand() state, and a thread
// that never calls srand() starts from seed 1, so it gives the same numbers in the same order on
// every launch. gamedll calls srand() once, with the time (gamedll+0x11B9B00), on whichever thread
// gets there first. Rolls made on any other thread repeat from launch to launch.
//
// Two switches in <game>\RandomiserHook\:
//   random_rolls.txt   threads the game never seeded get a fresh random seed of their own (from the
//                      system's random source), so their rolls differ every launch. A thread the game
//                      did seed keeps the game's own numbers. Recognised game build only.
//   trace_rand.txt     counts rand() calls per place in the game's code, and whether the calling
//                      thread was ever seeded. Every 20 seconds the counts since the last report go to
//                      randomiser_hook.log, so it shows which places roll while the player loots.
// Both only change or watch rand()/srand(); every other call is untouched.

#define _CRT_RAND_S
#include "hook.h"
#include <intrin.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#pragma intrinsic(_ReturnAddress)

using RandFn  = int  (__cdecl*)();
using SrandFn = void (__cdecl*)(unsigned);
static const char* kCrtDll = "api-ms-win-crt-utility-l1-1-0.dll";

static bool g_fix, g_trace;
static RandFn  g_realRand[2];    // 0 = gamedll, 1 = engine (the same function, kept per module)
static SrandFn g_realSrand[2];

static thread_local bool               t_gameSeeded;   // this thread called srand()
static thread_local unsigned long long t_state;        // our generator for unseeded threads (0 = not started)
static volatile LONG g_threadsReseeded;

// ---------------------------------------------------------------- call counting (trace_rand.txt)
struct Site { volatile LONG64 addr; volatile LONG total, unseeded, lastTotal, lastUnseeded; };
static const int kSites = 512;
static Site g_sites[kSites];
static volatile LONG g_siteOverflow;

static void Count(void* ret)
{
    LONG64 a = (LONG64)ret;
    unsigned h = (unsigned)((a >> 2) * 2654435761u) % kSites;
    for (int i = 0; i < kSites; ++i, h = (h + 1) % kSites) {
        LONG64 cur = g_sites[h].addr;
        if (cur == 0) cur = InterlockedCompareExchange64(&g_sites[h].addr, a, 0);
        if (cur == 0 || cur == a) {
            InterlockedIncrement(&g_sites[h].total);
            if (!t_gameSeeded) InterlockedIncrement(&g_sites[h].unseeded);
            return;
        }
    }
    InterlockedIncrement(&g_siteOverflow);
}

static SRWLOCK g_reportLock = SRWLOCK_INIT;

static void Report(const char* why)
{
    AcquireSRWLockExclusive(&g_reportLock);
    char where[128];
    int lines = 0;
    for (int i = 0; i < kSites; ++i) {
        Site& s = g_sites[i];
        if (!s.addr) continue;
        LONG t = s.total, u = s.unseeded;
        LONG dt = t - s.lastTotal, du = u - s.lastUnseeded;
        s.lastTotal = t; s.lastUnseeded = u;
        if (!dt) continue;
        if (!lines++) Log("Rand trace (%s): calls since the last report, per place", why);
        Log("  %-34s %7ld calls, %7ld on unseeded threads (total %ld)", Where((void*)s.addr, where, sizeof(where)), dt, du, t);
    }
    if (g_siteOverflow) Log("  (%ld calls from places not counted: table full)", g_siteOverflow);
    ReleaseSRWLockExclusive(&g_reportLock);
}

// ---------------------------------------------------------------- event reports (0.6.2 research)
// gamedll asks the engine for its event recorder (IGame::GetDataCollector) before it reports a game event, and one of
// those events is "a loot item was drawn" (ChromeSpy::SEventDrawLootItem). With the trace on, each place that asks is
// logged the first 30 times it asks, with the code above it, so the loot code shows up when the player loots.
using GetDcFn = void* (*)(const void* game);
static GetDcFn g_realGetDc;
struct DcSite { volatile LONG64 addr; volatile LONG n; };
static const int kDcSites = 1024;
static DcSite g_dc[kDcSites];

static void* HookGetDc(const void* game)
{
    void* ret = _ReturnAddress();
    LONG64 a = (LONG64)ret;
    unsigned h = (unsigned)((a >> 2) * 2654435761u) % kDcSites;
    for (int i = 0; i < kDcSites; ++i, h = (h + 1) % kDcSites) {
        LONG64 cur = g_dc[h].addr;
        if (cur == 0) cur = InterlockedCompareExchange64(&g_dc[h].addr, a, 0);
        if (cur != 0 && cur != a) continue;
        LONG n = InterlockedIncrement(&g_dc[h].n);
        if (n <= 30) {
            void* fr[8];
            USHORT k = RtlCaptureStackBackTrace(0, 8, fr, nullptr);
            USHORT at = 0;
            while (at < k && fr[at] != ret) ++at;
            char w0[128], w1[128], w2[128];
            Log("Event report #%ld from %s (via %s, %s)", n, Where(ret, w0, sizeof(w0)),
                at + 1 < k ? Where(fr[at + 1], w1, sizeof(w1)) : "?", at + 2 < k ? Where(fr[at + 2], w2, sizeof(w2)) : "?");
        }
        break;
    }
    return g_realGetDc(game);
}

static DWORD WINAPI ReportThread(void*)
{
    for (;;) { Sleep(20000); Report("20 s"); }
}

// ---------------------------------------------------------------- the replacement rand()/srand()
static unsigned long long FreshSeed()
{
    unsigned a = 0, b = 0;
    rand_s(&a); rand_s(&b);
    LARGE_INTEGER q; QueryPerformanceCounter(&q);
    unsigned long long s = ((unsigned long long)a << 32 | b) ^ (unsigned long long)q.QuadPart ^
                           ((unsigned long long)GetCurrentThreadId() << 17);
    return s ? s : 0x9E3779B97F4A7C15ull;
}

// The game's weighted "deck" draw (random manager, gamedll 1.55.0): Draw(this, id) at +0x1135A90 picks an entry by
// rand() % remaining weight, removes that card, and refills the deck when it is empty. Its rand() call returns to
// +0x1135B4F. With the trace on, each such draw is logged with the code that asked for it.
static ULONG_PTR g_drawSite;

static void LogDraw()
{
    void* fr[10];
    USHORT n = RtlCaptureStackBackTrace(0, 10, fr, nullptr);
    for (USHORT i = 0; i + 1 < n; ++i) {
        if ((ULONG_PTR)fr[i] != g_drawSite) continue;
        char a[128], b[128], c[128];
        Log("Deck draw for %s (via %s, %s) thread %lu", Where(fr[i + 1], a, sizeof(a)),
            i + 2 < n ? Where(fr[i + 2], b, sizeof(b)) : "?", i + 3 < n ? Where(fr[i + 3], c, sizeof(c)) : "?",
            GetCurrentThreadId());
        return;
    }
    Log("Deck draw (caller not found on the stack)");
}

static int OurRand(int m, void* ret)
{
    if (g_trace) {
        Count(ret);
        if (g_drawSite && (ULONG_PTR)ret == g_drawSite) LogDraw();
    }
    if (!g_fix || t_gameSeeded) return g_realRand[m]();
    if (!t_state) { t_state = FreshSeed(); InterlockedIncrement(&g_threadsReseeded); }
    // xorshift64*: plenty for game rolls. Same range as rand(): 0..32767.
    unsigned long long x = t_state;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    t_state = x;
    return (int)(((x * 0x2545F4914F6CDD1Dull) >> 49) & 0x7FFF);
}

static void OurSrand(int m, unsigned seed, void* ret)
{
    if (g_trace) {
        char where[128];
        Log("Rand trace: srand(%u) from %s on thread %lu", seed, Where(ret, where, sizeof(where)), GetCurrentThreadId());
    }
    t_gameSeeded = true;
    g_realSrand[m](seed);
}

static int  __cdecl RandGame()            { return OurRand(0, _ReturnAddress()); }
static int  __cdecl RandEngine()          { return OurRand(1, _ReturnAddress()); }
static void __cdecl SrandGame(unsigned s)   { OurSrand(0, s, _ReturnAddress()); }
static void __cdecl SrandEngine(unsigned s) { OurSrand(1, s, _ReturnAddress()); }

static bool SwitchFile(const wchar_t* name)
{
    wchar_t p[MAX_PATH];
    _snwprintf_s(p, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\%s", g_gameDir, name);
    return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

void InstallRandomRolls()
{
    bool wantFix = SwitchFile(L"random_rolls.txt");
    g_trace = SwitchFile(L"trace_rand.txt");
    g_fix = wantFix && g_buildKnown;
    if (!wantFix && !g_trace) { Log("Random rolls: off"); return; }
    if (wantFix && !g_buildKnown) Log("Random rolls: off (game build not recognised)");

    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    HMODULE engine  = GetModuleHandleW(L"engine_x64_rwdi.dll");
    g_realRand[0]  = (RandFn) PatchImportPublic(gamedll, "gamedll", kCrtDll, "rand",  (void*)RandGame);
    g_realSrand[0] = (SrandFn)PatchImportPublic(gamedll, "gamedll", kCrtDll, "srand", (void*)SrandGame);
    g_realRand[1]  = (RandFn) PatchImportPublic(engine,  "engine",  kCrtDll, "rand",  (void*)RandEngine);
    g_realSrand[1] = (SrandFn)PatchImportPublic(engine,  "engine",  kCrtDll, "srand", (void*)SrandEngine);

    // A module whose rand is hooked must have its srand hooked too (or the seeded flag is wrong): undo half hooks.
    for (int m = 0; m < 2; ++m) {
        if (!!g_realRand[m] == !!g_realSrand[m]) continue;
        HMODULE mod = m ? engine : gamedll;
        const char* nm = m ? "engine" : "gamedll";
        if (g_realRand[m])  PatchImportPublic(mod, nm, kCrtDll, "rand",  (void*)g_realRand[m]);
        if (g_realSrand[m]) PatchImportPublic(mod, nm, kCrtDll, "srand", (void*)g_realSrand[m]);
        g_realRand[m] = nullptr; g_realSrand[m] = nullptr;
    }
    Log("Random rolls: %s; trace %s; rand/srand hooked in gamedll %s, engine %s",
        g_fix ? "on (RandomiserHook\\random_rolls.txt): unseeded threads get their own random seed" : "off",
        g_trace ? "on (RandomiserHook\\trace_rand.txt)" : "off",
        g_realRand[0] ? "yes" : "no", g_realRand[1] ? "yes" : "no");
    if (g_trace) {
        if (g_buildKnown && gamedll && ((IMAGE_NT_HEADERS*)((BYTE*)gamedll + ((IMAGE_DOS_HEADER*)gamedll)->e_lfanew))->OptionalHeader.SizeOfImage > 0x1135B4F) g_drawSite = (ULONG_PTR)gamedll + 0x1135B4F;
        static const char* kGetDc = "?GetDataCollector@IGame@@QEBAPEAVIDataCollector@ChromeSpy@@XZ";
        g_realGetDc = engine ? (GetDcFn)GetProcAddress(engine, kGetDc) : nullptr;   // set before the hook can run
        bool dcOk = g_realGetDc && g_buildKnown &&
                    PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", kGetDc, (void*)HookGetDc);
        Log("Event report trace: %s", dcOk ? "on" : "unavailable");
        HANDLE h = CreateThread(nullptr, 0, ReportThread, nullptr, 0, nullptr);
        if (h) CloseHandle(h);
    }
}

void RandomRollsLevelChange(const char* to)
{
    if (g_trace) {
        char why[160];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "level change to %s", to);
        Report(why);
    }
    if (g_fix) Log("Random rolls: %ld game threads given their own random seed so far", g_threadsReseeded);
}
