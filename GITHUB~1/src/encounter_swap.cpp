// 0.12: random encounters (RandomiserHook\encounters.txt).
//
// Every enemy an encounter spawns is rolled fresh, each time (the 2.0 mod's -EncounterEnemies picks one
// replacement per bandit type for the whole install).
//
// How encounters spawn (gamedll 1.55.0, spawn trace 24 Nov): the encounter spawner creates its characters with
// IGSObject::ReplCreateObject(rtti, a, b, c, "Character;<preset>") from +0x11EF8E (< +0x11EDDE < +0x11A7FC < ...).
// Encounter ENEMIES come through the helper at +0xC8F4A (bandits: < +0x15B19D; zombies at encounter spots:
// < +0x151C3D / +0x14CE56). The survivors and escorts take other paths (+0x151B75, +0x14CD93) and are never changed.
// Ambient spawns use +0x317D21 and are not touched either.
//
// Enemies are swapped for ones with human-shaped bodies, because encounters play grab / window-bar / wardrobe
// animations (2.0: other bodies T-posed). Bandits roll among bandits and humanoid specials; encounter zombies also
// among the zombie types the game itself puts at encounter spots (Demolisher, Toad...).
// encounters.txt may list presets (one per line, "bandit <preset>" / "zombie <preset>" / plain = both) to replace
// the built-in lists; empty = built-in.

#define _CRT_RAND_S
#include "hook.h"
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma intrinsic(_ReturnAddress)

struct TtlString { const char* text; unsigned length; unsigned capacity; };
using ReplCreateFn = void* (*)(void*, const void*, unsigned, unsigned, bool, const TtlString*);

static const ULONG_PTR kSite = 0x11EF8E;     // return address of the encounter spawner's ReplCreateObject
static const ULONG_PTR kEnemyHelper = 0xC8F4A;

static ReplCreateFn g_orig;
static ULONG_PTR g_base;
static char g_bandits[64][64], g_zombies[64][64];
static int g_banditN, g_zombieN;
static volatile LONG g_swaps, g_lines;

static const char* kBanditPool[] = {
    "enc_slums_maskedbandit_lvl02", "enc_slums_maskedbanditrifle_lvl02", "enc_slums_maskedbandit_leader_lvl02",
    "enc_oldtown_bandit_lvl02", "enc_oldtown_bandit_leader_lvl02", "enc_gaas_oldtown_new_enemy_00",
    "enc_gaas_oldtown_new_enemy_02", "OT_AirDrops_RaisBanditsRifle_Vest",
    "Goon_Slums", "Goon_Hazmat", "Goon_Poison", "Goon_OldTown", "Goon_OldTown_Gaas", "GasTank", "GasTankGray",
    "RunningBomber", "ViralBurn_Man", "ViralPoison_Man", "ViralBlister_Man" };
static const char* kZombieExtra[] = {
    "Demolisher", "Demolisher_Arena", "Toad_Stationary", "Toad_Slums", "Bomber", "Viral_Man", "Viral_Woman",
    "BiterPoison_Man", "BiterWeapon_Woman" };

static thread_local unsigned long long t_rng;
static unsigned Roll(unsigned n)
{
    if (!t_rng) { unsigned a = 0, b = 0; rand_s(&a); rand_s(&b); t_rng = ((unsigned long long)a << 32 | b) | 1; }
    unsigned long long x = t_rng;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    t_rng = x;
    return (unsigned)(((x * 0x2545F4914F6CDD1Dull) >> 33) % n);
}

static bool IsBandit(const char* p)
{
    char low[96];
    size_t i = 0;
    for (; p[i] && i + 1 < sizeof(low); ++i) low[i] = (char)((p[i] >= 'A' && p[i] <= 'Z') ? p[i] + 32 : p[i]);
    low[i] = 0;
    return strstr(low, "bandit") || strstr(low, "enc_gaas") || strstr(low, "rais") || strstr(low, "airdrop") ||
           strstr(low, "soldier") || strstr(low, "rifle");
}

static bool FromEncounterEnemyPath()
{
    void* fr[12];
    USHORT k = RtlCaptureStackBackTrace(0, 12, fr, nullptr);
    USHORT i = 0;
    while (i < k && (ULONG_PTR)fr[i] != g_base + kSite) ++i;
    for (USHORT j = i + 1; j < k && j <= i + 4; ++j)
        if ((ULONG_PTR)fr[j] == g_base + kEnemyHelper) return true;
    return false;
}

static void* WEncounterCreate(void* self, const void* rtti, unsigned a, unsigned b, bool c, const TtlString* name)
{
    if ((ULONG_PTR)_ReturnAddress() != g_base + kSite || !name) return g_orig(self, rtti, a, b, c, name);
    char was[160];
    SafeStr(name->text, was, sizeof(was));
    if (strncmp(was, "Character;", 10) != 0 || !FromEncounterEnemyPath()) return g_orig(self, rtti, a, b, c, name);

    const char* orig = was + 10;
    char origName[96];
    size_t n = 0;
    for (; orig[n] && orig[n] != ';' && n + 1 < sizeof(origName); ++n) origName[n] = orig[n];
    origName[n] = 0;
    bool bandit = IsBandit(origName);
    const char* pick = bandit ? (g_banditN ? g_bandits[Roll((unsigned)g_banditN)] : nullptr)
                              : (g_zombieN ? g_zombies[Roll((unsigned)g_zombieN)] : nullptr);
    if (!pick) return g_orig(self, rtti, a, b, c, name);

    char now[160];
    int len = _snprintf_s(now, sizeof(now), _TRUNCATE, "Character;%s", pick);
    TtlString swapped = { now, (unsigned)len, (unsigned)len + 1 };
    LONG s = InterlockedIncrement(&g_swaps);
    if (InterlockedIncrement(&g_lines) <= 300) Log("Encounter #%ld: %s %s -> %s", s, bandit ? "bandit" : "zombie", origName, pick);
    return g_orig(self, rtti, a, b, c, &swapped);
}

static char* Trim(char* s)
{
    while (*s == ' ' || *s == '\t') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

void InstallEncounterSwap()
{
    char u8[MAX_PATH * 3], file[MAX_PATH * 3];
    _snprintf_s(file, sizeof(file), _TRUNCATE, "%sRandomiserHook\\encounters.txt", U8(g_gameDir, u8, sizeof(u8)));
    FILE* f = nullptr;
    if (fopen_s(&f, file, "rb") != 0 || !f) { Log("Random encounters: off"); return; }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* s = Trim(line);
        if (!*s || *s == '#') continue;
        if (_stricmp(s, "on") == 0) continue;   // the menu writes "on" into switch files (0.12.1 read it as a preset: every enemy became a default survivor)
        bool toB = true, toZ = true;
        if (_strnicmp(s, "bandit ", 7) == 0) { toZ = false; s = Trim(s + 7); }
        else if (_strnicmp(s, "zombie ", 7) == 0) { toB = false; s = Trim(s + 7); }
        if (strchr(s, ' ') || strchr(s, ';')) { Log("Random encounters: \"%s\" is not a preset name, ignored", s); continue; }
        if (toB && g_banditN < 64) strncpy_s(g_bandits[g_banditN++], s, _TRUNCATE);
        if (toZ && g_zombieN < 64) strncpy_s(g_zombies[g_zombieN++], s, _TRUNCATE);
    }
    fclose(f);
    if (!g_banditN && !g_zombieN) {   // built-in lists
        for (const char* p : kBanditPool) { strncpy_s(g_bandits[g_banditN++], p, _TRUNCATE); strncpy_s(g_zombies[g_zombieN++], p, _TRUNCATE); }
        for (const char* p : kZombieExtra) strncpy_s(g_zombies[g_zombieN++], p, _TRUNCATE);
    }
    if (!g_buildKnown) { Log("Random encounters: off (game build not recognised)"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) return;
    g_base = (ULONG_PTR)gamedll;
    g_orig = (ReplCreateFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll",
        "?ReplCreateObject@IGSObject@@QEAAPEAV1@AEBVCRTTI@@II_NPEBV?$string_base@D@ttl@@@Z", (void*)WEncounterCreate);
    if (!g_orig) { Log("Random encounters: could not watch ReplCreateObject; left off"); return; }
    Log("Random encounters: on. Encounter bandits roll from %d enemies, encounter zombies from %d, fresh for every spawn; survivors untouched",
        g_banditN, g_zombieN);
}

void EncounterSwapLevelChange(const char* to)
{
    if (g_swaps) Log("Random encounters: %ld encounter enemies changed before %s", g_swaps, to);
}
