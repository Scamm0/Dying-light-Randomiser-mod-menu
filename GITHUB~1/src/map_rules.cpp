// 0.4: per-map mounting.
//
// RandomiserHook\maps.txt lists paks or folders (inside RandomiserHook) that must only be loaded on
// some maps, or on every map except some. One rule per line:
//
//     # comment
//     <pak file or folder>   only   <map>, <map>, ...
//     <pak file or folder>   not    <map>, <map>, ...
//     check <file path>                          (logs whether the game can see this file)
//
// Map names are the game's own: slums, wasteland (Countryside), wasteland_final, prison,
// slums_btz_tutorial (Be the Zombie), stadium (Bozak Horde), hellraid, menu_lvl_new, ...
// Sources named in maps.txt are left out of the normal startup mount (fs_mount.cpp).
//
// When: fs_watch.cpp sees the game write "Changing level from <a> to <b>" to its log. That happens
// on the game's thread just before the new level starts loading, so the right files are in place
// before the level reads them. Sources are added with fs::add_source (and then win over everything
// mounted before) and removed with fs::rem_source.

#include "hook.h"
#include <stdio.h>
#include <string.h>

using AddFn    = bool (*)(const char*, int);
using RemFn    = bool (*)(const char*);
using ExistsFn = bool (*)(const char*);

struct Rule {
    char name[128];       // as written in maps.txt
    char path[MAX_PATH * 3];
    bool folder;
    bool only;            // true: only on the listed maps; false: on every map except them
    char maps[512];       // ",map1,map2," lower case, for easy searching
    bool mounted;
};

static Rule  g_rules[32];
static int   g_ruleCount;
static char  g_checks[8][256];
static int   g_checkCount;
static bool  g_loaded;
static SRWLOCK g_lock = SRWLOCK_INIT;

static char* Trim(char* s)
{
    while (*s == ' ' || *s == '\t') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

void LoadMapRules()
{
    if (g_loaded) return;
    g_loaded = true;
    char root[MAX_PATH * 3], u8[MAX_PATH * 3], file[MAX_PATH * 3];
    _snprintf_s(root, sizeof(root), _TRUNCATE, "%sRandomiserHook\\", U8(g_gameDir, u8, sizeof(u8)));
    _snprintf_s(file, sizeof(file), _TRUNCATE, "%smaps.txt", root);
    FILE* f = nullptr;
    if (fopen_s(&f, file, "rb") != 0 || !f) return;   // no maps.txt: no per-map rules

    char line[1024];
    int lineNo = 0;
    while (fgets(line, sizeof(line), f)) {
        ++lineNo;
        char* s = Trim(line);
        if (!*s || *s == '#') continue;
        if (_strnicmp(s, "check ", 6) == 0) {
            if (g_checkCount < (int)ARRAYSIZE(g_checks)) strncpy_s(g_checks[g_checkCount++], Trim(s + 6), _TRUNCATE);
            continue;
        }
        // <name> only|not <maps>
        char* kw = strstr(s, " only ");
        bool only = true;
        if (!kw) { kw = strstr(s, " not "); only = false; }
        if (!kw || g_ruleCount >= (int)ARRAYSIZE(g_rules)) {
            Log("Map rules: maps.txt line %d not understood: %s", lineNo, s);
            continue;
        }
        *kw = 0;
        Rule& r = g_rules[g_ruleCount];
        strncpy_s(r.name, Trim(s), _TRUNCATE);
        r.only = only;
        _snprintf_s(r.path, sizeof(r.path), _TRUNCATE, "%s%s", root, r.name);
        DWORD attr = GetFileAttributesA(r.path);
        if (attr == INVALID_FILE_ATTRIBUTES) {
            Log("Map rules: maps.txt line %d: %s not found in RandomiserHook, ignored", lineNo, r.name);
            continue;
        }
        r.folder = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        // maps: "a, b ,c" -> ",a,b,c,"
        char* list = Trim(kw + (only ? 6 : 5));
        size_t n = 0;
        r.maps[n++] = ',';
        for (char* p = list; *p && n < sizeof(r.maps) - 2; ++p) {
            if (*p == ' ' || *p == '\t') continue;
            r.maps[n++] = (char)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p);
        }
        if (r.maps[n - 1] != ',') r.maps[n++] = ',';
        r.maps[n] = 0;
        r.mounted = false;
        Log("Map rules: %s (%s) %s on maps %s", r.name, r.folder ? "folder" : "pak",
            only ? "ONLY" : "on all maps EXCEPT", r.maps);
        ++g_ruleCount;
    }
    fclose(f);
}

bool IsMapRuleSource(const char* nameInRandomiserHook)
{
    LoadMapRules();
    for (int i = 0; i < g_ruleCount; ++i)
        if (_stricmp(g_rules[i].name, nameInRandomiserHook) == 0) return true;
    return false;
}

static bool MapInList(const char* list, const char* map)
{
    char key[128];
    _snprintf_s(key, sizeof(key), _TRUNCATE, ",%s,", map);
    for (char* c = key; *c; ++c) if (*c >= 'A' && *c <= 'Z') *c += 32;
    return strstr(list, key) != nullptr;
}

void ApplyMapRules(const char* map)
{
    LoadMapRules();
    if (!g_buildKnown || (!g_ruleCount && !g_checkCount)) return;

    HMODULE fsDll = GetModuleHandleW(L"filesystem_x64_rwdi.dll");
    auto add    = (AddFn)   GetProcAddress(fsDll, "?add_source@fs@@YA_NPEBDW4ENUM@FFSAddSourceFlags@@@Z");
    auto rem    = (RemFn)   GetProcAddress(fsDll, "?rem_source@fs@@YA_NPEBD@Z");
    auto exists = (ExistsFn)GetProcAddress(fsDll, "?exists@fs@@YA_NPEBD@Z");
    if (!add || !rem || !exists) return;

    AcquireSRWLockExclusive(&g_lock);
    ULONGLONG t0 = GetTickCount64();
    int added = 0, removed = 0;
    for (int i = 0; i < g_ruleCount; ++i) {
        Rule& r = g_rules[i];
        bool listed = MapInList(r.maps, map);
        bool want = r.only ? listed : !listed;
        if (want && !r.mounted) {
            bool ok = add(r.path, r.folder ? 0x10D : 0x9);
            Log("Map rules: %s %s for %s", ok ? "mounted" : "FAILED to mount", r.name, map);
            if (ok) { r.mounted = true; ++added; NoteMount(r.path, true); }
        } else if (!want && r.mounted) {
            bool ok = rem(r.path);
            Log("Map rules: %s %s for %s", ok ? "unmounted" : "FAILED to unmount", r.name, map);
            if (ok) { r.mounted = false; ++removed; }
        }
    }
    for (int i = 0; i < g_checkCount; ++i)
        Log("Map rules: check \"%s\": %s", g_checks[i], exists(g_checks[i]) ? "the game can see it" : "NOT visible to the game");
    Log("Map rules: %s ready (%d mounted, %d unmounted, %llu ms)", map, added, removed, GetTickCount64() - t0);
    ReleaseSRWLockExclusive(&g_lock);
}
