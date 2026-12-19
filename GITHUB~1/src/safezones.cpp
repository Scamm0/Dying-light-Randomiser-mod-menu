// safezones.cpp (0.25.4 research): random lying zombies (RandomiserHook\safezone_zombies.txt).
// 0.25.4: every dead-body spawner's zombie is swapped, not only ones named "...safe...": in game (0.25.3) only one safe zone
// spawner had a name (Interior_02_SafeZone::safeplace_spawner_01); the others had none. The user chose "every lying zombie".
// (0.25.0 made safe zones fail at random; the user wanted safe zones to work as normal, only the zombies inside random.)
//
// How safe zone zombies spawn (gamedll 1.55.0): an unclaimed safe zone holds AIDeadBodySpawnBoxAuto spawners
// ("<zone>::safeplace_spawner_01", enabled by the safe zone quest, e.g. Gas_Station_Safezone): bodies lying on the
// floor that rise when the player comes near. The class's own spawn function (vtable slot 0x4F8, +0x1ADEA0) builds
// "<type>;<preset>" from its preset string (box+0x4B8, length box+0x4C0) and calls
// IGSObject::CreateObject(rtti, false, name) at +0x1AE0F2 (return address +0x1AE0F8), with the box in rsi.
// (0.25.1 watched the AI spawn system's ReplCreateObject instead; in game, the safe zone zombies never went through it.)
//
// The hook: an asm stub on gamedll's CreateObject import saves rsi and jumps to SzCreateObj. For calls from +0x1AE0F8
// it checks that rsi is an AIDeadBodySpawnBox* (RTTI), reads its name once with IGSObject::GetName on rsi+0x10 (0.25.2 used rsi: garbage), and if the name
// contains "safe" swaps the preset for a random one from the list (tools\make_crowds.ps1's Biter-body zombies: they
// all have the lying / getting-up animations). Every dead-body spawn is logged (first 200), safe zone or not.
#include "hook.h"
#include <intrin.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#pragma intrinsic(_ReturnAddress)

struct TtlString { const char* text; unsigned length; unsigned capacity; };
using CreateFn = void* (*)(void* self, const void* rtti, bool b, const TtlString* name);
using GetNameFn = TtlString* (*)(const void* self, TtlString* out);

static const ULONG_PTR kSite = 0x1AE0F8;     // return address of AIDeadBodySpawnBoxAuto's CreateObject

extern "C" volatile ULONG_PTR g_szBox = 0;   // rsi at the call, written by SzCreateObjStub
extern "C" void* SzCreateObjStub();          // sound_stubs.asm: saves rsi, jumps to SzCreateObj
extern "C" CreateFn g_szOrig = nullptr;

static GetNameFn g_getName;
static ULONG_PTR g_base, g_end;
struct SzPick { char name[64]; bool keepDiff; };
static SzPick g_pool[96];
static int g_poolN;
static volatile LONG g_swaps, g_lines;
static volatile LONG64 g_rng = 0x2545F4914F6CDD1DLL;

static unsigned Roll(unsigned n)
{
    LONG64 x, nx;
    do {
        x = g_rng;
        ULONG64 v = (ULONG64)x;
        v ^= v >> 12; v ^= v << 25; v ^= v >> 27;
        nx = (LONG64)v;
    } while (InterlockedCompareExchange64(&g_rng, nx, x) != x);
    return (unsigned)((((ULONG64)nx * 0x2545F4914F6CDD1DULL) >> 33) % n);
}

// RTTI class name of a C++ object in gamedll ("AIDeadBodySpawnBoxAuto@@"), or null.
static const char* ClassOf(ULONG_PTR p)
{
    __try {
        if (p < 0x10000 || p > 0x7FFFFFFFFFFF || (p & 7)) return nullptr;
        ULONG_PTR vt = *(ULONG_PTR*)p;
        if (vt < g_base || vt >= g_end) return nullptr;
        ULONG_PTR col = *(ULONG_PTR*)(vt - 8);
        if (col < g_base || col >= g_end || *(DWORD*)col != 1) return nullptr;
        ULONG_PTR td = g_base + *(DWORD*)(col + 12);
        if (td < g_base || td >= g_end) return nullptr;
        const char* nm = (const char*)(td + 0x10);
        if (nm[0] != '.' || nm[1] != '?' || nm[2] != 'A') return nullptr;
        return nm + 4;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

// Spawner names, read once per spawner (GetName allocates an engine string; it's kept).
struct BoxName { ULONG_PTR box; char name[128]; };
static BoxName g_boxes[256];
static unsigned g_boxNext;
static SRWLOCK g_boxLock = SRWLOCK_INIT;

static void BoxNameOf(ULONG_PTR box, char* out, size_t n)
{
    AcquireSRWLockShared(&g_boxLock);
    for (auto& b : g_boxes) if (b.box == box) { strncpy_s(out, n, b.name, _TRUNCATE); ReleaseSRWLockShared(&g_boxLock); return; }
    ReleaseSRWLockShared(&g_boxLock);
    char name[128] = "?";
    __try {
        TtlString s = {};
        g_getName((const void*)(box + 0x10), &s);   // the engine object is at +0x10 (the spawner calls IGSObject::GetLevel on rsi+0x10)
        if (s.text) SafeStr(s.text, name, sizeof(name));
    } __except (EXCEPTION_EXECUTE_HANDLER) { strcpy_s(name, "(unreadable)"); }
    AcquireSRWLockExclusive(&g_boxLock);
    BoxName& b = g_boxes[g_boxNext++ % 256];
    b.box = box;
    strncpy_s(b.name, name, _TRUNCATE);
    ReleaseSRWLockExclusive(&g_boxLock);
    strncpy_s(out, n, name, _TRUNCATE);
}

extern "C" void* SzCreateObj(void* self, const void* rtti, bool b, const TtlString* name)
{
    ULONG_PTR box = g_szBox;
    if ((ULONG_PTR)_ReturnAddress() != g_base + kSite || !name) return g_szOrig(self, rtti, b, name);
    char was[192];
    SafeStr(name->text, was, sizeof(was));
    const char* cls = ClassOf(box);
    if (!cls || !strstr(cls, "DeadBody")) {
        if (InterlockedIncrement(&g_lines) <= 200) Log("Lying zombies: spawn \"%s\" but no spawner found; left alone", was);
        return g_szOrig(self, rtti, b, name);
    }
    char boxName[128];
    BoxNameOf(box, boxName, sizeof(boxName));
    const char* semi = strchr(was, ';');
    if (!semi || !g_poolN) {   // 0.25.4: every lying zombie (most safe zone spawners have no name to match)
        if (InterlockedIncrement(&g_lines) <= 200) Log("Lying zombies: spawn \"%s\" from %s left alone", was, boxName);
        return g_szOrig(self, rtti, b, name);
    }
    // "<type>;<preset>[;tail]": keep the tail (difficulty level) for +diff zombies
    const char* orig = semi + 1;
    const char* tail = strchr(orig, ';');
    char origName[96];
    size_t n = 0;
    for (; orig[n] && orig[n] != ';' && n + 1 < sizeof(origName); ++n) origName[n] = orig[n];
    origName[n] = 0;
    const SzPick& p = g_pool[Roll((unsigned)g_poolN)];
    char now[256];
    int len = _snprintf_s(now, sizeof(now), _TRUNCATE, "%.*s%s%s", (int)(semi - was + 1), was, p.name, (p.keepDiff && tail) ? tail : "");
    if (len < 0) return g_szOrig(self, rtti, b, name);
    TtlString swapped = { now, (unsigned)len, (unsigned)len + 1 };
    LONG s = InterlockedIncrement(&g_swaps);
    if (InterlockedIncrement(&g_lines) <= 200) Log("Lying zombie #%ld (%s): %s -> %s", s, boxName, origName, p.name);
    return g_szOrig(self, rtti, b, &swapped);
}

static char* Trim(char* s)
{
    while (*s == ' ' || *s == '\t') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

void InstallSafeZones()
{
    char u8[MAX_PATH * 3], file[MAX_PATH * 3];
    U8(g_gameDir, u8, sizeof(u8));
    _snprintf_s(file, sizeof(file), _TRUNCATE, "%sRandomiserHook\\safezone_zombies.txt", u8);
    FILE* f = nullptr;
    if (fopen_s(&f, file, "rb") != 0 || !f) { Log("Lying zombies: normal"); return; }
    char line[256];
    while (fgets(line, sizeof(line), f) && g_poolN < 96) {
        char* s = Trim(line);
        if (_strnicmp(s, "man ", 4) == 0) s = Trim(s + 4);
        else if (_strnicmp(s, "woman ", 6) == 0) s = Trim(s + 6);
        else continue;                                        // comments, not_on, keep
        if (strstr(s, " special")) continue;                  // specials may have no getting-up animation
        char* sp = strchr(s, ' ');
        bool diff = sp && strstr(sp, "+diff");
        if (sp) *sp = 0;
        if (!*s || strchr(s, ';')) continue;
        strncpy_s(g_pool[g_poolN].name, s, _TRUNCATE);
        g_pool[g_poolN++].keepDiff = diff;
    }
    fclose(f);
    if (!g_poolN) { Log("Lying zombies: the list has no zombies; left off"); return; }
    if (!g_buildKnown) { Log("Lying zombies: off (game build not recognised)"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    HMODULE engine = GetModuleHandleW(L"engine_x64_rwdi.dll");
    if (!gamedll || !engine) { Log("Lying zombies: off (game code not loaded)"); return; }
    g_base = (ULONG_PTR)gamedll;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    g_end = g_base + nt->OptionalHeader.SizeOfImage;
    g_getName = (GetNameFn)GetProcAddress(engine, "?GetName@IGSObject@@QEBA?AV?$string_base@D@ttl@@XZ");
    if (!g_getName) { Log("Lying zombies: IGSObject::GetName not found; left off"); return; }
    if (g_end < g_base + kSite + 8 || memcmp((void*)(g_base + kSite - 6), "\xFF\x15", 2) != 0) { Log("Lying zombies: the game code isn't what this version expects; left off"); return; }
    g_szOrig = (CreateFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll",
        "?CreateObject@IGSObject@@QEAAPEAV1@AEBVCRTTI@@_NPEBV?$string_base@D@ttl@@@Z", (void*)&SzCreateObjStub);
    if (!g_szOrig) { Log("Lying zombies: could not watch CreateObject; left off"); return; }
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    g_rng = (LONG64)((ULONG64)q.QuadPart * 0x9E3779B97F4A7C15ULL) ^ (LONG64)GetTickCount64() | 1;
    Log("Lying zombies: on. Zombies that lie on the floor and get up (safe zones, Goon areas, airdrop arenas...) roll from %d zombie types, fresh for every spawn", g_poolN);
}

void SafeZonesLevelChange(const char* to)
{
    if (g_swaps) Log("Lying zombies: %ld changed before %s", g_swaps, to);
}
