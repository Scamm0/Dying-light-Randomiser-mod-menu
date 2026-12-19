// 0.7 research: loot can be anything (RandomiserHook\loot_anything.txt).
//
// How the game fills a container (gamedll 1.55.0):
//   the loot manager (gamedll+0x7882A0, `this` in rdi) finds the container's loot list ("Wardrobe", "Fridge", a body...)
//   by id or name (+0x787060; the manager's lists are a linked list at manager+8, list = [node-8], next = [node],
//   list+8 = id, list+0x10 = name), then calls
//       entry = PickEntry(list, ?, context, &index)          gamedll+0x78DF60, called only from +0x788391
//   which is a weighted pick over the list's "use Set(weight = ...)" entries (rand() * total weight).
//   The chosen entry then puts its items in the container (a virtual call on the entry); the index isn't used.
//
// 0.7.0 swapped the pick (+0x788391) for a pick on a random list, but the rest of the fill still used the container's
// own list: its colour set (weapon tiers) and settings, so weapons stayed grey. 0.7.1 swaps the list itself instead:
// the manager's lookup call at +0x7882BF (E8 -> +0x787060, the first lookup in the fill function) goes through a stub
// to OurLookup, which returns a loot list chosen at random from all of them. Everything after that (the weighted pick,
// tiers, item counts) follows the chosen list, as if the container were that kind. Rolled again every time the game
// fills a container. Quest, challenge, vehicle-part and Bozak lists are left alone, both as targets and as sources.
// If anything looks wrong (unexpected bytes, an exception), it switches itself off and the game's own list is used.

#define _CRT_RAND_S
#include "hook.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

using LookupFn = void* (*)(void* manager, void* key);

static const ULONG_PTR kLookupFn = 0x787060;   // manager's list lookup (by id or name)
static const ULONG_PTR kCallSite = 0x7882BF;   // E8 rel32 -> lookup, first call in the fill function (+0x78827B)

static LookupFn g_lookup;
// True if the module's image covers [off, off + len) (so a patch check can't read past its end).
static bool InImage(HMODULE mod, ULONG_PTR off, ULONG_PTR len)
{
    auto dos = (IMAGE_DOS_HEADER*)mod;
    auto nt = (IMAGE_NT_HEADERS*)((BYTE*)mod + dos->e_lfanew);
    return off + len <= nt->OptionalHeader.SizeOfImage;
}
static volatile bool g_on;
static volatile LONG g_swaps, g_kept, g_logged;

static thread_local unsigned long long t_rng;
static unsigned Roll(unsigned n)
{
    if (!t_rng) {
        unsigned a = 0, b = 0;
        rand_s(&a); rand_s(&b);
        t_rng = ((unsigned long long)a << 32 | b) | 1;
    }
    unsigned long long x = t_rng;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    t_rng = x;
    return (unsigned)(((x * 0x2545F4914F6CDD1Dull) >> 33) % n);
}

static const char* ListName(void* list, char* out, size_t n)
{
    return SafeStr(*(const char**)((BYTE*)list + 0x10), out, n);
}

// Lists that belong to quests, challenges, vehicles or special events: never swapped, never used as a target.
static bool Special(const char* name)
{
    static const char* kSkip[] = { "Cont_Escort", "Challenge", "Bozak", "WhiteNoise", "PartsComponents", "Parts_",
                                   "Fuel", "Quest", "Liveops", "Christmas", "Cont_Lockpick", "AirDrop",
                                   "Craftplan", "CraftPlan", "Blueprint" };   // blueprints: the user found they crowd out other loot
    if (!name || !*name || name[0] == '(') return true;
    for (const char* s : kSkip)
        if (strstr(name, s)) return true;
    return false;
}

static void* OurLookup(void* manager, void* key)
{
    void* list = g_lookup(manager, key);
    if (!g_on || !list || !manager) return list;
    __try {
        char from[96];
        if (!Special(ListName(list, from, sizeof(from)))) {
            void* lists[512];
            int n = 0;
            for (BYTE* node = *(BYTE**)((BYTE*)manager + 8); node && n < 512; node = *(BYTE**)node) {
                void* l = *(void**)(node - 8);
                char nm[96];
                if (l && *(void**)((BYTE*)l + 0x20) && !Special(ListName(l, nm, sizeof(nm)))) lists[n++] = l;
            }
            if (n > 0) {
                void* other = lists[Roll((unsigned)n)];
                InterlockedIncrement(&g_swaps);
                if (InterlockedIncrement(&g_logged) <= 300) {
                    char to[96];
                    Log("Loot: %s -> filled as %s (%d lists)", from, ListName(other, to, sizeof(to)), n);
                }
                return other;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_on = false;
        Log("Loot: exception while choosing a list (code 0x%08lX); 'loot can be anything' switched off", GetExceptionCode());
    }
    InterlockedIncrement(&g_kept);
    return list;
}
// Executable memory within 2 GB of gamedll, for the stub the call site can reach with a rel32.
static BYTE* AllocNear(ULONG_PTR target)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    ULONG_PTR gran = si.dwAllocationGranularity;
    for (ULONG_PTR off = gran; off < 0x7FF00000; off += gran) {
        for (int dir = 0; dir < 2; ++dir) {
            ULONG_PTR a = dir ? target + off : target - off;
            if (dir == 0 && off > target) continue;
            void* p = VirtualAlloc((void*)(a & ~(gran - 1)), 64, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (p) return (BYTE*)p;
        }
    }
    return nullptr;
}

void InstallLootAny()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\loot_anything.txt", g_gameDir);
    if (GetFileAttributesW(sw) == INVALID_FILE_ATTRIBUTES) { Log("Loot can be anything: off"); return; }
    if (!g_buildKnown) { Log("Loot can be anything: off (game build not recognised)"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) { Log("Loot can be anything: gamedll not loaded"); return; }

    if (!InImage(gamedll, kLookupFn, 16) || !InImage(gamedll, kCallSite, 5)) { Log("Loot can be anything: game code too small for this version; left off"); return; }
    BYTE* base = (BYTE*)gamedll;
    BYTE* site = base + kCallSite;
    BYTE* fn = base + kLookupFn;
    static const BYTE kFnStart[] = { 0x48, 0x83, 0xEC, 0x08, 0x48, 0x8B, 0x41, 0x08 };   // sub rsp,8; mov rax,[rcx+8]
    if (site[0] != 0xE8 || site + 5 + *(INT32*)(site + 1) != fn || memcmp(fn, kFnStart, sizeof(kFnStart)) != 0) {
        Log("Loot can be anything: the game code isn't what this version expects; left off");
        return;
    }
    g_lookup = (LookupFn)fn;

    // Stub: jmp [OurLookup] (the manager is already the first argument)
    BYTE* stub = AllocNear((ULONG_PTR)site);
    if (!stub) { Log("Loot can be anything: no memory near the game code; left off"); return; }
    BYTE code[] = { 0xFF, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    *(void**)(code + 6) = (void*)&OurLookup;
    memcpy(stub, code, sizeof(code));
    DWORD old;
    VirtualProtect(stub, 64, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), stub, 64);

    INT64 rel = (INT64)(stub - (site + 5));
    if (rel != (INT32)rel) { Log("Loot can be anything: stub out of reach; left off"); return; }
    g_on = true;
    if (!VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old)) { g_on = false; Log("Loot can be anything: could not patch; left off"); return; }
    *(INT32*)(site + 1) = (INT32)rel;
    VirtualProtect(site + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    Log("Loot can be anything: on (RandomiserHook\\loot_anything.txt). Every container is filled as a random kind of container.");
}

void LootAnyLevelChange(const char* to)
{
    if (g_swaps || g_kept) Log("Loot can be anything: %ld containers filled from a random list, %ld left to the game, before %s", g_swaps, g_kept, to);
}
