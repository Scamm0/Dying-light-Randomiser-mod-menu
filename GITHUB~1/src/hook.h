// Shared declarations for the Script Hook Randomiser DLL.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define HOOK_VERSION "1.0.0"

// winmm_proxy.cpp ------------------------------------------------------------------------
// Log a line to randomiser_hook.log (printf style). Thread safe.
void Log(const char* fmt, ...);
// Wide path -> UTF-8 for the log.
const char* U8(const wchar_t* w, char* buf, int size);
// PE build time stamp of a loaded module (identifies the game build).
DWORD GetPeTimestamp(HMODULE mod);

extern HMODULE g_self;
extern wchar_t g_gameDir[MAX_PATH];   // game exe folder, with trailing backslash
extern bool    g_buildKnown;          // game build is one this version was tested on
extern bool    g_verbose;             // RandomiserHook\verbose.txt exists: log every file system call

// fs_watch.cpp ----------------------------------------------------------------------------
// Watches the game's calls into filesystem_x64_rwdi.dll.
void InstallFsWatch();
// Copies a C string from game memory without crashing on a bad pointer.
const char* SafeStr(const char* p, char* out, size_t n);
// "module.dll+0x1234" for an address.
const char* Where(const void* addr, char* out, size_t n);
// Swaps one entry in a module's import table; returns the original function or null.
void* PatchImportPublic(HMODULE mod, const char* modName, const char* dll, const char* func, void* replacement);

// The level being loaded or played (from the game's "Changing level ... to <x>" line), "" before the first.
void CurrentLevel(char* out, size_t n);

// crowd_swap.cpp (0.5) ---------------------------------------------------------------------
// Varied crowds from RandomiserHook\crowds.txt. Install after InstallSpawnWatch.
void InstallCrowdSwap();
void CrowdSwapLevelChange(const char* to);

// spawn_watch.cpp (0.5 research) ----------------------------------------------------------
// Traces object creation and presets in gamedll, only if RandomiserHook\trace_spawns.txt exists.
void InstallSpawnWatch();
void SpawnWatchLevelChange(const char* to);   // marks a level change in the trace, logs counts
// Traces an AI/animation file lookup (found: 1 yes, 0 no, -1 unknown). Does nothing without the trace.
void TraceFileAccess(const char* how, const char* path, int found, void* ret);

// fs_mount.cpp ----------------------------------------------------------------------------
// Mounts <game>\RandomiserHook\ above everything. Called once, after the DLC sweep.
void MountModSources(void* origAddSource);
// Mounts <game>\RandomiserHook\Early\*.pak right after the base game's data, before the menus load (0.17.2).
void MountEarlySources(void* origAddSource);

// map_rules.cpp ---------------------------------------------------------------------------
// Per-map mounting from RandomiserHook\maps.txt.
void LoadMapRules();
bool IsMapRuleSource(const char* nameInRandomiserHook);
void ApplyMapRules(const char* map);   // called just before a level loads, and once at startup

// crash.cpp -------------------------------------------------------------------------------
// Installs the crash report (call again later to go in front of the game's own handler).
void InstallCrashHandler();
// Remembered for crash reports.
void NoteMount(const char* path, bool ours);
void NoteFileOpened(const char* file);
void NoteUserFolder(const char* root);
void NoteSpawn(const char* how, const char* preset);   // an AI spawn (preset without "Character;")

// random_rolls.cpp (0.6 research) ---------------------------------------------------------
// Fresh random seeds for game threads that never seed rand() (RandomiserHook\random_rolls.txt),
// and a count of rand() calls per place (RandomiserHook\trace_rand.txt).
void InstallRandomRolls();
void RandomRollsLevelChange(const char* to);

// loot_any.cpp (0.7 research) -------------------------------------------------------------
// Every loot roll picks from a random loot list (RandomiserHook\loot_anything.txt).
void InstallLootAny();
void LootAnyLevelChange(const char* to);

// items_any.cpp (0.8 research) ----------------------------------------------------------
// Every loot item is rolled from the whole item table (RandomiserHook\items_anything.txt).
void InstallItemsAny();
void ItemsAnyLevelChange(const char* to);
void InstallPlacedAny();    // RandomiserHook\placed_anything.txt: items lying in the world are random (0.15)
void PlacedAnyLevelChange(const char* to);
void InstallShopsAny();     // RandomiserHook\shops_anything.txt: random shop stock, rolled at every restock (0.9.1)
void ShopsAnyLevelChange(const char* to);
void InstallBuildTrace();

// encounter_swap.cpp (0.12) ---------------------------------------------------------------
// Encounter enemies rolled fresh for every spawn (RandomiserHook\encounters.txt).
void InstallEncounterSwap();
void EncounterSwapLevelChange(const char* to);

// items_any.cpp (0.14): quest reward items and tiers rolled at every launch (RandomiserHook\rewards_anything.txt).
// fov.cpp (0.17): wider FOV, optionally in cutscenes (RandomiserHook\fov.txt).
void InstallFov();
// instant_load.cpp (0.22): skip the engine's loading wait loop (RandomiserHook\instant_loading.txt).
void InstallInstantLoading();
// dkms.cpp (0.23): a Script Hook tab in DK_ModSettings' pause-menu MOD SETTINGS screen, when that mod is installed.
void StartModSettings();
// dialogue_live.cpp (0.24): dialogue lines rolled every time one plays (RandomiserHook\dialogue_live.txt).
void InstallDialogueLive();
void DialogueLiveLevelChange(const char* to);
// safezones.cpp (0.25.4): zombies lying on the floor that get up are random (RandomiserHook\safezone_zombies.txt).
void InstallSafeZones();
void SafeZonesLevelChange(const char* to);
// xp_random.cpp (0.26.0): every XP gain is multiplied by a random factor (RandomiserHook\xp_random.txt).
void InstallXpRandom();
void XpRandomLevelChange(const char* to);
// ui_text.cpp (0.17.1): rainbow / custom colour for text the game code colours (RandomiserHook\ui_text.txt).
void InstallUiText();
void FovLevelChange(const char* to);
void InstallRewardsAny();   // RandomiserHook\trace_items.txt: logs which code builds items (0.9 research)
