// 0.5: varied crowds.
//
// The game's street crowds have two slots (data/scripts/common_crowd.scr): Biter_Man and Biter_Woman.
// Distant crowd zombies are cheap stand-ins; when one comes close, gamedll turns it into a real AI:
// it creates a HumanAI object (gamedll+0x20C720) and gives it its preset text (gamedll+0x20C75D):
//     SetAndProcessPresets("Character;Biter_Man;DiffLevel;Biter_m_lv4")
// The 2.0 script mod can only put one enemy type in each of the 2 slots (8 slots crashed on load).
// Here we leave the slots alone and change the preset text of each crowd zombie as it becomes real,
// so every one can be different. A special gets its own base stats ("Character;Goon_Slums"), the way
// the 2.0 mod sets up specials in crowd slots (it comments out DiffLevelTab for them).
//
// RandomiserHook\crowds.txt (the feature is off without it):
//     # one preset per line, picked at random for every crowd zombie; repeat a line to weight it
//     keep                 (leave this one a normal Biter)
//     Goon_Slums
//     Demolisher
//     not_on prison, slums_btz_tutorial     (optional: maps where crowds stay vanilla)
//     man Biter_Policeman +diff             (0.10: only for male crowd zombies; "woman ..." only for female ones;
//                                            "+diff" keeps the zombie's own difficulty level, e.g. ;DiffLevel;Biter_m_lv4)
// tools\make_crowds.ps1 writes a list of zombies with exactly the stand-in's body (the menu's "Varied crowds").
//     man Demolisher special 1.5            (0.11 experiment: a special infected with its own body. After the crowd
//                                            set-up's step at +0x20C7B0 (+0x1103880, called with 1.0 on the AI's
//                                            control object) the hook puts back the special's own scale, so it isn't
//                                            shrunk to Biter size; the before/after scales are logged.)
// Use presets the 2.0 mod lists as crowd-safe (CrowdSpecials in build.ps1): their models are in
// Harran's archives and their AI data loads there.
//
// Only on the recognised game build (the call-site offset is build-specific). Night walkers and
// every other spawn path are not touched.

#include "hook.h"
#include <intrin.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#pragma intrinsic(_ReturnAddress)

struct TtlString { const char* text; unsigned length; unsigned capacity; };   // ttl::string_base<char>, 16 bytes

static const ULONG_PTR kCrowdSiteOffset = 0x20C75D;   // gamedll 1.55.0: return address of the crowd zombie's SetAndProcessPresets

using StrFn = void (*)(void*, const TtlString*);
static StrFn     g_orig;
static ULONG_PTR g_crowdSite;

struct Pick { char name[96]; bool keepDiff; bool special; float scale; };
static Pick  g_men[160], g_women[160];   // presets to pick from per slot (name "" = keep)
static int   g_menCount, g_womenCount;
static char  g_notOn[512];       // ",map,map,"
static volatile LONG g_swaps, g_kept, g_skippedMap, g_lines;
static ULONGLONG g_rng;

static unsigned Roll(unsigned n)   // xorshift64*, thread-safe enough for picking presets
{
    ULONGLONG x, nx;
    do {
        x = g_rng;
        nx = x ^ (x >> 12); nx ^= nx << 25; nx ^= nx >> 27;
    } while ((ULONGLONG)InterlockedCompareExchange64((volatile LONG64*)&g_rng, (LONG64)nx, (LONG64)x) != x);
    return (unsigned)(((nx * 0x2545F4914F6CDD1DULL) >> 33) % n);
}

static char* Trim(char* s)
{
    while (*s == ' ' || *s == '\t') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static bool MapExcluded()
{
    if (!g_notOn[0]) return false;
    char level[128], key[160];
    CurrentLevel(level, sizeof(level));
    _snprintf_s(key, sizeof(key), _TRUNCATE, ",%s,", level);
    for (char* c = key; *c; ++c) if (*c >= 'A' && *c <= 'Z') *c += 32;
    return strstr(g_notOn, key) != nullptr;
}

// ---------------------------------------------------------------- 0.11: specials keep their own scale
struct Vec3 { float x, y, z; };
using StepFn = void (*)(void* ctrl, float f);              // +0x1103880, called at +0x20C7B0 with 1.0
using GetScaleFn = Vec3* (*)(const void* ctrl, Vec3* out); // IControlObject::GetLocalScale
using SetScaleFn = void (*)(void* ctrl, const Vec3* s);    // IControlObject::SetLocalScale
static thread_local BYTE* t_specialCtrl;
static thread_local float t_specialScale;
// 0.16: a Biter-body zombie that the game makes a different size on purpose (the Goomba, BiterMushroom_Man, at 0.5)
// is listed with its size ("man BiterMushroom_Man +diff 0.50"). Its size is always put back after the crowd step.
// Specials keep the 0.11 rule (keep the size already there unless it is exactly 1).
static thread_local bool t_forceScale;
static StepFn g_step;
// 0.11.1: the crowd also gives the new AI the stand-in's skin seed (+0x20C773) and mesh colour (+0x20C814); for a
// special these mixed the stand-in's clothes into its own textures (user). Skipped for specials.
static thread_local BYTE* t_specialAI;
using SkinSeedFn = void (*)(void* obj, int seed);
using MeshColorFn = void (*)(void* obj, unsigned index, const void* color);
static SkinSeedFn g_skinSeed;
static MeshColorFn g_meshColor;
static ULONG_PTR g_gameBase;
static volatile LONG g_skipLogged;

static void HSkinSeed(void* obj, int seed)
{
    if (obj && obj == t_specialAI && (ULONG_PTR)_ReturnAddress() == g_gameBase + 0x20C779) {
        if (InterlockedIncrement(&g_skipLogged) <= 10) Log("Crowd special: stand-in skin seed not applied");
        return;
    }
    g_skinSeed(obj, seed);
}

static void HMeshColor(void* obj, unsigned index, const void* color)
{
    if (obj && obj == t_specialAI && (ULONG_PTR)_ReturnAddress() == g_gameBase + 0x20C81A) {
        t_specialAI = nullptr;
        return;
    }
    g_meshColor(obj, index, color);
}
static GetScaleFn g_getScale;
static SetScaleFn g_setScale;
static volatile LONG g_scaleLogged;

// ---------------------------------------------------------------- 0.13 research: what crowd specials look like
// For the first 24 crowd specials and the first 6 plain crowd zombies: mesh, skin and scale right after the crowd
// set-up, and again 3, 10 and 30 seconds later (IModelObject::GetMeshName / GetSkinName, IControlObject::
// GetLocalScale on AI+0x18). Shows whether the special's own model is ever in place, and whether the crowd changes
// it afterwards. Read under __try: the AI may have despawned by then.
using GetStrFn = TtlString* (*)(const void* obj, TtlString* out);
static GetStrFn g_getMesh, g_getSkin;
struct Watch { BYTE* ai; char preset[64]; ULONGLONG t0; int stage; bool special; };
static Watch g_watch[30];
static volatile LONG g_watchN, g_plainN;
static SRWLOCK g_watchLock = SRWLOCK_INIT;

static void Snapshot(const Watch& w, const char* when)
{
    char mesh[96] = "?", skin[96] = "?";
    float scale = -1;
    __try {
        TtlString s = {};
        if (g_getMesh && g_getMesh(w.ai, &s) && s.text) SafeStr(s.text, mesh, sizeof(mesh));
        TtlString k = {};
        if (g_getSkin && g_getSkin(w.ai, &k) && k.text) SafeStr(k.text, skin, sizeof(skin));
        Vec3 v = {};
        if (g_getScale) { g_getScale(w.ai + 0x18, &v); scale = v.x; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(mesh, "(gone)");
    }
    Log("Crowd watch %s %-22s %-6s mesh=%s skin=%s scale=%.2f", w.special ? "SPECIAL" : "plain  ", w.preset, when, mesh, skin, scale);
}

static DWORD WINAPI WatchThread(void*)
{
    static const ULONGLONG kAt[] = { 3000, 10000, 30000 };
    static const char* kName[] = { "+3s", "+10s", "+30s" };
    for (;;) {
        Sleep(500);
        AcquireSRWLockExclusive(&g_watchLock);
        ULONGLONG now = GetTickCount64();
        for (LONG i = 0; i < g_watchN && i < 30; ++i) {
            Watch& w = g_watch[i];
            while (w.stage < 3 && now - w.t0 >= kAt[w.stage]) { Snapshot(w, kName[w.stage]); ++w.stage; }
        }
        ReleaseSRWLockExclusive(&g_watchLock);
    }
}

static thread_local Watch* t_pendingWatch;   // set at the preset call, snapshotted after the crowd set-up step

// 0.13.1: every IControlObject::SetLocalScale gamedll makes on a crowd special's control object is logged with its
// value and caller (first 150), to see whether the special's own scale is ever applied and what overrides it.
static void* volatile g_specialCtrls[128];
static volatile LONG g_setScaleLogged;
static SetScaleFn g_origSetScale;
static void NoteSpecialCtrl(void* ctrl)
{
    for (int i = 0; i < 128; ++i) {
        void* cur = g_specialCtrls[i];
        if (cur == ctrl) return;
        if (!cur && InterlockedCompareExchangePointer(&g_specialCtrls[i], ctrl, nullptr) == nullptr) return;
    }
    g_specialCtrls[GetTickCount() % 128] = ctrl;   // full: overwrite one
}
static void HSetLocalScale(void* ctrl, const Vec3* s)
{
    bool watched = false;
    for (int i = 0; i < 128 && !watched; ++i) watched = g_specialCtrls[i] == ctrl;
    if (watched && s && InterlockedIncrement(&g_setScaleLogged) <= 150) {
        char w1[96], w2[96];
        void* fr[6];
        USHORT k = RtlCaptureStackBackTrace(1, 6, fr, nullptr);
        Log("Crowd special: SetLocalScale(%.2f) on special %p from %s < %s", s->x, ctrl, Where(_ReturnAddress(), w1, sizeof(w1)),
            k > 1 ? Where(fr[1], w2, sizeof(w2)) : "?");
    }
    g_origSetScale(ctrl, s);
}

static void CrowdStep(void* ctrl, float f)
{
    Watch* w = (t_pendingWatch && t_pendingWatch->ai + 0x18 == (BYTE*)ctrl) ? t_pendingWatch : nullptr;
    if (w) t_pendingWatch = nullptr;
    bool special = ctrl && ctrl == t_specialCtrl;
    if (!special) { g_step(ctrl, f); if (w) Snapshot(*w, "set-up"); return; }
    NoteSpecialCtrl(ctrl);
    t_specialCtrl = nullptr;
    Vec3 before = {}, after = {};
    __try { g_getScale(ctrl, &before); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_step(ctrl, f);
    __try {
        g_getScale(ctrl, &after);
        float target = t_forceScale ? t_specialScale : (before.x > 0.05f && (before.x < 0.99f || before.x > 1.01f)) ? before.x : t_specialScale;
        t_forceScale = false;
        bool reset = target > 0.05f && (after.x < target - 0.01f || after.x > target + 0.01f);
        if (reset) { Vec3 s = { target, target, target }; g_setScale(ctrl, &s); }
        if (InterlockedIncrement(&g_scaleLogged) <= 60)
            Log("Crowd %s: scale before the crowd step %.2f, after %.2f, %s %.2f", t_specialAI ? "special" : "own-size zombie", before.x, after.x,
                reset ? "set to" : "left at", reset ? target : after.x);
        if (w) Snapshot(*w, "set-up");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Crowd special: exception while setting the scale (code 0x%08lX)", GetExceptionCode());
    }
}

static void WCrowdPresets(void* self, const TtlString* text)
{
    if ((ULONG_PTR)_ReturnAddress() != g_crowdSite || !text) { g_orig(self, text); return; }

    // Only the two crowd slots: "Character;Biter_Man;..." / "Character;Biter_Woman;..."
    char was[256];
    SafeStr(text->text, was, sizeof(was));
    bool male = strncmp(was, "Character;Biter_Man;", 20) == 0;
    bool female = strncmp(was, "Character;Biter_Woman;", 22) == 0;
    if (!male && !female) { g_orig(self, text); return; }
    if (MapExcluded()) { InterlockedIncrement(&g_skippedMap); g_orig(self, text); return; }

    const Pick* list = male ? g_men : g_women;
    int count = male ? g_menCount : g_womenCount;
    if (count <= 0) { InterlockedIncrement(&g_kept); g_orig(self, text); return; }
    const Pick& pick = list[Roll((unsigned)count)];
    if (!pick.name[0]) {
        InterlockedIncrement(&g_kept);
        g_orig(self, text);
        return;
    }

    char now[200];
    const char* rest = was + (male ? 19 : 21);   // ";DiffLevel;Biter_m_lv4" (the original's difficulty level)
    int len = pick.keepDiff ? _snprintf_s(now, sizeof(now), _TRUNCATE, "Character;%s%s", pick.name, rest)
                            : _snprintf_s(now, sizeof(now), _TRUNCATE, "Character;%s", pick.name);
    TtlString swapped = { now, (unsigned)len, (unsigned)len + 1 };   // ours, on our stack; the game only reads it
    // 0.18: specials get their own size forced too. The 0.11 rule (keep the size already there unless it is exactly 1)
    // never applied it: crowd stand-ins are 1.05-1.15, so Demolishers and Goons stayed Biter-sized (user, 0.13 notes).
    if (pick.special) { t_specialCtrl = (BYTE*)self - 0x10; t_specialScale = pick.scale; t_specialAI = (BYTE*)self - 0x28; t_forceScale = pick.scale > 0.05f; }   // self = AI+0x28
    else if (pick.scale > 0.05f) { t_specialCtrl = (BYTE*)self - 0x10; t_specialScale = pick.scale; t_specialAI = nullptr; t_forceScale = true; }
    if (g_getMesh && (pick.special ? g_watchN < 24 : g_plainN < 6)) {
        AcquireSRWLockExclusive(&g_watchLock);
        if (g_watchN < 30) {
            Watch& w = g_watch[g_watchN];
            w.ai = (BYTE*)self - 0x28; strncpy_s(w.preset, pick.name, _TRUNCATE); w.t0 = GetTickCount64(); w.stage = 0; w.special = pick.special;
            t_pendingWatch = &w;
            ++g_watchN;
            if (!pick.special) ++g_plainN;
        }
        ReleaseSRWLockExclusive(&g_watchLock);
    }
    LONG n = InterlockedIncrement(&g_swaps);
    LONG line = InterlockedIncrement(&g_lines);
    if (line <= 300) {
        char stack[512] = "";
        if (line <= 15) {   // first few: the calling code, to confirm this really is the crowd
            void* frames[6];
            USHORT c = RtlCaptureStackBackTrace(1, 6, frames, nullptr);
            size_t used = 0;
            for (USHORT i = 0; i < c && used < sizeof(stack) - 64; ++i) {
                char at[96];
                Where(frames[i], at, sizeof(at));
                used += _snprintf_s(stack + used, sizeof(stack) - used, _TRUNCATE, " < %s", at);
            }
        }
        Log("Crowd #%ld: \"%s\" -> \"%s\"%s", n, was, now, stack);
    }
    g_orig(self, &swapped);
}

void CrowdSwapLevelChange(const char* to)
{
    if (!g_orig) return;
    Log("Crowd so far: %ld changed, %ld kept as Biters, %ld left alone on excluded maps. Now loading %s%s",
        g_swaps, g_kept, g_skippedMap, to, MapExcluded() ? " (crowds vanilla here)" : "");
}

static void InstallSpecialScale(HMODULE gamedll)
{
    static const ULONG_PTR kSite = 0x20C7B0, kStep = 0x1103880;
    BYTE* base = (BYTE*)gamedll;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < kStep + 16) { Log("Crowd special: game code too small; scale fix off"); return; }
    BYTE* site = base + kSite;
    static const BYTE kBefore[] = { 0x48, 0x8D, 0x4F, 0x18 };   // lea rcx,[rdi+18h] just before the call
    if (memcmp(site - 4, kBefore, 4) != 0 || site[0] != 0xE8 || site + 5 + *(INT32*)(site + 1) != base + kStep) {
        Log("Crowd special: crowd step not as expected; scale fix off");
        return;
    }
    HMODULE engine = GetModuleHandleW(L"engine_x64_rwdi.dll");
    g_getScale = engine ? (GetScaleFn)GetProcAddress(engine, "?GetLocalScale@IControlObject@@QEBA?AVvec3@@XZ") : nullptr;
    g_setScale = engine ? (SetScaleFn)GetProcAddress(engine, "?SetLocalScale@IControlObject@@QEAAXAEBVvec3@@@Z") : nullptr;
    if (!g_getScale || !g_setScale) { Log("Crowd special: engine scale functions not found; scale fix off"); return; }
    g_step = (StepFn)(base + kStep);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    BYTE* stub = nullptr;
    for (ULONG_PTR off = si.dwAllocationGranularity; off < 0x7FF00000 && !stub; off += si.dwAllocationGranularity)
        for (int dir = 0; dir < 2 && !stub; ++dir) {
            ULONG_PTR a = dir ? (ULONG_PTR)site + off : (ULONG_PTR)site - off;
            stub = (BYTE*)VirtualAlloc((void*)(a & ~(ULONG_PTR)(si.dwAllocationGranularity - 1)), 64, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        }
    if (!stub) { Log("Crowd special: no memory near the game code; scale fix off"); return; }
    BYTE code[] = { 0xFF, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    *(void**)(code + 6) = (void*)&CrowdStep;
    memcpy(stub, code, sizeof(code));
    DWORD old;
    VirtualProtect(stub, 64, PAGE_EXECUTE_READ, &old);
    INT64 rel = (INT64)(stub - (site + 5));
    if (rel != (INT32)rel || !VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old)) { Log("Crowd special: could not patch; scale fix off"); return; }
    *(INT32*)(site + 1) = (INT32)rel;
    VirtualProtect(site + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    Log("Crowd sizes: on (specials and own-size zombies like the Goomba keep their own size after the crowd set-up)");
    g_getMesh = (GetStrFn)GetProcAddress(engine, "?GetMeshName@IModelObject@@QEBA?AV?$string_base@D@ttl@@XZ");
    g_getSkin = (GetStrFn)GetProcAddress(engine, "?GetSkinName@IModelObject@@QEBA?AV?$string_base@D@ttl@@XZ");
    if (g_getMesh) {
        HANDLE th = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
        Log("Crowd watch: on (mesh, skin and scale of the first 24 crowd specials and 6 plain crowd zombies)");
        g_origSetScale = (SetScaleFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetLocalScale@IControlObject@@QEAAXAEBVvec3@@@Z", (void*)HSetLocalScale);
        Log("Crowd watch: SetLocalScale calls on specials %s", g_origSetScale ? "logged" : "not available");
    }
}

// 0.11.2: wake-up guard. When the crowd re-activates a member's AI (+0x20C8C0 -> [ai]->vtbl[0xAB0] -> ... +0x5F9B55),
// it calls [ [ai+0xD58] ]->vtbl[0xF98] with no null check. Biter-type AIs always have that component; a special in a
// crowd slot can lack it (0.5.1 and 0.11.1: crash at gamedll+0x5F9B55, null read, from +0x20C91A). The `je` at
// +0x5F9B4A that sends a null component to the crash (74 06 -> +0x5F9B52: mov rcx,r15) now skips the call (74 12 ->
// +0x5F9B5E, the next statement). Only installed when crowds.txt has specials; vanilla AIs never take that branch.
static void InstallWakeGuard(HMODULE gamedll)
{
    BYTE* base = (BYTE*)gamedll;
    BYTE* p = base + 0x5F9B47;
    static const BYTE kExpect[] = { 0x48, 0x85, 0xC9, 0x74, 0x06, 0x0F, 0x2E, 0x71, 0x4C, 0x74, 0x03, 0x49, 0x8B, 0xCF,
                                    0x48, 0x8B, 0x01, 0xFF, 0x90, 0x98, 0x0F, 0x00, 0x00 };
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < 0x5F9B47 + sizeof(kExpect) || memcmp(p, kExpect, sizeof(kExpect)) != 0) {
        Log("Crowd special: wake-up guard not as expected; left off");
        return;
    }
    DWORD old;
    if (!VirtualProtect(p + 4, 1, PAGE_EXECUTE_READWRITE, &old)) { Log("Crowd special: could not patch the wake-up guard"); return; }
    p[4] = 0x12;
    VirtualProtect(p + 4, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof(kExpect));
    Log("Crowd special: wake-up guard on (a special missing the Biter component no longer crashes the crowd)");
}

void InstallCrowdSwap()
{
    char u8[MAX_PATH * 3], file[MAX_PATH * 3];
    _snprintf_s(file, sizeof(file), _TRUNCATE, "%sRandomiserHook\\crowds.txt", U8(g_gameDir, u8, sizeof(u8)));
    FILE* f = nullptr;
    if (fopen_s(&f, file, "rb") != 0 || !f) return;   // feature off
    char line[512];
    size_t nn = 0;
    g_notOn[nn++] = ',';
    while (fgets(line, sizeof(line), f)) {
        char* s = Trim(line);
        if (!*s || *s == '#') continue;
        if (_strnicmp(s, "not_on ", 7) == 0) {
            for (char* p = s + 7; *p && nn < sizeof(g_notOn) - 2; ++p) {
                if (*p == ' ' || *p == '\t') continue;
                g_notOn[nn++] = (char)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p);
            }
            if (g_notOn[nn - 1] != ',') g_notOn[nn++] = ',';
            continue;
        }
        // [man|woman] <preset|keep> [+diff]
        bool toMen = true, toWomen = true;
        if (_strnicmp(s, "man ", 4) == 0) { toWomen = false; s = Trim(s + 4); }
        else if (_strnicmp(s, "woman ", 6) == 0) { toMen = false; s = Trim(s + 6); }
        Pick p = {};
        // tokens after the name: +diff, special, a number (the special's own scale)
        char* sp = strchr(s, ' ');
        if (sp) {
            *sp = 0;
            for (char* tok = strtok_s(sp + 1, " \t", &sp); tok; tok = strtok_s(nullptr, " \t", &sp)) {
                if (_stricmp(tok, "+diff") == 0) p.keepDiff = true;
                else if (_stricmp(tok, "special") == 0) p.special = true;
                else p.scale = (float)atof(tok);
            }
        } else {
            char* plus = strstr(s, "+diff");
            if (plus) { p.keepDiff = true; *plus = 0; }
        }
        s = Trim(s);
        if (strchr(s, ';') || strchr(s, ' ') || !*s) { Log("Crowd: \"%s\" in crowds.txt is not a preset name, ignored", s); continue; }
        if (_stricmp(s, "keep") != 0) strncpy_s(p.name, s, _TRUNCATE);
        if (toMen && g_menCount < (int)ARRAYSIZE(g_men)) g_men[g_menCount++] = p;
        if (toWomen && g_womenCount < (int)ARRAYSIZE(g_women)) g_women[g_womenCount++] = p;
    }
    fclose(f);
    g_notOn[nn] = 0;
    if (nn == 1) g_notOn[0] = 0;

    if (!g_menCount && !g_womenCount) { Log("Crowd: crowds.txt has no presets, crowds left alone"); return; }
    for (int slot = 0; slot < 2; ++slot) {
        const Pick* l = slot ? g_women : g_men;
        int c = slot ? g_womenCount : g_menCount;
        char list[4096] = "";
        size_t used = 0;
        for (int i = 0; i < c && used < sizeof(list) - 120; ++i)
            used += _snprintf_s(list + used, sizeof(list) - used, _TRUNCATE, "%s%s%s%s", i ? ", " : "", l[i].name[0] ? l[i].name : "keep",
                                l[i].keepDiff ? "+diff" : "", (!l[i].special && l[i].scale > 0.05f) ? " (own size)" : "");
        Log("Crowd: %s crowd zombies become one of %d: %s", slot ? "female" : "male", c, c ? list : "(none: left as they are)");
    }
    if (!g_buildKnown) { Log("Crowd: skipped, this game build was not tested with this version"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) return;
    g_crowdSite = (ULONG_PTR)gamedll + kCrowdSiteOffset;

    g_rng = GetTickCount64() ^ ((ULONGLONG)GetCurrentProcessId() << 32) ^ 0x9E3779B97F4A7C15ULL;
    if (!g_rng) g_rng = 1;
    ULONGLONG seed = g_rng;

    g_orig = (StrFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll",
                                      "?SetAndProcessPresets@IGSObject@@QEAAXAEBV?$string_base@D@ttl@@@Z", (void*)WCrowdPresets);
    if (!g_orig) { Log("Crowd: could not watch SetAndProcessPresets, crowds left alone"); return; }

    Log("Crowd: ON, seed %016llX", seed);
    bool anySpecial = false, anySized = false;
    for (int i = 0; i < g_menCount; ++i) { anySpecial |= g_men[i].special; anySized |= !g_men[i].special && g_men[i].scale > 0.05f; }
    for (int i = 0; i < g_womenCount; ++i) { anySpecial |= g_women[i].special; anySized |= !g_women[i].special && g_women[i].scale > 0.05f; }
    if (anySpecial || anySized) InstallSpecialScale(gamedll);   // puts back own sizes after the crowd step
    if (anySpecial) {
        InstallWakeGuard(gamedll);
        g_gameBase = (ULONG_PTR)gamedll;
        g_skinSeed = (SkinSeedFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetSkinSeed@IModelObject@@QEAAXH@Z", (void*)HSkinSeed);
        g_meshColor = (MeshColorFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetMeshColor@IModelObject@@QEAAXIAEBVvec4@@@Z", (void*)HMeshColor);
        if (!g_skinSeed || !g_meshColor) {
            if (g_skinSeed) PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetSkinSeed@IModelObject@@QEAAXH@Z", (void*)g_skinSeed);
            if (g_meshColor) PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetMeshColor@IModelObject@@QEAAXIAEBVvec4@@@Z", (void*)g_meshColor);
            g_skinSeed = nullptr; g_meshColor = nullptr;
            Log("Crowd special: could not watch the skin/colour calls; stand-in textures may still mix in");
        } else Log("Crowd special: stand-in skin seed and colour not applied to specials");
    }
    if (g_notOn[0]) Log("Crowd: crowds stay vanilla on maps %s", g_notOn);
}
