// 0.8 research: any item at all (RandomiserHook\items_anything.txt).
//
// How a loot item is made (gamedll 1.55.0): inside a group ("use Set"), the game picks one Item("Name", weight) record
// (weighted pick, rand() at +0x790A27), then builds the item from the record's item number:
//     +0x790ACB  call BuildItem(item, &record.id, 0, 0, 0, 0, level, setType)        BuildItem = +0x6F3350
// BuildItem looks the number up with +0x6F9E40: the master item table is the singleton returned by +0x6F4A20
// (gamedll+0x1D0B2F0); table+0x68 is the root of a tree of groups (left child [n], right child [n+0x10],
// key [n-0x20], item type array [n-0x18], count [n-0x10]). Item number = ((key + 2) << 16) | index in the array.
//
// With the switch on, the call at +0x790ACB goes through a stub to OurBuild, which builds a random item from the
// whole table instead: anything the game has, whether or not any loot list mentions it.
// Item types don't come with a name we know the place of, so on first use the hook looks for the field that holds
// a readable name in (nearly) every item type, writes the whole table to <game>\randomiser_items.txt, and leaves out
// items whose names mark them as quest items, keys, or developer/test items. If no name field is found it swaps
// nothing (and says so in the log). The item level and the group's type still come from the original roll.

#include "hook.h"
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

using BuildFn = void* (*)(void* item, int* desc, UINT64 a3, UINT64 a4, UINT64 a5, UINT64 a6, UINT64 a7, UINT64 a8);
using TableFn = BYTE* (*)();

static const ULONG_PTR kBuildFn  = 0x6F3350;
static const ULONG_PTR kCallSite = 0x790ACB;
static const ULONG_PTR kTableFn  = 0x6F4A20;
static const ULONG_PTR kInvalid  = 0x1BA818C;   // the "no item" number
using TypeOfFn = void* (*)(const int* desc);   // +0x6F9E40: item number -> item type
static const ULONG_PTR kTypeOf = 0x6F9E40;

static BuildFn g_build;
static BuildFn g_shopBuild;
// True if the module's image covers [off, off + len) (so a patch check can't read past its end).
static bool InImage(HMODULE mod, ULONG_PTR off, ULONG_PTR len)
{
    auto dos = (IMAGE_DOS_HEADER*)mod;
    auto nt = (IMAGE_NT_HEADERS*)((BYTE*)mod + dos->e_lfanew);
    return off + len <= nt->OptionalHeader.SizeOfImage;
}
static TableFn g_table;
static BYTE*   g_base;
static volatile bool g_on;
static volatile LONG g_swaps, g_logged;

struct ItemRef { int id; void* type; };
static ItemRef* g_pool;      // items that may be given
static int      g_poolN;
static int      g_nameOff = -1;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;

static thread_local unsigned long long t_rng;
static unsigned Roll(unsigned n)
{
    if (!t_rng) {
        LARGE_INTEGER q; QueryPerformanceCounter(&q);
        t_rng = (q.QuadPart ^ ((unsigned long long)GetCurrentThreadId() << 32) ^ (ULONG_PTR)&q) | 1;
    }
    unsigned long long x = t_rng;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    t_rng = x;
    return (unsigned)(((x * 0x2545F4914F6CDD1Dull) >> 33) % n);
}

// A pointer to a readable identifier ("Firearm_PistolAGen"): 3..80 chars of letters, digits, _ - . space.
static bool ReadName(const void* obj, int off, char* out, size_t n)
{
    __try {
        const char* p = *(const char* const*)((const BYTE*)obj + off);
        if ((ULONG_PTR)p < 0x10000 || ((ULONG_PTR)p & 0xFFFF000000000000ull)) return false;
        size_t i = 0;
        for (; i + 1 < n && i < 80 && p[i]; ++i) {
            char c = p[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ' '))
                return false;
            out[i] = c;
        }
        out[i] = 0;
        return i >= 3 && p[i] == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// 0.16.1: RandomiserHook\items_unnamed.txt (tools\make_item_names.ps1, written at every menu Apply) lists item types with
// no English display name or Visibility(false): zombie head props, finisher/ground-pound "items", enemy-only weapons,
// bullets, effects, bundles. Given as loot they showed a blank name and stuck in the inventory's weapon slots (user,
// 25 Nov). Loaded once; every pool (any item, placed items, shops, rewards) leaves them out through Excluded().
static char** g_unnamed;     // lower-case, sorted
static int    g_unnamedN;
static INIT_ONCE g_unnamedOnce = INIT_ONCE_STATIC_INIT;
static int CmpStr(const void* a, const void* b) { return strcmp(*(char* const*)a, *(char* const*)b); }
static BOOL CALLBACK LoadUnnamed(PINIT_ONCE, PVOID, PVOID*)
{
    wchar_t path[MAX_PATH];
    _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\items_unnamed.txt", g_gameDir);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) { Log("Items: no items_unnamed.txt (press Apply in the menu); items without a name aren't filtered"); return TRUE; }
    int cap = 1024;
    g_unnamed = (char**)HeapAlloc(GetProcessHeap(), 0, sizeof(char*) * cap);
    char line[160];
    while (g_unnamed && fgets(line, sizeof(line), f)) {
        size_t n = strcspn(line, "\r\n"); line[n] = 0;
        if (!n || line[0] == '#') continue;
        if (g_unnamedN == cap) { cap *= 2; char** g = (char**)HeapReAlloc(GetProcessHeap(), 0, g_unnamed, sizeof(char*) * cap); if (!g) break; g_unnamed = g; }
        char* s = (char*)HeapAlloc(GetProcessHeap(), 0, n + 1);
        if (!s) break;
        for (size_t i = 0; i <= n; ++i) s[i] = (char)((line[i] >= 'A' && line[i] <= 'Z') ? line[i] + 32 : line[i]);
        g_unnamed[g_unnamedN++] = s;
    }
    fclose(f);
    if (g_unnamedN) qsort(g_unnamed, g_unnamedN, sizeof(char*), CmpStr);
    Log("Items: %d items without a display name (or hidden) are never given", g_unnamedN);
    return TRUE;
}
static bool Unnamed(const char* low)
{
    InitOnceExecuteOnce(&g_unnamedOnce, LoadUnnamed, nullptr, nullptr);
    if (!g_unnamedN) return false;
    return bsearch(&low, g_unnamed, g_unnamedN, sizeof(char*), CmpStr) != nullptr;
}

static bool Excluded(const char* name)
{
    static const char* kSkip[] = { "quest", "key", "debug", "test", "dummy", "unknown", "tutorial", "story", "unique",
                                   "_dev", "dev_", "placeholder", "template", "default", "empty", "invalid", "cheat",
                                   "craftplan", "craft_plan", "blueprint",   // blueprints: the user found they crowd out other loot
                                   // not real items (0.9.1 shop log): enemy attacks, player moves, menu entries
                                   "spit", "collision", "shockwave", "heavylanding", "menu_", "docket", "paintjob",
                                   "toxic", "_attack", "attack_", "kick", "stomp", "dropkick", "slide", "devcraft", "special_", "zombie_" };
    char low[96];
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof(low); ++i) low[i] = (char)((name[i] >= 'A' && name[i] <= 'Z') ? name[i] + 32 : name[i]);
    low[i] = 0;
    for (const char* s : kSkip)
        if (strstr(low, s)) return true;
    // Filler that crowds out real loot (0.8.1 test): collectable notes/statues, and items only the AI uses.
    if (strstr(low, "collectable") || strstr(low, "fists") || strncmp(low, "ai_", 3) == 0) return true;
    if (i >= 3 && strcmp(low + i - 3, "_ai") == 0) return true;
    return Unnamed(low);
}

// Items the game gives on purpose that must stay as they are: quest items and keys (blueprints may be swapped away).
static bool KeepAsIs(const char* name)
{
    char low[96];
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof(low); ++i) low[i] = (char)((name[i] >= 'A' && name[i] <= 'Z') ? name[i] + 32 : name[i]);
    low[i] = 0;
    return strstr(low, "quest") || strstr(low, "key") || strstr(low, "story") || strstr(low, "unique");
}

// Walks the table's tree of groups; calls fn(id, type) for every item type. Returns the number seen.
template <class F> static int ForEachItem(BYTE* table, F fn)
{
    BYTE* stack[256];
    int sp = 0, seen = 0, nodes = 0;
    BYTE* root = *(BYTE**)(table + 0x68);
    if (root) stack[sp++] = root;
    while (sp > 0 && nodes < 4096) {
        BYTE* n = stack[--sp];
        ++nodes;
        int key = *(int*)(n - 0x20);
        void** arr = *(void***)(n - 0x18);
        unsigned count = *(unsigned*)(n - 0x10);
        for (unsigned i = 0; arr && i < count && i < 0x10000; ++i)
            if (arr[i]) { fn(((key + 2) << 16) | (int)i, arr[i]); ++seen; }
        BYTE* l = *(BYTE**)n;
        BYTE* r = *(BYTE**)(n + 0x10);
        if (l && sp < 256) stack[sp++] = l;
        if (r && sp < 256) stack[sp++] = r;
    }
    return seen;
}

static BOOL CALLBACK BuildPool(PINIT_ONCE, PVOID, PVOID*)
{
    __try {
        BYTE* table = g_table();
        if (!table) { Log("Items: item table not available"); return TRUE; }
        // 1. Collect every item type.
        static ItemRef all[20000];
        int n = 0;
        int seen = ForEachItem(table, [&](int id, void* type) { if (n < 20000) all[n++] = { id, type }; });
        if (n < 50) { Log("Items: only %d item types found (%d seen); left off", n, seen); return TRUE; }
        // 2. Find the name field: the offset where the most item types point to a readable identifier.
        int bestOff = -1, bestHits = 0;
        char buf[96];
        for (int off = 0x08; off <= 0x180; off += 8) {
            int hits = 0;
            for (int i = 0; i < n; ++i) if (ReadName(all[i].type, off, buf, sizeof(buf))) ++hits;
            if (hits > bestHits) { bestHits = hits; bestOff = off; }
        }
        Log("Items: %d item types in the table; name field at +0x%X readable for %d of them", n, bestOff, bestHits);
        // 3. Write the table for reference, and build the pool.
        wchar_t path[MAX_PATH];
        _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%srandomiser_items.txt", g_gameDir);
        HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        g_pool = (ItemRef*)HeapAlloc(GetProcessHeap(), 0, sizeof(ItemRef) * n);
        int kept = 0, copies = 0;
        bool namesOk = bestOff > 0 && bestHits >= n * 8 / 10;
        for (int i = 0; i < n; ++i) {
            bool named = ReadName(all[i].type, bestOff, buf, sizeof(buf));
            if (!named) strcpy_s(buf, "?");
            // Only an item type's main entry: the one the game itself finds for the type's own item number.
            // The table has extra copies of 534 names (e.g. three Melee_WrenchAGen); a shop offering a copy recorded
            // purchases against the main entry, so the copy never left the stock (0.9.5 test: infinite wrench, gnome).
            bool canon = false;
            __try {
                using DescFn = int* (*)(void*);
                int* dd = ((DescFn)(*(void***)all[i].type)[0x1B0 / 8])(all[i].type);
                canon = dd && *dd == all[i].id && ((TypeOfFn)(g_base + kTypeOf))(dd) == all[i].type;
            } __except (EXCEPTION_EXECUTE_HANDLER) { canon = false; }
            if (!canon) ++copies;
            bool use = namesOk && named && canon && !Excluded(buf) && all[i].id != *(int*)(g_base + kInvalid);
            if (use && g_pool) g_pool[kept++] = all[i];
            if (f != INVALID_HANDLE_VALUE) {
                char line[160];
                int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "0x%08X  %-60s %s\r\n", all[i].id, buf, use ? "" : !canon ? "(copy, not given)" : "(not given)");
                DWORD w;
                if (len > 0) WriteFile(f, line, (DWORD)len, &w, nullptr);
            }
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if (!namesOk) { Log("Items: couldn't find item names reliably; nothing swapped (see randomiser_items.txt)"); return TRUE; }
        g_nameOff = bestOff;
        g_poolN = kept;
        Log("Items: %d items can be given, %d left out (%d extra copies; the rest quest items, keys, test items, blueprints); list in randomiser_items.txt", kept, n - kept, copies);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Items: exception while reading the item table (code 0x%08lX); left off", GetExceptionCode());
        g_poolN = 0;
    }
    return TRUE;
}


// ---------------------------------------------------------------- 0.19: random weapon tier, stats and elementals
// (RandomiserHook\weapons_random.txt: "elemental N" = N% chance of an elemental mod)
// BuildItem(item, desc, word, a4, a5, a6, level, tier) packs a generated item's stats into one 32-bit word
// (+0x6F3350): bits 0-2 the tier colour (a8), bits 3-9 the level (a7, clamped to the type's GenLevelMin/Max), bits
// 10-31 a random seed (drand48); damage, durability and price are generated from it. A non-zero word is used as is.
// For every weapon a hooked place builds (loot and bodies at +0x790ACB, placed items at +0x70E5EE/+0x70E74A), the
// hook passes its own word: a random tier (0-4, white to orange), a level within +-10 of the game's (1-60, not clamped
// to the type's range, so damage and durability vary more) and a new seed.
// Elementals: ItemSpawner applies a blueprint to its item with Crafting::Workshop::FakeCraft(item, craftplanType)
// (+0x37BBC0; the "!item.IsValid() || !Crafting::Workshop::FakeCraft(item, craftplan_desc)" check in itemspawner.cpp).
// With the chance in weapons_random.txt the hook calls it on the new weapon with a random weapon mod blueprint from
// RandomiserHook\weapon_mods.txt (tools\make_weapon_mods.ps1: Weapon craftplans with an Elemental and no crafted item).
// FakeCraft checks the blueprint suits the weapon; up to 4 tries, then the weapon stays plain.
static bool IsWeaponName(const char* name);   // with the shop code below
using FakeCraftFn = bool (*)(void* item, void* craftplanType);
static const ULONG_PTR kFakeCraft = 0x37BBC0;
static FakeCraftFn g_fakeCraft;
static bool g_weaponsOn;
static int  g_elementalPct = 25;
static bool g_wildLevels;   // 0.19.1: "range wild": any level 1-60 instead of the game's +-10
static double g_statLo = 1.0, g_statHi = 1.0;   // 0.20: per-weapon stat factors (range loose 0.5-3, wild 0.2-10)
static void** g_mods;
static int    g_modsN;
static INIT_ONCE g_modsOnce = INIT_ONCE_STATIC_INIT;
static volatile LONG g_wpnN, g_wpnLogged, g_modOk, g_modMiss;

static BOOL CALLBACK BuildPool(PINIT_ONCE, PVOID, PVOID*);
static BOOL CALLBACK LoadMods(PINIT_ONCE, PVOID, PVOID*)
{
    InitOnceExecuteOnce(&g_once, BuildPool, nullptr, nullptr);   // finds the name field
    if (g_nameOff < 0 || !g_table) return TRUE;
    wchar_t path[MAX_PATH];
    _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\weapon_mods.txt", g_gameDir);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) { Log("Weapons: no weapon_mods.txt (press Apply in the menu); no elemental mods"); return TRUE; }
    static char names[256][64];
    int nn = 0;
    char line[160];
    while (nn < 256 && fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\r' || line[0] == '\n') continue;
        size_t k = strcspn(line, " \t\r\n"); line[k] = 0;
        if (k && k < 64) strcpy_s(names[nn++], line);
    }
    fclose(f);
    g_mods = (void**)HeapAlloc(GetProcessHeap(), 0, sizeof(void*) * 256);
    if (!g_mods) return TRUE;
    __try {
        ForEachItem(g_table(), [&](int, void* type) {
            char n[96];
            if (g_modsN >= 256 || !ReadName(type, g_nameOff, n, sizeof(n))) return;
            for (int i = 0; i < nn; ++i) if (_stricmp(n, names[i]) == 0) { g_mods[g_modsN++] = type; names[i][0] = 0; break; }
        });
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_modsN = 0; }
    Log("Weapons: %d of %d weapon mod blueprints found in the item table", g_modsN, nn);
    return TRUE;
}

// ---------------------------------------------------------------- 0.21: random repair limits, rolled in game
// AllowedRepairs goes into a record at +0x180 of a weapon's item type, field +0x20 (parser +0x7228F0 called from the
// weapon parser at +0x7417EF), so type+0x1A0. No getter for it was found (the repair code reads the field itself),
// so it can't vary per weapon like 0.20's stats; instead each weapon type gets a new random limit every time a level's
// item table is built (every launch and map), not at menu Apply. Self-check first: weapon_repairs.txt
// (tools\make_weapon_repairs.ps1) holds AllowedRepairs from the game's files; the hook only writes if the field matches
// them for at least 90% of the weapons and 80% of those whose value isn't the usual 3 (so a field that just happens
// to be 3 can't pass). Loose: the game's value x0.5..x3 (0 stays 0); Wild: any 0..10.
static const ULONG_PTR kRepairsOff = 0x1A0;
static void* volatile g_repairsTable;
static SRWLOCK g_repairsLock = SRWLOCK_INIT;
static void ApplyRepairLimits()
{
    if (g_statLo == 1.0 && g_statHi == 1.0) return;
    BYTE* table = g_table ? g_table() : nullptr;
    if (!table || table == g_repairsTable) return;
    AcquireSRWLockExclusive(&g_repairsLock);
    if (table == g_repairsTable) { ReleaseSRWLockExclusive(&g_repairsLock); return; }
    g_repairsTable = table;
    struct Rep { char name[64]; int allowed; };
    static Rep reps[2048];
    static int repsN = -1;
    if (repsN < 0) {
        repsN = 0;
        wchar_t path[MAX_PATH];
        _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\weapon_repairs.txt", g_gameDir);
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"rb") == 0 && f) {
            char line[160];
            while (repsN < 2048 && fgets(line, sizeof(line), f)) {
                if (line[0] == '#') continue;
                char nm[64]; int a;
                if (sscanf_s(line, "%63s %d", nm, (unsigned)sizeof(nm), &a) == 2) { strcpy_s(reps[repsN].name, nm); reps[repsN].allowed = a; ++repsN; }
            }
            fclose(f);
        }
        if (!repsN) Log("Weapons: no weapon_repairs.txt (press Apply in the menu); repair limits left alone");
    }
    if (repsN) {
        __try {
            int seen = 0, match = 0, odd = 0, oddMatch = 0;
            // pass 1: check the field; pass 2: write
            for (int pass = 0; pass < 2; ++pass) {
                if (pass == 1 && !(seen >= 20 && match * 10 >= seen * 9 && (odd == 0 || oddMatch * 10 >= odd * 8))) {
                    Log("Weapons: repair limit field not where expected (%d of %d weapons match, %d of %d unusual ones); left alone", match, seen, oddMatch, odd);
                    break;
                }
                int changed = 0;
                ForEachItem(table, [&](int, void* type) {
                    char n[96];
                    if (!ReadName(type, 0x18, n, sizeof(n))) return;
                    for (int i = 0; i < repsN; ++i) {
                        if (_stricmp(n, reps[i].name) != 0) continue;
                        int* fld = (int*)((BYTE*)type + kRepairsOff);
                        if (pass == 0) {
                            ++seen; if (*fld == reps[i].allowed) ++match;
                            if (reps[i].allowed != 3) { ++odd; if (*fld == reps[i].allowed) ++oddMatch; }
                        } else if (*fld == reps[i].allowed) {
                            int v;
                            if (g_statHi >= 10.0) v = (int)Roll(11);
                            else { double k = exp(log(g_statLo) + (Roll(1000000) / 1000000.0) * (log(g_statHi) - log(g_statLo))); v = (int)(reps[i].allowed * k + 0.5); }
                            if (v > 99) v = 99;
                            *fld = v; ++changed;
                        }
                        break;
                    }
                });
                if (pass == 1) Log("Weapons: repair limits re-rolled for %d weapon types (%s; checked: %d of %d match)", changed, g_statHi >= 10.0 ? "any 0-10" : "x0.5 to x3", match, seen);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { Log("Weapons: exception while setting repair limits (code 0x%08lX); left alone", GetExceptionCode()); }
    }
    ReleaseSRWLockExclusive(&g_repairsLock);
}

// Builds the item; a weapon (when the option is on) gets a random tier, level and stat seed, and maybe an elemental.
static void* BuildMaybeWeapon(BuildFn fn, void* item, int* desc, UINT64 a3, UINT64 a4, UINT64 a5, UINT64 a6, UINT64 a7, UINT64 a8)
{
    if (!g_weaponsOn || !desc || (UINT32)a3 != 0) return fn(item, desc, a3, a4, a5, a6, a7, a8);
    InitOnceExecuteOnce(&g_once, BuildPool, nullptr, nullptr);
    char name[96] = "";
    bool weapon = false;
    __try {
        void* type = ((TypeOfFn)(g_base + kTypeOf))(desc);
        weapon = type && g_nameOff > 0 && ReadName(type, g_nameOff, name, sizeof(name)) && IsWeaponName(name) && !KeepAsIs(name);
    } __except (EXCEPTION_EXECUTE_HANDLER) { weapon = false; }
    if (!weapon) return fn(item, desc, a3, a4, a5, a6, a7, a8);
    ApplyRepairLimits();   // once per item table (each launch and map)
    int base = (int)(UINT32)a7;
    if (base <= 0 || base > 60) base = 12;
    int lvl = base + (int)Roll(21) - 10;
    if (g_wildLevels) lvl = 1 + (int)Roll(60);   // the game's level tables go to 60 (item_level_distribution 1..60)
    if (lvl < 1) lvl = 1; if (lvl > 60) lvl = 60;
    UINT32 tier = Roll(5);
    UINT32 word = (Roll(1u << 22) << 10) | ((UINT32)lvl << 3) | tier;
    void* r = fn(item, desc, word, a4, a5, a6, a7, a8);
    InterlockedIncrement(&g_wpnN);
    const char* mod = "";
    char modName[96] = "";
    if (g_fakeCraft && g_elementalPct > 0 && (int)Roll(100) < g_elementalPct) {
        InitOnceExecuteOnce(&g_modsOnce, LoadMods, nullptr, nullptr);
        bool ok = false;
        for (int tries = 0; tries < 4 && g_modsN > 0 && !ok; ++tries) {
            void* cp = g_mods[Roll((unsigned)g_modsN)];
            __try { ok = g_fakeCraft(item, cp); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; g_fakeCraft = nullptr; Log("Weapons: exception in FakeCraft (code 0x%08lX); elementals off", GetExceptionCode()); break; }
            if (ok && !ReadName(cp, g_nameOff, modName, sizeof(modName))) strcpy_s(modName, "?");
        }
        if (ok) { InterlockedIncrement(&g_modOk); mod = modName; } else { InterlockedIncrement(&g_modMiss); mod = "(no mod fitted)"; }
    }
    if (InterlockedIncrement(&g_wpnLogged) <= 150)
        Log("Weapon: %s tier %u level %d (game: tier %u level %d)%s%s", name, tier, lvl, (unsigned)(a8 & 7), (int)(UINT32)a7, mod[0] ? " + " : "", mod);
    return r;
}

// ---------------------------------------------------------------- 0.20: per-weapon stats past the game's limits, in game
// A weapon in the game is an ItemDescWithContext (vtable gamedll+0x1563750): its type (+0x08, an ItemDescWeapon /
// ItemDescMelee...) plus its word (+0x10: tier | level<<3 | seed<<10). Its stat getters override the type's:
//   slot 0x990 damage (type field +0x240; context version +0x743EE0 runs the tier/level/seed formula, +0x744B50)
//   slot 0xB68 second damage value (+0x2AC)      slot 0xA28 / 0xA30 durability (+0x270 / +0x274)
//   slot 0xA38 critical durability (+0x278)      slot 0x5F8 / 0x610 price (+0x168 / +0x170; passed to the type)
// (found from the script parsers: "CriticalCondition" -> movss [type+278h], "Price" -> [type+168h]/[+170h], and the
// type getters at those slots, e.g. +0x738CF0 = movss xmm0,[rcx+240h]; ret.) All take only the weapon.
// The hook swaps those vtable entries: it calls the game's own getter, then multiplies by a factor made from the
// weapon's own seed (word >> 10), separately for damage, durability and price, spread evenly on a log scale over
// the chosen range. A weapon keeps its factors for good (they come from its saved word), but every weapon made gets
// a new random seed (BuildMaybeWeapon), so every weapon is different. Replaces 0.19.1's weapon_stats.pak, which
// rolled base stats per weapon TYPE at menu Apply (user, 26 Nov: the Script Hook is for in-game randomness).
// Only weapons the player can use: IsWeaponName and not Excluded (AI-only weapons, quest items...), cached per type.
using StatF = float (*)(void* self);
using StatI = int (*)(void* self);
static const ULONG_PTR kCtxVtbl = 0x1563750;
struct StatSlot { unsigned slot; ULONG_PTR expect; int kind; void* orig; };   // kind: 0 damage, 1 durability, 2 price
static StatSlot g_stat[] = { { 0x990, 0x743EE0, 0, nullptr }, { 0xB68, 0x7494A0, 0, nullptr }, { 0xA28, 0x744E90, 1, nullptr },
                             { 0xA30, 0x749710, 1, nullptr }, { 0xA38, 0x7496F0, 1, nullptr }, { 0x5F8, 0x74A040, 2, nullptr },
                             { 0x610, 0x74A010, 2, nullptr } };
static void* volatile g_wpnTypeKey[4096];
static volatile LONG  g_wpnTypeVal[4096];   // 1 = player weapon, 2 = not
static bool IsPlayerWeaponType(void* type)
{
    if (!type) return false;
    // the name field is at +0x18 in 1.55 (0.8.1). Not via BuildPool: building the shared pool before the level's item
    // table is final broke the shops in 0.14.0, and stats are read in menus too.
    const int nameOff = g_nameOff > 0 ? g_nameOff : 0x18;
    unsigned h = (unsigned)(((ULONG_PTR)type >> 4) * 2654435761u) & 4095;
    for (int i = 0; i < 16; ++i, h = (h + 1) & 4095) {
        void* k = g_wpnTypeKey[h];
        if (k == type) return g_wpnTypeVal[h] == 1;
        if (!k) {
            char name[96];
            bool yes = ReadName(type, nameOff, name, sizeof(name)) && IsWeaponName(name) && !Excluded(name);
            g_wpnTypeVal[h] = yes ? 1 : 2;
            if (InterlockedCompareExchangePointer((void* volatile*)&g_wpnTypeKey[h], type, nullptr) == nullptr || g_wpnTypeKey[h] == type) return yes;
        }
    }
    return false;   // table crowded: leave it
}
static double StatFactor(void* self, int kind)
{
    __try {
        UINT32 word = *(UINT32*)((BYTE*)self + 0x10);
        if (!word || !IsPlayerWeaponType(*(void**)((BYTE*)self + 8))) return 1.0;
        unsigned long long x = ((unsigned long long)(word >> 10) + 1) * 0x9E3779B97F4A7C15ull ^ ((unsigned long long)(kind + 1) * 0xC2B2AE3D27D4EB4Full);
        x ^= x >> 31; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 29;
        double u = (double)(x >> 11) / 9007199254740992.0;   // 0..1
        return exp(log(g_statLo) + u * (log(g_statHi) - log(g_statLo)));
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1.0; }
}
template <int I> static float StatHookF(void* self) { float v = ((StatF)g_stat[I].orig)(self); return (float)(v * StatFactor(self, g_stat[I].kind)); }
template <int I> static int StatHookI(void* self)
{
    int v = ((StatI)g_stat[I].orig)(self);
    double r = v * StatFactor(self, g_stat[I].kind);
    return r > 2000000000.0 ? 2000000000 : (int)(r + 0.5);
}
static bool g_statsInstalled;
static void InstallWeaponStats(BYTE* base)
{
    if (g_statLo == 1.0 && g_statHi == 1.0) return;
    if (g_statsInstalled) return;
    if (!InImage((HMODULE)base, kCtxVtbl, 0xC00)) { Log("Weapons: game code too small; stats left vanilla"); return; }
    void** vt = (void**)(base + kCtxVtbl);
    for (auto& s : g_stat) if ((BYTE*)vt[s.slot / 8] != base + s.expect) { Log("Weapons: weapon stat getters aren't what this version expects; stats left vanilla"); return; }
    void* hooks[] = { (void*)&StatHookF<0>, (void*)&StatHookF<1>, (void*)&StatHookF<2>, (void*)&StatHookF<3>, (void*)&StatHookF<4>,
                      (void*)&StatHookI<5>, (void*)&StatHookI<6> };
    DWORD old;
    if (!VirtualProtect(vt, 0xC00, PAGE_READWRITE, &old)) { Log("Weapons: could not patch the stat getters"); return; }
    for (int i = 0; i < (int)ARRAYSIZE(g_stat); ++i) { g_stat[i].orig = vt[g_stat[i].slot / 8]; vt[g_stat[i].slot / 8] = hooks[i]; }
    g_statsInstalled = true;
    VirtualProtect(vt, 0xC00, old, &old);
    Log("Weapons: per-weapon stats on: damage, durability and price each x%.1f to x%.0f, from each weapon's own seed", g_statLo, g_statHi);
}

// weapons_random.txt: read once; FakeCraft checked. Called by the installs below (needs g_base).
static bool LoadWeaponConfig()
{
    static int state = -1;
    if (state >= 0) return state == 1;
    state = 0;
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\weapons_random.txt", g_gameDir);
    FILE* f = nullptr;
    if (_wfopen_s(&f, sw, L"rb") != 0 || !f) return false;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (_strnicmp(line, "elemental", 9) == 0) g_elementalPct = atoi(line + 9);
        else if (_strnicmp(line, "range wild", 10) == 0) { g_wildLevels = true; g_statLo = 0.2; g_statHi = 10.0; }
        else if (_strnicmp(line, "range loose", 11) == 0) { g_statLo = 0.5; g_statHi = 3.0; }
    }
    fclose(f);
    if (g_elementalPct < 0) g_elementalPct = 0; if (g_elementalPct > 100) g_elementalPct = 100;
    static const BYTE kFakeStart[] = { 0x40, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x48, 0x48, 0x8B, 0xFA, 0x48, 0x8B, 0xF1 };
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (gamedll && InImage(gamedll, kFakeCraft, sizeof(kFakeStart)) && memcmp((BYTE*)gamedll + kFakeCraft, kFakeStart, sizeof(kFakeStart)) == 0)
        g_fakeCraft = (FakeCraftFn)((BYTE*)gamedll + kFakeCraft);
    g_weaponsOn = true;
    state = 1;
    if (gamedll) InstallWeaponStats((BYTE*)gamedll);
    Log("Weapons: on (RandomiserHook\\weapons_random.txt): random tier, %s level and stats for every weapon made; elemental mod chance %d%%%s",
        g_wildLevels ? "any (1-60)" : "nearby (+-10)", g_elementalPct, g_fakeCraft ? "" : " (FakeCraft not as expected: no elementals)");
    return true;
}

static bool g_lootSiteHooked;   // 0.23: the loot item call site is patched (any item can then switch live)
static void* OurBuild(void* item, int* desc, UINT64 a3, UINT64 a4, UINT64 a5, UINT64 a6, UINT64 a7, UINT64 a8)
{
    if (g_on && desc) {
        InitOnceExecuteOnce(&g_once, BuildPool, nullptr, nullptr);
        if (g_poolN > 0) {
            __try {
                // Quest items and keys the game gives on purpose are left alone.
                char from[96] = "?";
                void* srcType = ((TypeOfFn)(g_base + kTypeOf))(desc);
                bool named = srcType && ReadName(srcType, g_nameOff, from, sizeof(from));
                if (!named || !KeepAsIs(from)) {
                    const ItemRef* pick = &g_pool[Roll((unsigned)g_poolN)];
                    // The picked type's own description (permanent, like the record's), not a copy on our stack: the
                    // game may keep the pointer after BuildItem returns (0.11.1; random engine/heap crashes before).
                    using DescFn = int* (*)(void*);
                    int* d = ((DescFn)(*(void***)pick->type)[0x1B0 / 8])(pick->type);
                    if (!d || *d != pick->id) return BuildMaybeWeapon(g_build, item, desc, a3, a4, a5, a6, a7, a8);
                    InterlockedIncrement(&g_swaps);
                    if (InterlockedIncrement(&g_logged) <= 300) {
                        char to[96];
                        if (!ReadName(pick->type, g_nameOff, to, sizeof(to))) strcpy_s(to, "?");
                        Log("Item: %s -> %s", from, to);
                    }
                    return BuildMaybeWeapon(g_build, item, d, a3, a4, a5, a6, a7, a8);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                g_on = false;
                Log("Items: exception while swapping (code 0x%08lX); 'any item' switched off", GetExceptionCode());
            }
        }
    }
    return BuildMaybeWeapon(g_build, item, desc, a3, a4, a5, a6, a7, a8);
}
static BYTE* AllocNearItems(ULONG_PTR target)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    ULONG_PTR gran = si.dwAllocationGranularity;
    for (ULONG_PTR off = gran; off < 0x7FF00000; off += gran) {
        for (int dir = 0; dir < 2; ++dir) {
            if (dir == 0 && off > target) continue;
            ULONG_PTR a = dir ? target + off : target - off;
            void* p = VirtualAlloc((void*)(a & ~(gran - 1)), 64, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (p) return (BYTE*)p;
        }
    }
    return nullptr;
}

void InstallItemsAny()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\items_anything.txt", g_gameDir);
    bool itemsOn = GetFileAttributesW(sw) != INVALID_FILE_ATTRIBUTES;
    bool weaponsOn = g_buildKnown && LoadWeaponConfig();   // the loot item hook is also needed for random weapon stats
    if (!itemsOn && !weaponsOn) { Log("Any item: off"); return; }
    if (!g_buildKnown) { Log("Any item: off (game build not recognised)"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) return;
    if (!InImage(gamedll, kBuildFn, 16) || !InImage(gamedll, kCallSite, 5) || !InImage(gamedll, kTableFn, 16) || !InImage(gamedll, kInvalid, 4)) { Log("Any item: game code too small for this version; left off"); return; }
    g_base = (BYTE*)gamedll;
    BYTE* site = g_base + kCallSite;
    BYTE* fn = g_base + kBuildFn;
    BYTE* tf = g_base + kTableFn;
    static const BYTE kBuildStart[] = { 0x48, 0x8B, 0xC4, 0x55, 0x48, 0x81, 0xEC, 0xB0, 0x00, 0x00, 0x00 };
    static const BYTE kTableStart[] = { 0x48, 0x83, 0xEC, 0x28, 0x65, 0x48, 0x8B, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00 };
    if (site[0] != 0xE8 || site + 5 + *(INT32*)(site + 1) != fn || memcmp(fn, kBuildStart, sizeof(kBuildStart)) != 0 ||
        memcmp(tf, kTableStart, sizeof(kTableStart)) != 0) {
        Log("Any item: the game code isn't what this version expects; left off");
        return;
    }
    g_build = (BuildFn)fn;
    g_table = (TableFn)tf;
    BYTE* stub = AllocNearItems((ULONG_PTR)site);
    if (!stub) { Log("Any item: no memory near the game code; left off"); return; }
    BYTE code[] = { 0xFF, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    *(void**)(code + 6) = (void*)&OurBuild;
    memcpy(stub, code, sizeof(code));
    DWORD old;
    VirtualProtect(stub, 64, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), stub, 64);
    INT64 rel = (INT64)(stub - (site + 5));
    if (rel != (INT32)rel) { Log("Any item: stub out of reach; left off"); return; }
    g_on = itemsOn;
    if (!VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old)) { g_on = false; g_weaponsOn = false; Log("Any item: could not patch; left off"); return; }
    *(INT32*)(site + 1) = (INT32)rel;
    VirtualProtect(site + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    g_lootSiteHooked = true;
    if (itemsOn) Log("Any item: on (RandomiserHook\\items_anything.txt). Every loot item is rolled from the whole item table.");
    else Log("Any item: off; the loot item hook is on for random weapon stats only");
}

void ItemsAnyLevelChange(const char* to)
{
    if (g_swaps) Log("Any item: %ld items swapped before %s", g_swaps, to);
}

// ---------------------------------------------------------------- item build trace (0.9 research)
// RandomiserHook\trace_items.txt: every call into BuildItem (+0x6F3350, 73 callers) is counted per calling place,
// and the first 8 from each place are logged with the item's name and the two callers above. Opening a shop or the
// Quartermaster, and a restock, then shows which places build shop stock.
// BuildItem starts with `mov rax,rsp; push rbp; sub rsp,0B0h` (11 bytes, no rip-relative parts), so the detour
// is a 5-byte jmp to a nearby stub, and the trampoline runs those 11 bytes and jumps back to +11.
struct BtSite { volatile LONG64 addr; volatile LONG n; };
static BtSite g_bt[512];
static BYTE* g_tramp;
static volatile LONG g_btLines;

static void* BuildDetour(void* item, int* desc, UINT64 a3, UINT64 a4, UINT64 a5, UINT64 a6, UINT64 a7, UINT64 a8)
{
    void* ret = _ReturnAddress();
    LONG64 a = (LONG64)ret;
    unsigned h = (unsigned)((a >> 2) * 2654435761u) % 512;
    for (int i = 0; i < 512; ++i, h = (h + 1) % 512) {
        LONG64 cur = g_bt[h].addr;
        if (cur == 0) cur = InterlockedCompareExchange64(&g_bt[h].addr, a, 0);
        if (cur != 0 && cur != a) continue;
        LONG n = InterlockedIncrement(&g_bt[h].n);
        // 0.13.2: up to 60 per place with 5 callers, skipping places already known to be noise (enemy weapons, fists,
        // start-up, shop stock, FakeItem), to tell quest/encounter rewards from pickups at +0xA7716E.
        static const ULONG_PTR kNoise[] = { 0xBD79C1, 0x1D9D86, 0xA42BEB, 0x6F367C, 0x6F9AA8, 0xF7E295, 0x70E74F, 0x70E5F3, 0x711CD5, 0xC38B0C };
        bool noise = false;
        for (ULONG_PTR o : kNoise) noise |= (ULONG_PTR)ret == (ULONG_PTR)g_base + o;
        if (!noise && n <= 60 && InterlockedIncrement(&g_btLines) <= 4000) {
            char name[96] = "?";
            __try {
                void* type = desc ? ((TypeOfFn)(g_base + kTypeOf))(desc) : nullptr;
                if (!type || !ReadName(type, 0x18, name, sizeof(name))) strcpy_s(name, "?");
            } __except (EXCEPTION_EXECUTE_HANDLER) { strcpy_s(name, "(unreadable)"); }
            void* fr[12];
            USHORT k = RtlCaptureStackBackTrace(0, 12, fr, nullptr);
            USHORT at = 0;
            while (at < k && fr[at] != ret) ++at;
            char w0[96], w1[96], w2[96];
            char w3[96], w4[96], w5[96];
            Log("Build #%ld at %s (via %s < %s < %s < %s < %s): %s", n, Where(ret, w0, sizeof(w0)),
                at + 1 < k ? Where(fr[at + 1], w1, sizeof(w1)) : "?", at + 2 < k ? Where(fr[at + 2], w2, sizeof(w2)) : "?",
                at + 3 < k ? Where(fr[at + 3], w3, sizeof(w3)) : "?", at + 4 < k ? Where(fr[at + 4], w4, sizeof(w4)) : "?",
                at + 5 < k ? Where(fr[at + 5], w5, sizeof(w5)) : "?", name);
        }
        break;
    }
    return ((BuildFn)g_tramp)(item, desc, a3, a4, a5, a6, a7, a8);
}

void InstallBuildTrace()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\trace_items.txt", g_gameDir);
    if (GetFileAttributesW(sw) == INVALID_FILE_ATTRIBUTES) return;
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!g_buildKnown || !gamedll || !InImage(gamedll, kBuildFn, 16) || !InImage(gamedll, kTypeOf, 8)) { Log("Item build trace: unavailable"); return; }
    g_base = (BYTE*)gamedll;
    BYTE* fn = g_base + kBuildFn;
    static const BYTE kBuildStart[] = { 0x48, 0x8B, 0xC4, 0x55, 0x48, 0x81, 0xEC, 0xB0, 0x00, 0x00, 0x00 };
    if (memcmp(fn, kBuildStart, sizeof(kBuildStart)) != 0) { Log("Item build trace: BuildItem isn't what this version expects"); return; }
    BYTE* mem = AllocNearItems((ULONG_PTR)fn);
    if (!mem) { Log("Item build trace: no memory near the game code"); return; }
    // [0]  jmp [rip+0] -> BuildDetour          [16] the 11 original bytes, then jmp [rip+0] -> fn+11
    BYTE* stub = mem;
    BYTE* tramp = mem + 16;
    BYTE j[] = { 0xFF, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    *(void**)(j + 6) = (void*)&BuildDetour;
    memcpy(stub, j, sizeof(j));
    memcpy(tramp, kBuildStart, sizeof(kBuildStart));
    *(void**)(j + 6) = fn + sizeof(kBuildStart);
    memcpy(tramp + sizeof(kBuildStart), j, sizeof(j));
    DWORD old;
    VirtualProtect(mem, 64, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), mem, 64);
    INT64 rel = (INT64)(stub - (fn + 5));
    if (rel != (INT32)rel) { Log("Item build trace: stub out of reach"); return; }
    g_tramp = tramp;
    if (g_build == (BuildFn)fn) g_build = (BuildFn)tramp;   // the loot swap calls the original without the trace
    if (!VirtualProtect(fn, 5, PAGE_EXECUTE_READWRITE, &old)) { Log("Item build trace: could not patch"); return; }
    BYTE e9[5] = { 0xE9 };
    *(INT32*)(e9 + 1) = (INT32)rel;
    memcpy(fn, e9, 5);
    VirtualProtect(fn, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, 5);
    Log("Item build trace: on (RandomiserHook\\trace_items.txt)");
}
// ---------------------------------------------------------------- random shop stock (0.9.5)
// How shops work (gamedll 1.55.0): a shop keeps no stock list. Every time it's opened or something is bought, the
// stock loop (+0xF7DB10, vtbl slot 0x60 of BuyAssortmentSet / RedeemDocketAssortmentSet / CampanionItemAssortmentSet)
// regenerates the offers. For each slot (index in ctx+0x5C) it asks the set to pick an item type
// (vtbl slot 0x70: +0xF7DFC0 for shops, +0xF89AB0 for the Quartermaster's dockets and companion items), with choices
// that are a fixed calculation from the shop's restock values, so the stock looks the same until the next restock.
// The picked "template" IS an item type (the shop calls the same item-type methods on it as BuildItem does); it's
// built with BuildItem(type->desc), priced, and checked against the "already bought" tally, all keyed to that type.
//
// 0.9.1-0.9.4 swapped the item at build time (+0xF7E290). That changed what was shown but not the type the shop
// thought it was offering, so the tally never matched what was bought (bought items stayed: infinite purchases), and
// the same call also builds the player's sell list. 0.9.5 instead replaces slot 0x70 in those three vtables: the
// shop's own pick runs, and its result is replaced by an item type from the any-item pool, chosen with a fixed hash
// of the original pick and the slot's restock values. Everything after (build, price, tally, removal, the sell list)
// is the game's own code working on the new type, so bought items go away, the stock stays put between visits and
// across reloads, and changes at every restock. Progression gear (grappling hook, UV light, flashlight, lockpicks),
// quest items and keys stay as the shop picked them.
static volatile LONG g_shopSwaps, g_shopLogged;

static bool ShopKeep(const char* name)
{
    char low[96];
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof(low); ++i) low[i] = (char)((name[i] >= 'A' && name[i] <= 'Z') ? name[i] + 32 : name[i]);
    low[i] = 0;
    return KeepAsIs(name) || strstr(low, "grappl") || strstr(low, "uvemitter") || strstr(low, "uv_") ||
           strstr(low, "flashlight") || strstr(low, "lockpick");
}

static unsigned long long Mix(unsigned long long x)
{
    x ^= x >> 33; x *= 0xFF51AFD7ED558CCDull; x ^= x >> 33; x *= 0xC4CEB9FE1A85EC53ull; x ^= x >> 33;
    return x;
}

using PickTypeFn = void* (*)(void* set, void* a2, BYTE* ctx, int* index);
static const ULONG_PTR kVtBuy = 0x17CB200, kVtRedeem = 0x17D2FD8, kVtCompanion = 0x17D30A8;
static const ULONG_PTR kPickBuy = 0xF7DFC0, kPickOther = 0xF89AB0;
static PickTypeFn g_pickBuy, g_pickOther;

// Weapon slots and other slots (0.9.10). In-game tests 0.9.5-0.9.9: purchases were always recorded correctly, but a
// weapon swapped into a slot that originally sold a non-weapon (a stack of medkits, sugar, arrows) stayed on sale
// forever, while non-weapons in any slot and weapons in weapon slots behaved. So a slot keeps its kind: weapon slots
// roll from the weapons in the pool, other slots from the rest. Still a fresh random item at every restock.
static bool IsWeaponName(const char* name)
{
    char low[96];
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof(low); ++i) low[i] = (char)((name[i] >= 'A' && name[i] <= 'Z') ? name[i] + 32 : name[i]);
    low[i] = 0;
    static const char* kNot[] = { "throwable", "bundle", "ammo", "bullet", "arrow", "bolt", "craft", "medkit", "booster" };
    for (const char* s : kNot) if (strstr(low, s)) return false;
    static const char* kYes[] = { "melee", "firearm", "mel_", "bow", "hrsword", "hrscepter", "hrmace", "hraxe", "hrhammer",
                                  "hrkhopesh", "hrlongsword", "hrbigaxe", "crossbow", "shield", "cleaver", "machete", "sword",
                                  "katana", "hammer", "knife", "axe", "mace", "pickaxe", "scythe", "sickle", "spear", "rifle",
                                  "pistol", "shotgun", "revolver", "submachine", "wrench", "pipe", "crowbar", "baton", "club" };
    for (const char* s : kYes) if (strstr(low, s)) return true;
    return false;
}

static ItemRef* g_weapons;  static int g_weaponsN;
static ItemRef* g_others;   static int g_othersN;
static INIT_ONCE g_splitOnce = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK SplitPool(PINIT_ONCE, PVOID, PVOID*)
{
    if (g_poolN <= 0) return TRUE;
    g_weapons = (ItemRef*)HeapAlloc(GetProcessHeap(), 0, sizeof(ItemRef) * g_poolN);
    g_others = (ItemRef*)HeapAlloc(GetProcessHeap(), 0, sizeof(ItemRef) * g_poolN);
    if (!g_weapons || !g_others) return TRUE;
    for (int i = 0; i < g_poolN; ++i) {
        char nm[96];
        bool w = ReadName(g_pool[i].type, g_nameOff, nm, sizeof(nm)) && IsWeaponName(nm);
        if (w) g_weapons[g_weaponsN++] = g_pool[i]; else g_others[g_othersN++] = g_pool[i];
    }
    Log("Random shop stock: %d weapons and %d other items for shop slots", g_weaponsN, g_othersN);
    return TRUE;
}
// Stock limits (0.9.8). Each item set has a purchase limit (vtbl slot 0x28 = +0x236B80: `mov eax,[rcx+78h]`); the stock
// loop hides a slot once its bought count reaches it. Sets without Limited() in shop_assortment.scr (the
// Quartermaster's bow and arrows, ammo, crafting...) have a large limit, so a random weapon swapped into one could be
// bought forever (0.9.7 tally log: Melee_AxeBigALegendary1 in the Bow set, bought 5, still shown). Sets the hook has
// swapped an item in now report a limit of 1: every random item can be bought once per restock.
static void* volatile g_swappedSets[512];
using LimitFn = int (*)(void* set);
static const ULONG_PTR kLimitFn = 0x236B80;
static volatile LONG g_limitLogged;

static void MarkSwapped(void* set)
{
    unsigned h = (unsigned)(((ULONG_PTR)set >> 4) * 2654435761u) % 512;
    for (int i = 0; i < 512; ++i, h = (h + 1) % 512) {
        void* cur = g_swappedSets[h];
        if (cur == set) return;
        if (!cur && InterlockedCompareExchangePointer(&g_swappedSets[h], set, nullptr) == nullptr) return;
        if (g_swappedSets[h] == set) return;
    }
}

static bool IsSwapped(void* set)
{
    unsigned h = (unsigned)(((ULONG_PTR)set >> 4) * 2654435761u) % 512;
    for (int i = 0; i < 512; ++i, h = (h + 1) % 512) {
        void* cur = g_swappedSets[h];
        if (cur == set) return true;
        if (!cur) return false;
    }
    return false;
}

// The stock loop only checks the bought tally when vtbl slot 0x20 (+0xF7D460: `[set+0x78] > 0`) says the set is
// limited. Unlimited sets (limit 0: medkits, crafting, ammo...) skipped the check entirely, so a random weapon put
// in one could be bought forever (0.9.8 test: Melee_MacheteE2 in set 19, bought 3). Throwables and other one-off
// items were still removed by the separate "already owned" check, which is why only weapons stayed.
static const ULONG_PTR kIsLimitedFn = 0xF7D460;
using IsLimitedFn = bool (*)(void* set);
static bool OurIsLimited(void* set)
{
    return IsSwapped(set) || ((IsLimitedFn)(g_base + kIsLimitedFn))(set);
}
static int OurLimit(void* set)
{
    int limit = ((LimitFn)(g_base + kLimitFn))(set);
    if (limit != 1 && IsSwapped(set)) {   // 0 = unlimited (0.9.8 missed these: medkit/crafting sets)
        if (InterlockedIncrement(&g_limitLogged) <= 40) Log("Shop: set id %d had limit %d, now 1 (holds random items)", *(int*)((BYTE*)set + 8), limit);
        return 1;
    }
    return limit;
}
// Research (0.9.7): the shop's "already bought" tally. [ctx+0x18]->vtbl[0x20]() returns {records*, count}; a record is
// 32 bytes {type*, +8, +0xC, +0x10, +0x14, bought +0x18}. The stock loop hides a slot when a record matches
// (type, slot's tier value, ctx+0x24, set+8, ctx+0x4C) and its count reaches the set's limit. Logged whenever it
// changes, so a purchase of an item that stays on sale can be compared with one that goes away.
static unsigned long long g_tallySig;
static volatile LONG g_tallyDumps;

static void DumpTally(BYTE* ctx, void* set)
{
    __try {
        BYTE* tally = *(BYTE**)(ctx + 0x18);
        if (!tally) return;
        using RecFn = BYTE* (*)(void*);
        BYTE* v = ((RecFn)(*(void***)tally)[0x20 / 8])(tally);
        if (!v) return;
        BYTE* recs = *(BYTE**)v;
        unsigned n = *(unsigned*)(v + 8);
        unsigned long long sig = Mix((ULONG_PTR)tally ^ n);
        for (unsigned i = 0; i < n && i < 256; ++i) sig = Mix(sig ^ *(unsigned long long*)(recs + i * 32 + 0x18) ^ *(unsigned long long*)(recs + i * 32));
        if (sig == g_tallySig || InterlockedIncrement(&g_tallyDumps) > 60) return;
        g_tallySig = sig;
        Log("Shop tally (tally %p, set id %d, ctx+24 %d, ctx+4C %d): %u records", tally, *(int*)((BYTE*)set + 8),
            *(int*)(ctx + 0x24), *(int*)(ctx + 0x4C), n);
        for (unsigned i = 0; i < n && i < 40; ++i) {
            BYTE* r = recs + i * 32;
            char nm[96];
            void* ty = *(void**)r;
            if (!ty || !ReadName(ty, g_nameOff, nm, sizeof(nm))) strcpy_s(nm, "?");
            Log("  %-44s tier %d  %d  %d  %d  bought %d", nm, *(int*)(r + 8), *(int*)(r + 0xC), *(int*)(r + 0x10), *(int*)(r + 0x14), *(int*)(r + 0x18));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
static void* OurPickType(void* set, void* a2, BYTE* ctx, int* index)
{
    void* vt = *(void**)set;
    PickTypeFn real = (vt == g_base + kVtBuy) ? g_pickBuy : g_pickOther;
    int tierIn = index ? *index : 0;
    void* type = real(set, a2, ctx, index);
    if (ctx && g_poolN > 0) DumpTally(ctx, set);
    if (!type) return type;
    InitOnceExecuteOnce(&g_once, BuildPool, nullptr, nullptr);
    if (g_poolN <= 0) return type;
    __try {
        char from[96];
        if (!ReadName(type, g_nameOff, from, sizeof(from))) strcpy_s(from, "?");
        if (ShopKeep(from)) return type;
        unsigned long long h = Mix((ULONG_PTR)type ^ 0x5EED5A1Eull);
        h = Mix(h ^ (unsigned)(index ? *index : 0));
        if (ctx) {
            h = Mix(h ^ ((unsigned long long)*(unsigned*)(ctx + 0x5C) << 32 | *(unsigned*)(ctx + 0x48)));
            h = Mix(h ^ ((unsigned long long)*(unsigned*)(ctx + 0x24) << 32 | *(unsigned*)(ctx + 0x4C)));
            h = Mix(h ^ *(unsigned*)(ctx + 0x08));
        }
        InitOnceExecuteOnce(&g_splitOnce, SplitPool, nullptr, nullptr);
        bool weaponSlot = IsWeaponName(from);
        const ItemRef* list = weaponSlot ? g_weapons : g_others;
        int listN = weaponSlot ? g_weaponsN : g_othersN;
        if (!list || listN <= 0) return type;
        const ItemRef* pick = &list[h % (unsigned)listN];
        MarkSwapped(set);
        InterlockedIncrement(&g_shopSwaps);
        if (InterlockedIncrement(&g_shopLogged) <= 300) {
            char to[96];
            if (!ReadName(pick->type, g_nameOff, to, sizeof(to))) strcpy_s(to, "?");
            Log("Shop item: %s -> %s (%s, slot %u, tier in %d out %d, set id %d)", from, to, vt == g_base + kVtBuy ? "shop" : "quartermaster/companion",
                ctx ? *(unsigned*)(ctx + 0x5C) : 0, tierIn, index ? *index : 0, *(int*)((BYTE*)set + 8));
        }
        return pick->type;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Shops: exception while swapping (code 0x%08lX); this slot left as it was", GetExceptionCode());
    }
    return type;
}

static bool PatchIsLimited(ULONG_PTR vtable)
{
    void** slot = (void**)(g_base + vtable + 0x20);
    static const BYTE kCode[] = { 0x83, 0x79, 0x78, 0x00, 0x0F, 0x97, 0xC0, 0xC3 };   // cmp dword [rcx+78h],0; seta al; ret
    if (*slot != g_base + kIsLimitedFn || memcmp(g_base + kIsLimitedFn, kCode, sizeof(kCode)) != 0) return false;
    DWORD old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    *slot = (void*)&OurIsLimited;
    VirtualProtect(slot, 8, old, &old);
    return true;
}
static bool PatchLimit(ULONG_PTR vtable)
{
    void** slot = (void**)(g_base + vtable + 0x28);
    static const BYTE kLimitCode[] = { 0x8B, 0x41, 0x78, 0xC3 };   // mov eax,[rcx+78h]; ret
    if (*slot != g_base + kLimitFn || memcmp(g_base + kLimitFn, kLimitCode, sizeof(kLimitCode)) != 0) return false;
    DWORD old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    *slot = (void*)&OurLimit;
    VirtualProtect(slot, 8, old, &old);
    return true;
}
static bool PatchSlot(ULONG_PTR vtable, ULONG_PTR expected)
{
    void** slot = (void**)(g_base + vtable + 0x70);
    if (*slot != g_base + expected) return false;
    DWORD old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    *slot = (void*)&OurPickType;
    VirtualProtect(slot, 8, old, &old);
    return true;
}

void InstallShopsAny()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\shops_anything.txt", g_gameDir);
    if (GetFileAttributesW(sw) == INVALID_FILE_ATTRIBUTES) { Log("Random shop stock: off"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!g_buildKnown || !gamedll) { Log("Random shop stock: off (game build not recognised)"); return; }
    if (!InImage(gamedll, kVtCompanion, 0x78) || !InImage(gamedll, kVtBuy, 0x78) || !InImage(gamedll, kTableFn, 16) ||
        !InImage(gamedll, kInvalid, 4) || !InImage(gamedll, kTypeOf, 8)) { Log("Random shop stock: game code too small for this version; left off"); return; }
    g_base = (BYTE*)gamedll;
    BYTE* tf = g_base + kTableFn;
    static const BYTE kTableStart[] = { 0x48, 0x83, 0xEC, 0x28, 0x65, 0x48, 0x8B, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00 };
    static const BYTE kBuyStart[] = { 0x4C, 0x8B, 0xDC, 0x57, 0x41, 0x54, 0x41, 0x55 };   // mov r11,rsp; push rdi; push r12; push r13
    if (memcmp(tf, kTableStart, sizeof(kTableStart)) != 0 || memcmp(g_base + kPickBuy, kBuyStart, sizeof(kBuyStart)) != 0) {
        Log("Random shop stock: the game code isn't what this version expects; left off");
        return;
    }
    g_table = (TableFn)tf;
    g_pickBuy = (PickTypeFn)(g_base + kPickBuy);
    g_pickOther = (PickTypeFn)(g_base + kPickOther);
    int n = PatchSlot(kVtBuy, kPickBuy) + PatchSlot(kVtRedeem, kPickOther) + PatchSlot(kVtCompanion, kPickOther);
    int lim = PatchLimit(kVtBuy) + PatchLimit(kVtRedeem) + PatchLimit(kVtCompanion);
    lim = (lim == 3 && PatchIsLimited(kVtBuy) + PatchIsLimited(kVtRedeem) + PatchIsLimited(kVtCompanion) == 3) ? 3 : 0;
    if (n && lim != 3) Log("Random shop stock: stock limits not fully patched; random weapons may be infinite");
    Log("Random shop stock: %s (%d of 3 shop kinds: shops, Quartermaster dockets, companion items)",
        n ? "on (RandomiserHook\\shops_anything.txt)" : "could not be installed; left off", n);
}

void ShopsAnyLevelChange(const char* to)
{
    if (g_shopSwaps) Log("Random shop stock: %ld slots swapped before %s", g_shopSwaps, to);
}
// ---------------------------------------------------------------- random quest rewards (0.14)
// RandomiserHook\rewards_anything.txt. Quest rewards are read from data/scripts/quests_rewards_main.scr at load
// (Quests::RewardManager::Load). Each Item("id", Color_*, level/amount, count) line is run through the dispatcher in
// slot 0 of the Quests::Reward vtable (gamedll+0x173FFA8 -> +0xE20D50): it stores the item name (ttl::string) at
// this+0x08, the tier (0 white .. 4 orange) at +0x18, level/amount at +0x20 and count at +0x1C.
// Slot 0 is replaced: after the game's own handler, an "Item" line gets a random item from the any-item pool and a
// random tier; cash ("Cash_Cash") stays cash with a random amount (half to double); quest items, keys and the flare
// blueprint a quest needs are left alone; XP is never touched. Rolled every launch (each reward pays out once).
struct TtlString { const char* text; unsigned length; unsigned capacity; };   // ttl::string_base<char>
static const ULONG_PTR kRewardVt = 0x173FFA8, kRewardCall = 0xE20D50;
using RewardCallFn = bool (*)(void* self, void* ctx);
using MallocFn = void* (*)(size_t);
using FreeFn = void (*)(void*);
static RewardCallFn g_rewardCall;
static MallocFn g_gameMalloc;
static FreeFn g_gameFree;
static volatile LONG g_rewardSwaps;

// 0.14.1: rewards use their own list of item NAMES (copied text), built from the item table when the reward list
// loads. 0.14.0 built the shared pool (types) that early instead; the table at that point is replaced later, so shops
// and loot then picked dead item types (log "-> ?", crash in engine+0x40B47F from the shop stock loop).
static char (*g_rewardNames)[64];
static int g_rewardNamesN;
static INIT_ONCE g_rewardOnce = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK BuildRewardNames(PINIT_ONCE, PVOID, PVOID*)
{
    __try {
        BYTE* table = g_table();
        if (!table) return TRUE;
        static char names[20000][64];
        int n = 0;
        ForEachItem(table, [&](int id, void* type) {
            if (n >= 20000) return;
            char nm[96];
            if (!ReadName(type, 0x18, nm, sizeof(nm)) || Excluded(nm) || KeepAsIs(nm) || strlen(nm) >= 64) return;
            using DescFn = int* (*)(void*);
            int* dd = ((DescFn)(*(void***)type)[0x1B0 / 8])(type);
            if (!dd || *dd != id || ((TypeOfFn)(g_base + kTypeOf))(dd) != type) return;   // main entries only
            strcpy_s(names[n++], nm);
        });
        g_rewardNames = names;
        g_rewardNamesN = n;
        Log("Rewards: %d item names to choose from", n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Rewards: exception while reading the item table (code 0x%08lX)", GetExceptionCode());
        g_rewardNamesN = 0;
    }
    return TRUE;
}

static bool OurRewardCall(void* self, void* ctx)
{
    bool r = g_rewardCall(self, ctx);
    __try {
        BYTE* call = *(BYTE**)ctx;
        const char* fn = call ? *(const char**)(call + 0x38) : nullptr;
        if (!fn || strcmp(fn, "Item") != 0) return r;
        InitOnceExecuteOnce(&g_rewardOnce, BuildRewardNames, nullptr, nullptr);
        BYTE* me = (BYTE*)self;
        TtlString* id = (TtlString*)(me + 0x08);
        char was[96];
        SafeStr(id->text, was, sizeof(was));
        if (!was[0] || KeepAsIs(was) || _stricmp(was, "Craftplan_ZaidFlare") == 0) return r;
        if (_stricmp(was, "Cash_Cash") == 0) {
            int amount = *(int*)(me + 0x20);
            int now = (int)((amount * (50 + (int)Roll(151))) / 100 / 50 * 50);   // 50%..200%, in steps of 50
            if (now < 50) now = 50;
            *(int*)(me + 0x20) = now;
            if (InterlockedIncrement(&g_rewardSwaps) <= 200) Log("Reward: cash %d -> %d", amount, now);
            return r;
        }
        if (g_rewardNamesN <= 0 || !g_gameMalloc || !g_gameFree) return r;
        const char* to = g_rewardNames[Roll((unsigned)g_rewardNamesN)];
        size_t len = strlen(to);
        char* text = (char*)g_gameMalloc(len + 1);
        if (!text) return r;
        memcpy(text, to, len + 1);
        char* old = (char*)id->text;
        id->text = text; id->length = (unsigned)len; id->capacity = (unsigned)len + 1;
        if (old) g_gameFree(old);
        int tierWas = *(int*)(me + 0x18);
        int tier = (int)Roll(5);
        *(int*)(me + 0x18) = tier;
        if (InterlockedIncrement(&g_rewardSwaps) <= 200) Log("Reward: %s (tier %d) -> %s (tier %d)", was, tierWas, to, tier);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Rewards: exception while changing a reward (code 0x%08lX)", GetExceptionCode());
    }
    return r;
}

void InstallRewardsAny()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\rewards_anything.txt", g_gameDir);
    if (GetFileAttributesW(sw) == INVALID_FILE_ATTRIBUTES) { Log("Random rewards: off"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!g_buildKnown || !gamedll) { Log("Random rewards: off (game build not recognised)"); return; }
    if (!InImage(gamedll, kRewardVt, 8) || !InImage(gamedll, kRewardCall, 16) || !InImage(gamedll, kTableFn, 16) ||
        !InImage(gamedll, kInvalid, 4) || !InImage(gamedll, kTypeOf, 8)) { Log("Random rewards: game code too small for this version; left off"); return; }
    g_base = (BYTE*)gamedll;
    static const BYTE kTableStart[] = { 0x48, 0x83, 0xEC, 0x28, 0x65, 0x48, 0x8B, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00 };
    static const BYTE kCallStart[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18 };
    void** slot = (void**)(g_base + kRewardVt);
    if (*slot != g_base + kRewardCall || memcmp(g_base + kRewardCall, kCallStart, sizeof(kCallStart)) != 0 ||
        memcmp(g_base + kTableFn, kTableStart, sizeof(kTableStart)) != 0) {
        Log("Random rewards: the game code isn't what this version expects; left off");
        return;
    }
    // the game's own heap functions (gamedll's malloc/free imports), so the game can free the new name later
    g_gameMalloc = *(MallocFn*)(g_base + 0x137A3D8);
    g_gameFree = *(FreeFn*)(g_base + 0x137A3D0);
    g_table = (TableFn)(g_base + kTableFn);
    g_rewardCall = (RewardCallFn)(g_base + kRewardCall);
    DWORD old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) { Log("Random rewards: could not patch; left off"); return; }
    *slot = (void*)&OurRewardCall;
    VirtualProtect(slot, 8, old, &old);
    Log("Random rewards: on (RandomiserHook\\rewards_anything.txt). Quest reward items and tiers are rolled at every launch; cash amounts vary; XP unchanged.");
}
// ---------------------------------------------------------------- 0.15: placed items (RandomiserHook\placed_anything.txt)
// Items lying in the world (weapons on the ground, valuables and crafting parts on shelves) are ItemSpawner objects
// (game/inventory/itemspawner.cpp) that name ONE fixed item, not a loot list, so the loot swap never sees them.
// (Plants are ItemSpawnerRandom: they name a loot list, which is why "Loot can be anything" already changes them.)
// 0.15.0 hooked +0x71063F (in +0x7104E0, next to the "No item in ItemSpawner" check), but that never ran in game:
// it isn't a virtual and is probably the editor's preview. The in-game build is ItemSpawner's (and
// ChallengeItemSpawner's) vtable slot 0x618, +0x70E3C0, which makes the item at two places:
//     +0x70E5EE  call BuildItem(&spawner[+0x380], type->vtbl[0x1B0](), 0, 0, ..., level?, tier?)   the named item
//     +0x70E74A  call BuildItem(&spawner[+0x380], type->vtbl[0x1B0](), 0, 0, ..., [+0x474], [+0x478])  second path
// Both calls go through a stub to OurPlacedBuild, which hands BuildItem a random item's description instead.
// Kept as they are: quest items, keys, story/unique items, collectables, and anything the pool leaves out
// (test, debug, AI-only...), except blueprints, which become random items like everything else.
static const ULONG_PTR kPlacedFn = 0x70E3C0;
static const ULONG_PTR kPlacedSites[] = { 0x70E5EE, 0x70E74A };
static volatile bool g_placedOn;
static volatile LONG g_placedSwaps, g_placedKept, g_placedLogged;

static bool KeepPlaced(const char* name)
{
    if (KeepAsIs(name)) return true;
    char low[96];
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof(low); ++i) low[i] = (char)((name[i] >= 'A' && name[i] <= 'Z') ? name[i] + 32 : name[i]);
    low[i] = 0;
    if (strstr(low, "collect")) return true;
    if (strstr(low, "craftplan") || strstr(low, "craft_plan") || strstr(low, "blueprint")) return false;
    return Excluded(name);
}

static void* OurPlacedBuild(void* item, int* desc, UINT64 a3, UINT64 a4, UINT64 a5, UINT64 a6, UINT64 a7, UINT64 a8)
{
    if (g_placedOn && desc) {
        InitOnceExecuteOnce(&g_once, BuildPool, nullptr, nullptr);
        if (g_poolN > 0) {
            __try {
                char from[96] = "?";
                void* srcType = ((TypeOfFn)(g_base + kTypeOf))(desc);
                bool named = srcType && ReadName(srcType, g_nameOff, from, sizeof(from));
                if (named && !KeepPlaced(from)) {
                    const ItemRef* pick = &g_pool[Roll((unsigned)g_poolN)];
                    using DescFn = int* (*)(void*);
                    int* d = ((DescFn)(*(void***)pick->type)[0x1B0 / 8])(pick->type);   // permanent, see OurBuild
                    if (d && *d == pick->id) {
                        InterlockedIncrement(&g_placedSwaps);
                        if (InterlockedIncrement(&g_placedLogged) <= 300) {
                            char to[96];
                            if (!ReadName(pick->type, g_nameOff, to, sizeof(to))) strcpy_s(to, "?");
                            Log("Placed item: %s -> %s", from, to);
                        }
                        return BuildMaybeWeapon(g_build, item, d, a3, a4, a5, a6, a7, a8);
                    }
                } else if (InterlockedIncrement(&g_placedKept) <= 60) {
                    Log("Placed item: %s kept", from);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                g_placedOn = false;
                Log("Placed items: exception while swapping (code 0x%08lX); switched off", GetExceptionCode());
            }
        }
    }
    return BuildMaybeWeapon(g_build, item, desc, a3, a4, a5, a6, a7, a8);
}

void InstallPlacedAny()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\placed_anything.txt", g_gameDir);
    bool placedOn = GetFileAttributesW(sw) != INVALID_FILE_ATTRIBUTES;
    bool weaponsOn = g_buildKnown && LoadWeaponConfig();   // placed weapons get random stats too
    if (!placedOn && !weaponsOn) { Log("Placed items: off"); return; }
    if (!g_buildKnown) { Log("Placed items: off (game build not recognised)"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) return;
    if (!InImage(gamedll, kPlacedFn, 0x400) || !InImage(gamedll, kBuildFn, 16) || !InImage(gamedll, kTableFn, 16) ||
        !InImage(gamedll, kInvalid, 4) || !InImage(gamedll, kTypeOf, 8)) { Log("Placed items: game code too small for this version; left off"); return; }
    g_base = (BYTE*)gamedll;
    BYTE* fn = g_base + kBuildFn;
    BYTE* tf = g_base + kTableFn;
    static const BYTE kTableStart[] = { 0x48, 0x83, 0xEC, 0x28, 0x65, 0x48, 0x8B, 0x04, 0x25, 0x58, 0x00, 0x00, 0x00 };
    static const BYTE kSpawnStart[] = { 0x48, 0x8B, 0xC4, 0x53, 0x56, 0x41, 0x56, 0x48, 0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00 };   // +0x70E3C0
    // BuildItem's own start isn't compared: the item trace may already have put its jump there.
    bool ok = memcmp(g_base + kPlacedFn, kSpawnStart, sizeof(kSpawnStart)) == 0 && memcmp(tf, kTableStart, sizeof(kTableStart)) == 0;
    for (ULONG_PTR s : kPlacedSites) { BYTE* site = g_base + s; ok = ok && site[0] == 0xE8 && site + 5 + *(INT32*)(site + 1) == fn; }
    if (!ok) { Log("Placed items: the game code isn't what this version expects; left off"); return; }
    if (!g_build) g_build = (BuildFn)fn;   // "any item" may have set it already
    g_table = (TableFn)tf;
    BYTE code[] = { 0xFF, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    *(void**)(code + 6) = (void*)&OurPlacedBuild;
    g_placedOn = placedOn;
    int patched = 0;
    for (ULONG_PTR s : kPlacedSites) {
        BYTE* site = g_base + s;
        BYTE* stub = AllocNearItems((ULONG_PTR)site);
        if (!stub) continue;
        memcpy(stub, code, sizeof(code));
        DWORD old;
        VirtualProtect(stub, 64, PAGE_EXECUTE_READ, &old);
        FlushInstructionCache(GetCurrentProcess(), stub, 64);
        INT64 rel = (INT64)(stub - (site + 5));
        if (rel != (INT32)rel || !VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old)) continue;
        *(INT32*)(site + 1) = (INT32)rel;
        VirtualProtect(site + 1, 4, old, &old);
        FlushInstructionCache(GetCurrentProcess(), site, 5);
        ++patched;
    }
    if (!patched) { g_placedOn = false; Log("Placed items: could not patch; left off"); return; }
    if (patched < 2) Log("Placed items: only %d of 2 spawner places patched", patched);    if (placedOn) Log("Placed items: on (RandomiserHook\\placed_anything.txt). Items lying around the world are rolled from the whole item table.");
    else Log("Placed items: off; the placed-item hook is on for random weapon stats only");
}

void PlacedAnyLevelChange(const char* to)
{
    if (g_placedSwaps || g_placedKept) Log("Placed items: %ld swapped, %ld kept before %s", g_placedSwaps, g_placedKept, to);
}

// ---------------------------------------------------------------- 0.23: live settings for the DK_ModSettings tab (dkms.cpp)
// Weapons: the elemental chance and stat range change at once (new weapons, and every stat read), as long as random
// weapons were on at launch (the item hooks are installed then). Vanilla stops the stat factors (StatFactor reads the
// range); the stat getters are swapped in the first time a range is picked. Saved to weapons_random.txt.
bool WeaponsActive() { return g_weaponsOn; }
int  WeaponsGetElemental() { return g_elementalPct; }
void WeaponsSetElemental(int pct) { g_elementalPct = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
int  WeaponsGetRange() { return g_statHi >= 10.0 ? 2 : g_statHi > 1.0 ? 1 : 0; }
void WeaponsSetRange(int r)
{
    if (r == 2) { g_statLo = 0.2; g_statHi = 10.0; g_wildLevels = true; }
    else if (r == 1) { g_statLo = 0.5; g_statHi = 3.0; g_wildLevels = false; }
    else { g_statLo = 1.0; g_statHi = 1.0; g_wildLevels = false; }
    if (r && g_weaponsOn) { HMODULE gd = GetModuleHandleW(L"gamedll_x64_rwdi.dll"); if (gd) InstallWeaponStats((BYTE*)gd); }
}
void WeaponsSave()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\weapons_random.txt", g_gameDir);
    if (!g_weaponsOn && GetFileAttributesW(sw) == INVALID_FILE_ATTRIBUTES) return;   // the option itself is off: leave it off
    FILE* f = nullptr;
    if (_wfopen_s(&f, sw, L"wb") != 0 || !f) return;
    static const char* kRange[] = { "vanilla", "loose", "wild" };
    fprintf(f, "elemental %d\r\nrange %s\r\n", g_elementalPct, kRange[WeaponsGetRange()]);
    fclose(f);
}
// Any item / placed items: switch live when their hook was installed at launch (it is whenever that option or random
// weapons were on); otherwise the switch file is saved and the change applies at the next launch.
static void SaveFlag(const wchar_t* name, bool on)
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\%s", g_gameDir, name);
    if (!on) { DeleteFileW(sw); return; }
    FILE* f = nullptr;
    if (_wfopen_s(&f, sw, L"wb") == 0 && f) { fputs("on", f); fclose(f); }
}
static bool FlagFile(const wchar_t* name)
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\%s", g_gameDir, name);
    return GetFileAttributesW(sw) != INVALID_FILE_ATTRIBUTES;
}
static bool g_anyWanted = false, g_placedWanted = false, g_flagsRead = false;
static void ReadFlagsOnce() { if (!g_flagsRead) { g_flagsRead = true; g_anyWanted = FlagFile(L"items_anything.txt"); g_placedWanted = FlagFile(L"placed_anything.txt"); } }
bool ItemsAnyHooked() { return g_lootSiteHooked; }
int  ItemsGetAny() { ReadFlagsOnce(); return g_anyWanted ? 1 : 0; }
void ItemsSetAny(int on) { ReadFlagsOnce(); g_anyWanted = on != 0; if (ItemsAnyHooked()) g_on = g_anyWanted; }
int  PlacedGet() { ReadFlagsOnce(); return g_placedWanted ? 1 : 0; }
void PlacedSet(int on) { ReadFlagsOnce(); g_placedWanted = on != 0; g_placedOn = g_placedWanted; }
void ItemsSave() { ReadFlagsOnce(); SaveFlag(L"items_anything.txt", g_anyWanted); SaveFlag(L"placed_anything.txt", g_placedWanted); }