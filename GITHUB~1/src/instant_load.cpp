// 0.22: faster loading (RandomiserHook\instant_loading.txt). The same one-byte change as the "instant loading" mod the
// user found (instantloading.asi, run by the Ultimate ASI Loader as dinput8.dll; credit to that mod's author), done
// here so no second loader DLL is needed.
//
// What it changes (engine 1.55): at engine+0x2323C1 the loading code asks for a state, and
//     +0x2323CD  dec eax / cmp eax,1
//     +0x2323D2  ja +0x2323E1          ; state not 1 or 2: go on
//     +0x2323D4  mov ecx,32h / call [Sleep] / jmp +0x2323B0    ; else wait 50 ms and ask again
// The mod turns the `ja` (77 0D) into `jmp` (EB 0D), so loading never waits in that loop. Like the mod, it only
// patches when the 9 bytes there are exactly 77 0D B9 32 00 00 00 FF 15.
#include "hook.h"
#include <string.h>
#include <stdio.h>

void InstallInstantLoading()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\instant_loading.txt", g_gameDir);
    if (GetFileAttributesW(sw) == INVALID_FILE_ATTRIBUTES) { Log("Instant loading: off"); return; }
    HMODULE engine = GetModuleHandleW(L"engine_x64_rwdi.dll");
    if (!engine) { Log("Instant loading: engine not loaded; left off"); return; }
    auto dos = (IMAGE_DOS_HEADER*)engine;
    auto nt = (IMAGE_NT_HEADERS*)((BYTE*)engine + dos->e_lfanew);
    const ULONG_PTR off = 0x2323D2;
    if (off + 9 > nt->OptionalHeader.SizeOfImage) { Log("Instant loading: engine too small for this version; left off"); return; }
    BYTE* p = (BYTE*)engine + off;
    static const BYTE kExpect[] = { 0x77, 0x0D, 0xB9, 0x32, 0x00, 0x00, 0x00, 0xFF, 0x15 };
    if (p[0] == 0xEB && memcmp(p + 1, kExpect + 1, sizeof(kExpect) - 1) == 0) { Log("Instant loading: already patched (another mod?)"); return; }
    if (memcmp(p, kExpect, sizeof(kExpect)) != 0) { Log("Instant loading: the engine code isn't what this version expects; left off"); return; }
    DWORD old;
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old)) { Log("Instant loading: could not patch; left off"); return; }
    *p = 0xEB;
    VirtualProtect(p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
    Log("Instant loading: on (RandomiserHook\\instant_loading.txt): the loading wait loop at engine+0x2323D2 is skipped");
}
