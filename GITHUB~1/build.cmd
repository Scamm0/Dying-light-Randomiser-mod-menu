@echo off
rem Builds bin\winmm.dll (Dying Light Script Hook Randomiser) with Visual Studio Build Tools 2022,
rem then checks its export table against Windows' winmm.dll and runs a small test program.
rem Double-click it, or run it from a command prompt. Needs no admin rights. Touches nothing outside this folder.
setlocal
cd /d "%~dp0"
set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo Visual Studio Build Tools 2022 not found at "%VCVARS%".
    exit /b 1
)
call "%VCVARS%" >nul 2>nul || exit /b 1
if not exist bin mkdir bin
if not exist obj mkdir obj

echo Compiling...
rc /nologo /fo obj\winmm_proxy.res src\winmm_proxy.rc || goto :fail
ml64 /nologo /c /Fo obj\winmm_stubs.obj src\winmm_stubs.asm >nul || goto :fail
ml64 /nologo /c /Fo obj\sound_stubs.obj src\sound_stubs.asm >nul || goto :fail
cl /nologo /c /O2 /MT /W4 /WX /GS /guard:cf /std:c++17 /DUNICODE /D_UNICODE ^
   /Fo"obj\\" src\winmm_proxy.cpp src\fs_watch.cpp src\fs_mount.cpp src\crash.cpp src\map_rules.cpp src\spawn_watch.cpp src\crowd_swap.cpp src\random_rolls.cpp src\loot_any.cpp src\items_any.cpp src\encounter_swap.cpp src\fov.cpp src\ui_text.cpp src\instant_load.cpp src\dkms.cpp src\dialogue_live.cpp src\safezones.cpp src\xp_random.cpp || goto :fail
link /nologo /DLL /DEF:src\winmm.def /OUT:bin\winmm.dll /IMPLIB:obj\winmm.lib /PDB:obj\winmm.pdb /PDBALTPATH:winmm.pdb /DEBUG ^
   /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /GUARD:CF /OPT:REF /OPT:ICF ^
   obj\winmm_proxy.obj obj\fs_watch.obj obj\fs_mount.obj obj\crash.obj obj\map_rules.obj obj\spawn_watch.obj obj\crowd_swap.obj obj\random_rolls.obj obj\loot_any.obj obj\items_any.obj obj\encounter_swap.obj obj\fov.obj obj\ui_text.obj obj\instant_load.obj obj\dkms.obj obj\dialogue_live.obj obj\safezones.obj obj\xp_random.obj obj\winmm_stubs.obj obj\sound_stubs.obj obj\winmm_proxy.res kernel32.lib version.lib || goto :fail

echo Checking export table...
powershell -NoProfile -ExecutionPolicy Bypass -File tools\check_exports.ps1 || goto :fail

echo Running test program...
cl /nologo /O2 /MT /W4 /WX /Fo"obj\\" /Fe"obj\test_proxy.exe" test\test_proxy.cpp >nul || goto :fail
obj\test_proxy.exe "%CD%\bin\winmm.dll" || goto :fail

echo Testing the crash report (the test program crashes on purpose)...
del /q obj\randomiser_crash_*.log 2>nul
obj\test_proxy.exe "%CD%\bin\winmm.dll" crash
if not exist obj\randomiser_crash_*.log (
    echo FAIL: no crash report was written
    goto :fail
)
echo Crash report written OK.

echo.
echo Build OK: bin\winmm.dll
exit /b 0

:fail
echo.
echo BUILD FAILED
exit /b 1
