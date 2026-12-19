// 0.23: a "Script Hook Randomiser" tab in DK_ModSettings' MOD SETTINGS screen (pause menu), when that mod is installed.
// DK_ModSettings is by DK05 (DRIFT_KILLER05); dk_modsettings.h is its public SDK header, used as it says: the API is
// acquired at run time (GetModuleHandle("DK_ModSettings.asi") + DKMS_GetAPI), so nothing links to it and the Script
// Hook works exactly as before without it.
// Our winmm.dll loads before DK's dsound.dll loader loads DK_ModSettings.asi, so a background thread asks for the
// API every half second for up to 5 minutes and registers the tab once it answers.
//
// The tab's settings write the same RandomiserHook\*.txt files as the Script Hook menu, so both always agree. Changes
// apply at once where the hook can do that while the game runs; the rest say "next launch" in their description.
// Callbacks run on the game's UI thread.
#include "hook.h"
#include "dk_modsettings.h"
#include <stdio.h>

// fov.cpp
int  FovGetExtra(); void FovSetExtra(int deg); int FovGetCutscenes(); void FovSetCutscenes(int on); bool FovHookActive(); void FovSave();
// items_any.cpp
bool WeaponsActive(); int WeaponsGetElemental(); void WeaponsSetElemental(int pct); int WeaponsGetRange(); void WeaponsSetRange(int r); void WeaponsSave();
bool ItemsAnyHooked(); int ItemsGetAny(); void ItemsSetAny(int on); int PlacedGet(); void PlacedSet(int on); void ItemsSave();

static const DKMS_API* g_api;
static DKMS_ModHandle g_mod;
static DKMS_ModDesc g_desc;   // kept alive (the API copies strings, but the struct is cheap to keep)

static int  __cdecl GExtra(void*) { return FovGetExtra(); }
static void __cdecl SExtra(int v, void*) { FovSetExtra(v); }
static int  __cdecl GCut(void*) { return FovGetCutscenes(); }
static void __cdecl SCut(int v, void*) { FovSetCutscenes(v); }
static int  __cdecl GElem(void*) { return WeaponsGetElemental(); }
static void __cdecl SElem(int v, void*) { WeaponsSetElemental(v); }
static int  __cdecl GRange(void*) { return WeaponsGetRange(); }
static void __cdecl SRange(int v, void*) { WeaponsSetRange(v); }
static int  __cdecl GAny(void*) { return ItemsGetAny(); }
static void __cdecl SAny(int v, void*) { ItemsSetAny(v); }
static int  __cdecl GPlaced(void*) { return PlacedGet(); }
static void __cdecl SPlaced(int v, void*) { PlacedSet(v); }

static void __cdecl OnSave(void*)
{
    FovSave();
    WeaponsSave();
    ItemsSave();
}

static void Register()
{
    g_desc = {};
    g_desc.struct_size = sizeof(DKMS_ModDesc);
    g_desc.id = "randomiser.scripthook";
    g_desc.name = "Script Hook Randomiser";
    g_desc.version = HOOK_VERSION;
    g_desc.description = "Live settings for the Dying Light Script Hook Randomiser. The Script Hook menu (Script Hook Menu.bat) has every option.";
    g_desc.on_save = OnSave;
    g_mod = g_api->register_mod(&g_desc);
    if (!g_mod) { Log("Mod settings: DK_ModSettings refused the tab"); return; }

    DKMS_CatHandle cam = g_api->add_category(g_mod, "camera", "Camera");
    g_api->add_int(g_mod, cam, "extra_fov", "Extra FOV",
                   FovHookActive() ? "Degrees added on top of the game's FOV slider (its maximum is 72). Every view is widened by the same ratio, so aiming and cutscene close-ups still zoom. Applies at once."
                                   : "Degrees added on top of the game's FOV slider. The FOV hook isn't active this session (see randomiser_hook.log); saved for the next launch.",
                   0, 60, 5, 0, "+%d", GExtra, SExtra, nullptr);
    g_api->add_toggle(g_mod, cam, "fov_cutscenes", "Extra FOV in cutscenes",
                      "Also widens the engine's own cameras, which includes cutscenes. Applies at once.", 0, GCut, SCut, nullptr);

    DKMS_CatHandle wpn = g_api->add_category(g_mod, "weapons", "Weapons");
    const char* live = WeaponsActive() ? " Applies at once." : " Random weapons are off this session: turn on 'Random weapon tiers and stats' in the Script Hook menu and restart.";
    char d1[400], d2[400];
    _snprintf_s(d1, sizeof(d1), _TRUNCATE, "Chance that a new weapon comes with a random elemental mod (poison, bleeding, shock, burning, impact).%s", live);
    _snprintf_s(d2, sizeof(d2), _TRUNCATE, "How far weapon stats can go. Vanilla: the game's limits. Loose: each weapon's damage, durability and price x0.5 to x3. Wild: x0.2 to x10 and any level 1-60. Weapons keep their own numbers.%s", live);
    g_api->add_int(g_mod, wpn, "elemental", "Elemental mod chance", d1, 0, 100, 5, 25, "%d%%", GElem, SElem, nullptr);
    static const char* kRanges[] = { "VANILLA", "LOOSE", "WILD" };
    g_api->add_choice(g_mod, wpn, "stat_range", "Stat range", d2, kRanges, 3, 2, GRange, SRange, nullptr);

    DKMS_CatHandle loot = g_api->add_category(g_mod, "loot", "Loot and items");
    g_api->add_toggle(g_mod, loot, "any_item", "Any item at all",
                      ItemsAnyHooked() ? "Loot can be any item in the game, not only items on loot lists. Applies at once."
                                       : "Loot can be any item in the game. Saved for the next launch (the loot hook isn't installed this session).",
                      0, GAny, SAny, nullptr);
    g_api->add_toggle(g_mod, loot, "placed_items", "Items lying around the world are random",
                      "Weapons on the ground, valuables and parts on shelves become random items; they re-roll when an area loads. Applies from the next area load if its hook is installed this session (otherwise next launch).",
                      0, GPlaced, SPlaced, nullptr);
    Log("Mod settings: Script Hook Randomiser tab added to DK_ModSettings (pause menu > MOD SETTINGS)");
}

static DWORD WINAPI DkmsThread(LPVOID)
{
    for (int i = 0; i < 600; ++i) {   // 5 minutes
        g_api = DKMS_Acquire();
        if (g_api) {
            __try { Register(); } __except (EXCEPTION_EXECUTE_HANDLER) { Log("Mod settings: exception while adding the tab (code 0x%08lX)", GetExceptionCode()); }
            return 0;
        }
        Sleep(500);
    }
    return 0;
}

void StartModSettings()
{
    wchar_t asi[MAX_PATH];
    _snwprintf_s(asi, MAX_PATH, _TRUNCATE, L"%sDK_ModSettings.asi", g_gameDir);
    if (GetFileAttributesW(asi) == INVALID_FILE_ATTRIBUTES) { Log("Mod settings: DK_ModSettings not installed (no in-game tab)"); return; }
    wchar_t off[MAX_PATH];   // 0.26.1: the Bonus tab's switch
    _snwprintf_s(off, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\mod_settings_off.txt", g_gameDir);
    if (GetFileAttributesW(off) != INVALID_FILE_ATTRIBUTES) { Log("Mod settings: the in-game tab is turned off in the Script Hook menu"); return; }
    HANDLE h = CreateThread(nullptr, 0, DkmsThread, nullptr, 0, nullptr);
    if (h) { CloseHandle(h); Log("Mod settings: DK_ModSettings found; the Script Hook tab is added when it starts"); }
}
