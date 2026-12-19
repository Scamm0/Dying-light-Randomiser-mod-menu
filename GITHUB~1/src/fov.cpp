// 0.17 research: a wider field of view than the options allow, optionally in cutscenes too (RandomiserHook\fov.txt).
//
// The options' FOV slider stores ExtraGameFov (0..20) in Documents\DyingLight\out\settings\video.scr; the engine reads
// it into the video settings (engine+0x23E086, no limit there). The base FOV plus 20 is the 72 the user hit.
// Every camera FOV goes through the engine's exported IBaseCamera::SetFOV(float degrees) (engine+0x12F0C0, 35 bytes):
//     mov rcx,[rcx+8]; mulss xmm1,[deg->rad]; mov rax,[rcx]; movss xmm3,[rcx+164h]; movss xmm2,[rcx+160h]; jmp [rax+40h]
// so the camera's projection is set with (radians, [cam+160h], [cam+164h]). With fov.txt the hook replaces that
// function with HookSetFOV (an absolute jump at its start; it does the same thing itself, so nothing is copied),
// which widens the view:
//   - for calls from the game code (gamedll: the player's camera);
//   - with "cutscenes", also for calls from anywhere else (the engine's own cameras: cutscenes).
// 0.17.1: widening is proportional, not "+N degrees on 40..120 views": every view is scaled by the same factor
// (tan(fov/2) x F, F = tan((72+N)/2) / tan(72/2), so a 72-degree view gets exactly +N). A zoomed shot stays zoomed
// by the same ratio. 0.17.0 left views under 40 alone, so a cutscene that zoomed snapped back to normal (user).
// "trace" logs every different (caller, FOV) pair (up to 300), to see which cameras call it, and with what.
// fov.txt lines:   extra 30      cutscenes      trace
#include "hook.h"
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

using ProjFn = void (*)(void* cam, float radians, float p160, float p164);

static float g_extra;
static double g_tanFactor = 1.0;
static bool  g_cutscenes, g_trace;
static const float* g_degToRad;
static HMODULE g_gamedll, g_engine;
static volatile LONG g_calls, g_changed;

struct Seen { void* ret; int deg10; };
static Seen g_seen[300];
static volatile LONG g_seenN;
static SRWLOCK g_seenLock = SRWLOCK_INIT;

static bool InModule(HMODULE m, const void* p)
{
    if (!m) return false;
    auto dos = (IMAGE_DOS_HEADER*)m;
    auto nt = (IMAGE_NT_HEADERS*)((BYTE*)m + dos->e_lfanew);
    return (const BYTE*)p >= (BYTE*)m && (const BYTE*)p < (BYTE*)m + nt->OptionalHeader.SizeOfImage;
}

static void HookSetFOV(void* self, float deg)
{
    void* ret = _ReturnAddress();
    InterlockedIncrement(&g_calls);
    float out = deg;
    bool fromGame = InModule(g_gamedll, ret);
    if (g_extra > 0 && deg > 1.0f && deg < 170.0f && (fromGame || g_cutscenes)) {
        const double rad = 3.14159265358979 / 180.0;
        out = (float)(2.0 * atan(tan(deg * rad / 2.0) * g_tanFactor) / rad);
        if (out > 160.0f) out = 160.0f;
        InterlockedIncrement(&g_changed);
    }
    if (g_trace) {
        int d10 = (int)(deg * 10.0f + 0.5f);
        AcquireSRWLockExclusive(&g_seenLock);
        bool seen = false;
        for (LONG i = 0; i < g_seenN && !seen; ++i) seen = g_seen[i].ret == ret && g_seen[i].deg10 == d10;
        bool add = !seen && g_seenN < (LONG)ARRAYSIZE(g_seen);
        if (add) { g_seen[g_seenN].ret = ret; g_seen[g_seenN].deg10 = d10; ++g_seenN; }
        ReleaseSRWLockExclusive(&g_seenLock);
        if (add) {
            char at[160], lvl[64];
            CurrentLevel(lvl, sizeof(lvl));
            Log("FOV: %.1f -> %.1f from %s (map %s)", deg, out, Where(ret, at, sizeof(at)), lvl[0] ? lvl : "-");
        }
    }
    __try {
        BYTE* cam = *(BYTE**)((BYTE*)self + 8);
        void** vt = *(void***)cam;
        ((ProjFn)vt[0x40 / 8])(cam, out * *g_degToRad, *(float*)(cam + 0x160), *(float*)(cam + 0x164));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static volatile LONG once;
        if (!InterlockedExchange(&once, 1)) Log("FOV: exception in SetFOV (code 0x%08lX)", GetExceptionCode());
    }
}

void InstallFov()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\fov.txt", g_gameDir);
    // 0.23: the hook is installed even without fov.txt (then it changes nothing), so the DK_ModSettings tab can
    // change the extra FOV live: patching SetFOV later, while cameras may be calling it, wouldn't be safe.
    FILE* f = nullptr;
    if (_wfopen_s(&f, sw, L"rb") == 0 && f) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            if (_strnicmp(line, "extra", 5) == 0) g_extra = (float)atof(line + 5);
            else if (_strnicmp(line, "cutscenes", 9) == 0) g_cutscenes = true;
            else if (_strnicmp(line, "trace", 5) == 0) g_trace = true;
        }
        fclose(f);
    }
    if (g_extra < 0) g_extra = 0;
    if (g_extra > 80) g_extra = 80;
    { const double rad = 3.14159265358979 / 180.0; g_tanFactor = tan((72.0 + g_extra) * rad / 2.0) / tan(72.0 * rad / 2.0); }
    if (!g_buildKnown) { Log("FOV: off (game build not recognised)"); return; }
    g_engine = GetModuleHandleW(L"engine_x64_rwdi.dll");
    g_gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    BYTE* fn = g_engine ? (BYTE*)GetProcAddress(g_engine, "?SetFOV@IBaseCamera@@QEAAXM@Z") : nullptr;
    if (!fn) { Log("FOV: SetFOV not found; left off"); return; }
    // mov rcx,[rcx+8]; mulss xmm1,[rip+d]; mov rax,[rcx]; movss xmm3,[rcx+164h]; movss xmm2,[rcx+160h]; jmp [rax+40h]
    static const BYTE a[] = { 0x48, 0x8B, 0x49, 0x08, 0xF3, 0x0F, 0x59, 0x0D };
    static const BYTE b[] = { 0x48, 0x8B, 0x01, 0xF3, 0x0F, 0x10, 0x99, 0x64, 0x01, 0x00, 0x00, 0xF3, 0x0F, 0x10, 0x91, 0x60, 0x01, 0x00, 0x00, 0x48, 0xFF, 0x60, 0x40 };
    if (memcmp(fn, a, sizeof(a)) != 0 || memcmp(fn + 12, b, sizeof(b)) != 0) { Log("FOV: SetFOV isn't what this version expects; left off"); return; }
    g_degToRad = (const float*)(fn + 12 + *(INT32*)(fn + 8));
    if (*g_degToRad < 0.0174f || *g_degToRad > 0.0175f) { Log("FOV: SetFOV's degree factor is %f, not pi/180; left off", *g_degToRad); return; }
    BYTE jmp[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
    *(void**)(jmp + 6) = (void*)&HookSetFOV;
    DWORD old;
    if (!VirtualProtect(fn, sizeof(jmp), PAGE_EXECUTE_READWRITE, &old)) { Log("FOV: could not patch; left off"); return; }
    memcpy(fn, jmp, sizeof(jmp));
    VirtualProtect(fn, sizeof(jmp), old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(jmp));
    Log("FOV: on (RandomiserHook\\fov.txt): +%.0f degrees at 72 (every view x%.3f in tan, so zooms keep their ratio)%s%s", g_extra, g_tanFactor,
        g_cutscenes ? ", cutscenes and other engine cameras too" : " (player camera only)", g_trace ? "; trace on" : "");
}

// Live settings (DK_ModSettings tab, dkms.cpp). Saved to fov.txt by FovSave.
int  FovGetExtra() { return (int)(g_extra + 0.5f); }
void FovSetExtra(int deg)
{
    if (deg < 0) deg = 0; if (deg > 60) deg = 60;
    const double rad = 3.14159265358979 / 180.0;
    g_tanFactor = tan((72.0 + deg) * rad / 2.0) / tan(72.0 * rad / 2.0);
    g_extra = (float)deg;
}
int  FovGetCutscenes() { return g_cutscenes ? 1 : 0; }
void FovSetCutscenes(int on) { g_cutscenes = on != 0; }
bool FovHookActive() { return g_degToRad != nullptr; }
void FovSave()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\fov.txt", g_gameDir);
    if (g_extra <= 0 && !g_trace) { DeleteFileW(sw); return; }
    FILE* f = nullptr;
    if (_wfopen_s(&f, sw, L"wb") != 0 || !f) return;
    if (g_extra > 0) { fprintf(f, "extra %d\r\n", (int)(g_extra + 0.5f)); if (g_cutscenes) fprintf(f, "cutscenes\r\n"); }
    if (g_trace) fprintf(f, "trace\r\n");
    fclose(f);
}

void FovLevelChange(const char* to)
{
    if (g_calls) Log("FOV: %ld camera FOV calls, %ld widened, before %s", g_calls, g_changed, to);
}
