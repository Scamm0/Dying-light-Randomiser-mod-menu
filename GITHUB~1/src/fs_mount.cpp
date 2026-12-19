// Mounts the mod's own files with the game's fs::add_source, above the base game and all DLC.
//
// What gets mounted, from <game folder>\RandomiserHook\ (nothing happens if that folder is missing):
//   *.pak      every pak file, in name order, the way the game mounts its own paks (flags 0x9).
//              A later pak wins over an earlier one, so name them e.g. 10_base.pak, 20_dlc.pak.
//   Data\      a loose folder, the way the game mounts DW_DLCxx\Data (flags 0x10D). Mounted last,
//              so it wins over the paks.
// Paths inside a pak start with "data/", like the game's own paks (data/scripts/..., data/presets/...).
//
// When: called once by fs_watch.cpp, right after the game has mounted all its DLC.
// Tested on 1.55.0 (0.2.0-test): our copy of a DLC17 file won over DataDLC17_0.pak, and the game
// read our files back correctly. See DEVLOG.md.

#include "hook.h"
#include <stdio.h>

static const int kPakFlags    = 0x9;     // like DW\Data0.pak and DW_DLCxx\DataDLCxx_0.pak
static const int kFolderFlags = 0x10D;   // like DW_DLCxx\Data

using AddFn = bool (*)(const char*, int);

void MountModSources(void* origAddSource)
{
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return;
    auto add = (AddFn)origAddSource;
    if (!add) { Log("Mount: fs::add_source is not watched, cannot mount"); return; }

    char root[MAX_PATH * 3], u8[MAX_PATH * 3];
    _snprintf_s(root, sizeof(root), _TRUNCATE, "%sRandomiserHook\\", U8(g_gameDir, u8, sizeof(u8)));
    DWORD attr = GetFileAttributesA(root);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        Log("Mount: no RandomiserHook folder in the game folder, nothing to mount");
        return;
    }

    ULONGLONG t0 = GetTickCount64();
    int mounted = 0, failed = 0;

    // Every *.pak, in name order (FindFirstFile returns name order on NTFS).
    char pattern[MAX_PATH * 3];
    _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s*.pak", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (IsMapRuleSource(fd.cFileName)) continue;   // mounted per map (maps.txt)
            char path[MAX_PATH * 3];
            _snprintf_s(path, sizeof(path), _TRUNCATE, "%s%s", root, fd.cFileName);
            bool ok = add(path, kPakFlags);
            Log("Mount: %s %s", ok ? "mounted" : "FAILED to mount", path);
            if (ok) { ++mounted; NoteMount(path, true); } else ++failed;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }

    char data[MAX_PATH * 3];
    _snprintf_s(data, sizeof(data), _TRUNCATE, "%sData", root);
    attr = GetFileAttributesA(data);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) && !IsMapRuleSource("Data")) {
        bool ok = add(data, kFolderFlags);
        Log("Mount: %s %s", ok ? "mounted" : "FAILED to mount", data);
        if (ok) { ++mounted; NoteMount(data, true); } else ++failed;
    }

    Log("Mount: done, %d mounted, %d failed, %llu ms. These files now win over the game's and all DLC.",
        mounted, failed, GetTickCount64() - t0);

    // Per-map sources (maps.txt): "not" rules start mounted, "only" rules wait for their map.
    ApplyMapRules("(startup)");
}

// 0.17.2: RandomiserHook\Early\*.pak, mounted right after the base game's own data (DW\Data3.pak and the DW\Data
// folder), before the first menu loads. The menu skins (menuskin.xui, gamespecificmenuskin.xui: the inventory's text
// templates) are read at startup, about 12 s before the DLC sweep, so ui_colours.pak mounted with the rest came too
// late for them: only the HUD (read with the level) changed (user, 26 Nov). 2.0's Data3.pak is mounted at that point,
// which is why its random colours reached the inventory. Early paks win over Data0-3, not over DLC paks.
void MountEarlySources(void* origAddSource)
{
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return;
    auto add = (AddFn)origAddSource;
    if (!add) return;
    char root[MAX_PATH * 3], u8[MAX_PATH * 3], pattern[MAX_PATH * 3];
    _snprintf_s(root, sizeof(root), _TRUNCATE, "%sRandomiserHook\\Early\\", U8(g_gameDir, u8, sizeof(u8)));
    _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s*.pak", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char path[MAX_PATH * 3];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s%s", root, fd.cFileName);
        bool ok = add(path, kPakFlags);
        Log("Mount (early): %s %s", ok ? "mounted" : "FAILED to mount", path);
        if (ok) NoteMount(path, true);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}