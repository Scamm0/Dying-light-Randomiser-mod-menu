// Test program for the proxy, run by build.cmd. Not part of the mod.
// Loads bin\winmm.dll the way the game would, checks every export resolves, and calls a few
// harmless functions through the proxy to prove the calls reach Windows' real winmm.dll.
#include <windows.h>
#include <stdio.h>

// Stands in for the game's own crash handler: the proxy writes its report, then calls this,
// which ends the program quietly (no Windows "Application Error" box).
static LONG WINAPI QuietExit(EXCEPTION_POINTERS*)
{
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_EXECUTE_HANDLER;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) { wprintf(L"usage: test_proxy <path to proxy winmm.dll> [crash]\n"); return 2; }
    bool crash = argc >= 3 && _wcsicmp(argv[2], L"crash") == 0;
    if (crash) SetUnhandledExceptionFilter(QuietExit);   // before the proxy loads, like the game
    HMODULE proxy = LoadLibraryW(argv[1]);
    if (!proxy) { wprintf(L"FAIL: could not load %s (error %lu)\n", argv[1], GetLastError()); return 1; }

    // "crash": make a deliberate null-pointer write, like a real game crash, so the proxy's
    // crash report can be checked. No Windows error dialog: SEM_NOGPFAULTERRORBOX.
    if (crash) {
        SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
        wprintf(L"Crashing on purpose...\n");
        *(volatile int*)(ULONG_PTR)0x10 = 1;
        return 0;
    }

    wchar_t sys[MAX_PATH], realPath[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    swprintf_s(realPath, L"%s\\winmm.dll", sys);
    HMODULE real = GetModuleHandleW(realPath);
    if (!real || real == proxy) { wprintf(L"FAIL: real winmm.dll not loaded by the proxy\n"); return 1; }

    // Every named export of the real DLL must also resolve in the proxy.
    auto dos = (IMAGE_DOS_HEADER*)real;
    auto nt  = (IMAGE_NT_HEADERS*)((BYTE*)real + dos->e_lfanew);
    auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    auto exp = (IMAGE_EXPORT_DIRECTORY*)((BYTE*)real + dir.VirtualAddress);
    auto names = (DWORD*)((BYTE*)real + exp->AddressOfNames);
    int bad = 0;
    for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
        const char* n = (const char*)real + names[i];
        if (!GetProcAddress(proxy, n)) { printf("FAIL: proxy has no %s\n", n); ++bad; }
    }
    if (!GetProcAddress(proxy, MAKEINTRESOURCEA(2))) { printf("FAIL: proxy has no ordinal 2\n"); ++bad; }
    printf("%lu named exports checked, %d missing\n", exp->NumberOfNames, bad);

    // Call through the proxy and compare with calling the real DLL directly.
    auto pTime = (DWORD(WINAPI*)())GetProcAddress(proxy, "timeGetTime");
    auto rTime = (DWORD(WINAPI*)())GetProcAddress(real, "timeGetTime");
    DWORD a = rTime(), b = pTime(), c = rTime();
    printf("timeGetTime: real %lu, proxy %lu, real %lu\n", a, b, c);
    if (b < a || b > c) { printf("FAIL: timeGetTime through the proxy is wrong\n"); ++bad; }

    auto pDevs = (UINT(WINAPI*)())GetProcAddress(proxy, "waveOutGetNumDevs");
    auto rDevs = (UINT(WINAPI*)())GetProcAddress(real, "waveOutGetNumDevs");
    UINT pd = pDevs(), rd = rDevs();
    printf("waveOutGetNumDevs: real %u, proxy %u\n", rd, pd);
    if (pd != rd) { printf("FAIL: waveOutGetNumDevs differs\n"); ++bad; }

    auto pPeriod = (UINT(WINAPI*)(UINT))GetProcAddress(proxy, "timeBeginPeriod");
    auto pEnd    = (UINT(WINAPI*)(UINT))GetProcAddress(proxy, "timeEndPeriod");
    UINT r1 = pPeriod(1), r2 = pEnd(1);
    printf("timeBeginPeriod(1) = %u, timeEndPeriod(1) = %u (0 = OK)\n", r1, r2);
    if (r1 || r2) ++bad;

    FreeLibrary(proxy);
    printf(bad ? "Proxy test FAILED\n" : "Proxy test passed\n");
    return bad ? 1 : 0;
}
