// DK_ModSettings Public C ABI (v1) — Native Pause-Menu Mod Settings Framework for Dying Light
// Author: DK05 (DRIFT_KILLER05)
//
// Drop this single header into any Dying Light native .asi mod to register settings pages,
// categories, toggles, sliders, choice lists, interactive keybinds, and action buttons inside
// the game's native XUI pause menu (zero hard link dependency — dynamically acquired via
// DKMS_Acquire()).
#pragma once

#include <stdint.h>
#include <stddef.h>
#if defined(_WIN32) && !defined(DKMS_NO_WINDOWS_H)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DKMS_API_VERSION 1u

typedef uint32_t DKMS_ModHandle;
typedef uint32_t DKMS_CatHandle;
typedef uint32_t DKMS_ItemHandle;

typedef enum DKMS_SettingType {
    DKMS_TYPE_HEADER  = 0,  // Collapsible dropdown section header (toggles following items until next header)
    DKMS_TYPE_TOGGLE  = 1,  // Native On/Off selector
    DKMS_TYPE_CHOICE  = 2,  // Native multi-choice selector
    DKMS_TYPE_INT     = 3,  // Native stepped integer slider
    DKMS_TYPE_FLOAT   = 4,  // Native stepped float slider
    DKMS_TYPE_KEYBIND = 5,  // Native interactive Win32 VK keybind capture row
    DKMS_TYPE_ACTION  = 6,  // Native clickable action row
} DKMS_SettingType;

// Mod-level lifecycle callbacks (all optional, invoked on the game's main UI thread)
typedef void(__cdecl* DKMS_VoidFn)(void* user_data);

// Per-setting value callbacks (invoked on the game's main UI thread)
typedef int(__cdecl* DKMS_GetIntFn)(void* user_data);
typedef void(__cdecl* DKMS_SetIntFn)(int value, void* user_data);
typedef float(__cdecl* DKMS_GetFloatFn)(void* user_data);
typedef void(__cdecl* DKMS_SetFloatFn)(float value, void* user_data);

typedef struct DKMS_ModDesc {
    uint32_t struct_size;       // sizeof(DKMS_ModDesc)
    const char* id;             // Stable unique ID, e.g. "dk.apexpredator"
    const char* name;           // Display name shown in the menu header, e.g. "Apex Predator"
    const char* version;        // Display version, e.g. "1.0.27" (optional)
    const char* author;         // Display author, e.g. "DK05" (optional)
    const char* description;    // Default footer summary when mod is opened (optional)
    void* user_data;            // Passed to mod-level callbacks
    DKMS_VoidFn on_save;        // Called after any setting changes or defaults reset (write INI here)
    DKMS_VoidFn on_reset;       // Optional custom reset-to-defaults handler for this mod
    DKMS_VoidFn on_panel_open;  // Optional hook called whenever this mod's page is opened/shown
} DKMS_ModDesc;

// NOTE: All strings passed to DKMS_API functions are copied internally (stack/temporary strings are safe).
// Future API revisions will strictly append fields to the end of DKMS_API while preserving ABI v1 compatibility.
typedef struct DKMS_API {
    uint32_t version;           // DKMS_API_VERSION
    uint32_t struct_size;       // sizeof(DKMS_API)

    // Register / unregister a mod (returns 0 on error)
    DKMS_ModHandle(__cdecl* register_mod)(const DKMS_ModDesc* desc);
    void(__cdecl* unregister_mod)(DKMS_ModHandle mod);

    // Add a collapsible category dropdown inside this mod's dedicated tab (cat == 0 puts items uncategorized).
    // When a mod has 2+ categories, they start collapsed to minimize scrolling.
    DKMS_CatHandle(__cdecl* add_category)(DKMS_ModHandle mod, const char* id, const char* label);

    // Add a collapsible dropdown section header inside a category (groups following items until the next header;
    // when 2+ headers exist in a view they start collapsed to minimize scrolling; `description` shows in the footer).
    DKMS_ItemHandle(__cdecl* add_header)(
        DKMS_ModHandle mod, DKMS_CatHandle cat,
        const char* label, const char* description);

    // Add a boolean On/Off toggle (get returns 0 or 1; set receives 0 or 1)
    DKMS_ItemHandle(__cdecl* add_toggle)(
        DKMS_ModHandle mod, DKMS_CatHandle cat,
        const char* id, const char* label, const char* description,
        int default_val,
        DKMS_GetIntFn get_fn, DKMS_SetIntFn set_fn, void* user_data);

    // Add a multi-choice selector (0..choice_count-1)
    DKMS_ItemHandle(__cdecl* add_choice)(
        DKMS_ModHandle mod, DKMS_CatHandle cat,
        const char* id, const char* label, const char* description,
        const char* const* choices, int choice_count, int default_idx,
        DKMS_GetIntFn get_fn, DKMS_SetIntFn set_fn, void* user_data);

    // Add a stepped integer slider (fmt optional, e.g. "%d" or "%d%%")
    DKMS_ItemHandle(__cdecl* add_int)(
        DKMS_ModHandle mod, DKMS_CatHandle cat,
        const char* id, const char* label, const char* description,
        int min_val, int max_val, int step, int default_val, const char* fmt,
        DKMS_GetIntFn get_fn, DKMS_SetIntFn set_fn, void* user_data);

    // Add a stepped float slider (fmt optional, e.g. "%.2f" or "%.1fs" or "%.1fx")
    DKMS_ItemHandle(__cdecl* add_float)(
        DKMS_ModHandle mod, DKMS_CatHandle cat,
        const char* id, const char* label, const char* description,
        float min_val, float max_val, float step, float default_val, const char* fmt,
        DKMS_GetFloatFn get_fn, DKMS_SetFloatFn set_fn, void* user_data);

    // Add an interactive Win32 VK keybind row (get/set use Win32 VK_* codes; 0 = unbound if allow_unbind != 0)
    DKMS_ItemHandle(__cdecl* add_keybind)(
        DKMS_ModHandle mod, DKMS_CatHandle cat,
        const char* id, const char* label, const char* description,
        int default_vk, int allow_unbind,
        DKMS_GetIntFn get_fn, DKMS_SetIntFn set_fn, void* user_data);

    // Add a clickable action button row (button_text optional, defaults to "RUN")
    DKMS_ItemHandle(__cdecl* add_action)(
        DKMS_ModHandle mod, DKMS_CatHandle cat,
        const char* id, const char* label, const char* button_text, const char* description,
        DKMS_VoidFn on_click, void* user_data);

    // Ask the UI to re-read values from all getters (e.g. after an external INI reload)
    void(__cdecl* refresh_ui)(void);

    // Format a Win32 VK code into a clean human-readable name (e.g. "Y", "F5", "MOUSE4", "UNBOUND")
    void(__cdecl* format_key)(int vk, char* out_buf, int buf_cap);
} DKMS_API;

typedef const DKMS_API*(__cdecl* DKMS_GetAPI_t)(void);

#if defined(_WIN32) && !defined(DKMS_NO_WINDOWS_H)
// Acquire the live DK_ModSettings API without linking to DK_ModSettings.asi.
// Returns NULL if DK_ModSettings.asi is not installed yet or is incompatible.
// Under third-party ASI loaders that do not guarantee load order, retry on a timer/tick if NULL.
static inline const DKMS_API* DKMS_Acquire(void) {
    HMODULE mod = GetModuleHandleW(L"DK_ModSettings.asi");
    if (!mod) return NULL;
    DKMS_GetAPI_t fn = (DKMS_GetAPI_t)GetProcAddress(mod, "DKMS_GetAPI");
    if (!fn) return NULL;
    const DKMS_API* api = fn();
    if (!api || api->version < DKMS_API_VERSION || api->struct_size < sizeof(DKMS_API)) return NULL;
    return api;
}
#endif

#ifdef __cplusplus
}
#endif
