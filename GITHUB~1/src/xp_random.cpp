// xp_random.cpp (0.26.0 research): random XP (RandomiserHook\xp_random.txt: "min 0.25" / "max 4").
// Every XP gain is multiplied by a factor rolled in game, fresh for each gain.
//
// How XP is paid (gamedll 1.55.0): nearly all XP goes through +0xBB6B90(player, event type, amount, bool, source). Just
// before paying, the game multiplies the amount by +0xBB3380(category), its XP event multiplier (1 normally). Both the XP
// paid and the XP shown come after that. Three places apply it to a real payment, and only those calls are redirected:
//   +0xBB7225  the main function (amount in ebx): Power, Agility, Driver, Legend...
//   +0x167866  Survivor XP, quest rewards included (amount in ebp). Only runs for gains, so XP lost on death is untouched.
//   +0xBB3126  XP paid directly, e.g. airdrops, patrols, containers (amount in r15d)
// Survivor XP from the main function also reaches +0x167866, so the first place leaves category 3 alone (one roll only).
// Other callers of +0xBB3380 (menus that show the multiplier, Be the Zombie) are left alone.
#include "hook.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using MultFn = float (*)(int category);

static const ULONG_PTR kMult = 0xBB3380;
static MultFn g_mult;
static double g_min = 0.25, g_max = 4.0;
static volatile LONG g_gains, g_lines;
static volatile LONG64 g_before, g_after;
static volatile LONG64 g_rng = 0x2545F4914F6CDD1DLL;

static double Roll01()
{
    LONG64 x, nx;
    do {
        x = g_rng;
        ULONG64 v = (ULONG64)x;
        v ^= v >> 12; v ^= v << 25; v ^= v >> 27;
        nx = (LONG64)v;
    } while (InterlockedCompareExchange64(&g_rng, nx, x) != x);
    return (double)(((ULONG64)nx * 0x2545F4914F6CDD1DULL) >> 11) / 9007199254740992.0;
}

// The order of the game's SkillPoints... names.
static const char* CategoryName(int c)
{
    static const char* const n[] = { "General", "Power", "Agility", "Survivor", "Reputation", "Legend", "Driver", "Hellraid" };
    return c >= 0 && c < 8 ? n[c] : "?";
}

static float RandomMult(int category, int amount)
{
    float m = g_mult(category);
    double before = (double)amount * m;
    if (before < 1.0) return m;
    // even on a ratio scale: with 0.25 to 4, half the gains are under the normal amount and half over it
    double f = g_min * pow(g_max / g_min, Roll01());
    if (before * f < 1.0) f = 1.001 / before;                 // never less than 1 XP
    if (before * f > 1000000000.0) f = 1000000000.0 / before; // stay inside the game's 32-bit number
    LONG n = InterlockedIncrement(&g_gains);
    InterlockedAdd64(&g_before, (LONG64)before);
    InterlockedAdd64(&g_after, (LONG64)(before * f));
    if (InterlockedIncrement(&g_lines) <= 300) Log("XP #%ld %s: %.0f -> %.0f (x%.2f)", n, CategoryName(category), floor(before), floor(before * f), f);
    return (float)(m * f);
}

static float XpMain(int category, int amount)
{
    if (category == 3 || category == 4) return g_mult(category);   // Survivor is rolled at +0x167866; reputation isn't XP
    return RandomMult(category, amount);
}
static float XpSurvivor(int category, int amount) { return RandomMult(category, amount); }
static float XpDirect(int category, int amount)
{
    if (category == 4) return g_mult(category);
    return RandomMult(category, amount);
}

struct Site { ULONG_PTR rva; BYTE before[3]; BYTE movAmount[3]; int movLen; void* fn; };
static const Site kSites[] = {
    { 0xBB7225, { 0x41, 0x8B, 0xCE }, { 0x89, 0xDA, 0 },    2, (void*)&XpMain },      // mov ecx,r14d / mov edx,ebx
    { 0x167866, { 0x8D, 0x48, 0x03 }, { 0x89, 0xEA, 0 },    2, (void*)&XpSurvivor },  // lea ecx,[rax+3] / mov edx,ebp
    { 0xBB3126, { 0x41, 0x8B, 0xCE }, { 0x44, 0x89, 0xFA }, 3, (void*)&XpDirect },    // mov ecx,r14d / mov edx,r15d
};

void InstallXpRandom()
{
    char u8[MAX_PATH * 3], file[MAX_PATH * 3];
    U8(g_gameDir, u8, sizeof(u8));
    _snprintf_s(file, sizeof(file), _TRUNCATE, "%sRandomiserHook\\xp_random.txt", u8);
    FILE* f = nullptr;
    if (fopen_s(&f, file, "rb") != 0 || !f) { Log("Random XP: normal"); return; }
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        double v;
        if (sscanf_s(line, " min %lf", &v) == 1) g_min = v;
        else if (sscanf_s(line, " max %lf", &v) == 1) g_max = v;
    }
    fclose(f);
    if (!(g_min >= 0.01)) g_min = 0.01;
    if (!(g_max <= 100.0)) g_max = 100.0;
    if (!(g_max >= g_min)) g_max = g_min;
    if (!g_buildKnown) { Log("Random XP: off (game build not recognised)"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) { Log("Random XP: off (game code not loaded)"); return; }
    BYTE* base = (BYTE*)gamedll;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    // check all three places before changing any
    for (const Site& s : kSites) {
        BYTE* c = base + s.rva;
        if (nt->OptionalHeader.SizeOfImage < 0xBB8000 || memcmp(c - 3, s.before, 3) != 0 || c[0] != 0xE8 || c + 5 + *(INT32*)(c + 1) != base + kMult) {
            Log("Random XP: the game code isn't what this version expects (+0x%llX); left off", (unsigned long long)s.rva);
            return;
        }
    }
    g_mult = (MultFn)(base + kMult);
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    g_rng = (LONG64)((ULONG64)q.QuadPart * 0x9E3779B97F4A7C15ULL) ^ (LONG64)GetTickCount64() | 1;

    // small jump stubs within reach of all three calls: mov edx,<amount> / mov rax,<function> / jmp rax
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    BYTE* mem = nullptr;
    BYTE* mid = base + kSites[0].rva;
    for (ULONG_PTR off = si.dwAllocationGranularity; off < 0x7E000000 && !mem; off += si.dwAllocationGranularity)
        for (int dir = 0; dir < 2 && !mem; ++dir) {
            ULONG_PTR a = dir ? (ULONG_PTR)mid + off : (ULONG_PTR)mid - off;
            mem = (BYTE*)VirtualAlloc((void*)(a & ~(ULONG_PTR)(si.dwAllocationGranularity - 1)), 128, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        }
    if (!mem) { Log("Random XP: no memory near the game code; left off"); return; }
    memset(mem, 0xCC, 128);
    for (int i = 0; i < 3; ++i) {
        BYTE* p = mem + i * 32;
        memcpy(p, kSites[i].movAmount, kSites[i].movLen); p += kSites[i].movLen;
        *p++ = 0x48; *p++ = 0xB8; memcpy(p, &kSites[i].fn, 8); p += 8;
        *p++ = 0xFF; *p++ = 0xE0;
    }
    DWORD old;
    if (!VirtualProtect(mem, 128, PAGE_EXECUTE_READ, &old)) { Log("Random XP: could not prepare; left off"); return; }
    int done = 0;
    for (int i = 0; i < 3; ++i) {
        BYTE* c = base + kSites[i].rva;
        INT64 rel = (INT64)(mem + i * 32 - (c + 5));
        if (rel != (INT32)rel || !VirtualProtect(c + 1, 4, PAGE_EXECUTE_READWRITE, &old)) { Log("Random XP: could not patch +0x%llX", (unsigned long long)kSites[i].rva); continue; }
        *(INT32*)(c + 1) = (INT32)rel;
        VirtualProtect(c + 1, 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), c, 5);
        ++done;
    }
    Log("Random XP: %s. Every XP gain is multiplied by x%.2f to x%.2f, rolled fresh each time", done == 3 ? "on" : done ? "partly on" : "off", g_min, g_max);
}

void XpRandomLevelChange(const char* to)
{
    if (g_gains) Log("Random XP: %ld gains so far, %lld XP became %lld, before %s", g_gains, g_before, g_after, to);
}