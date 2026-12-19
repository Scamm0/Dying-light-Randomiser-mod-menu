// 0.5 research: watch how gamedll creates objects and applies presets, to find the spawn path.
// Watch only: every call is passed on unchanged.
//
// Only active if <game>\RandomiserHook\trace_spawns.txt exists. Then gamedll's calls to these
// engine functions are traced to <game>\randomiser_spawn_trace.log (first 200,000 lines):
//   IGSObject::CreateObject(rtti, bool, name)            -> class name, object name, new object
//   IGSObject::ReplCreateObject(rtti, uint, uint, bool, name)
//   IGSObject::SetAndProcessPresets(text) / ProcessPresets(text)   -> object, its class, preset text
//   IModelObject::SetCharacterNames(a, b)                -> object, the two names
//   IModelObject::CharacterPresetExists(text)            -> object, preset name, result
//   IModelObject::MeshExist(text) (static)               -> mesh name, result
// Each line has the time, thread, and the place in gamedll that made the call (gamedll+0x...).
// Level changes are marked in the trace too. A summary per function goes to randomiser_hook.log.

#include "hook.h"
#include <intrin.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#pragma intrinsic(_ReturnAddress)

struct TtlString { const char* text; };   // ttl::string_base<char>: first field is the text pointer

static HANDLE  g_trace = INVALID_HANDLE_VALUE;
static SRWLOCK g_traceLock = SRWLOCK_INIT;
static volatile LONG g_traceLines;
static const LONG kMaxTraceLines = 200000;
static ULONGLONG g_t0;

enum { kCreate, kReplCreate, kSetPresets, kProcPresets, kCharNames, kCharExists, kMeshExist, kCount };
static const char* kNames[kCount] = { "CreateObject", "ReplCreateObject", "SetAndProcessPresets",
                                      "ProcessPresets", "SetCharacterNames", "CharacterPresetExists", "MeshExist" };
static volatile LONG g_calls[kCount];

using ClassNameFn = const char* (*)(const void*);
static ClassNameFn g_rttiName;     // CRTTI::GetClassNameA (on a class description)
static ClassNameFn g_objectName;   // CRTTIObject::GetClassNameA (on an object)

static void Trace(const char* fmt, ...)
{
    if (g_trace == INVALID_HANDLE_VALUE) return;
    if (InterlockedIncrement(&g_traceLines) > kMaxTraceLines) return;
    char line[1024];
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "%9.3f %6lu ", (GetTickCount64() - g_t0) / 1000.0,
                        GetCurrentThreadId());
    va_list ap;
    va_start(ap, fmt);
    int m = _vsnprintf_s(line + n, sizeof(line) - n - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    n = (m < 0) ? (int)strlen(line) : n + m;
    line[n++] = '\r';
    line[n++] = '\n';
    AcquireSRWLockExclusive(&g_traceLock);
    DWORD w;
    WriteFile(g_trace, line, (DWORD)n, &w, nullptr);
    ReleaseSRWLockExclusive(&g_traceLock);
}

static const char* Str(const TtlString* s, char* out, size_t n)
{
    __try {
        return SafeStr(s ? s->text : nullptr, out, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(out, n, "(unreadable)");
        return out;
    }
}

static const char* ClassOf(ClassNameFn fn, const void* p, char* out, size_t n)
{
    if (!fn || !p) { strcpy_s(out, n, "?"); return out; }
    __try {
        return SafeStr(fn(p), out, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(out, n, "?");
        return out;
    }
}

// Shorter caller text: "+0x1DA4D9" when the caller is in gamedll.
static const char* Caller(void* ret, char* out, size_t n)
{
    Where(ret, out, n);
    if (_strnicmp(out, "gamedll_x64_rwdi.dll", 20) == 0) memmove(out, out + 20, strlen(out + 20) + 1);
    return out;
}

// ---------------------------------------------------------------- the watchers

using CreateFn     = void* (*)(void*, const void*, bool, const TtlString*);
using ReplCreateFn = void* (*)(void*, const void*, unsigned, unsigned, bool, const TtlString*);
using StrFn        = void  (*)(void*, const TtlString*);
using Str2Fn       = void  (*)(void*, const TtlString*, const TtlString*);
using ExistsFn     = bool  (*)(const void*, const TtlString*);
using MeshFn       = bool  (*)(const TtlString*);

static CreateFn     g_create;
static ReplCreateFn g_replCreate;
static StrFn        g_setPresets, g_procPresets;
static Str2Fn       g_charNames;
static ExistsFn     g_charExists;
static MeshFn       g_meshExist;

// Notes an AI spawn for the crash report when the text is a character preset ("Character;...").
// Done before the game processes it, so a crash during the spawn still shows it.
static void NoteIfCharacter(const char* how, const TtlString* s)
{
    if (!s) return;
    char t[256];
    Str(s, t, sizeof(t));
    if (strncmp(t, "Character;", 10) == 0) NoteSpawn(how, t + 10);
}

static void* WCreate(void* self, const void* rtti, bool b, const TtlString* name)
{
    NoteIfCharacter("CreateObject", name);
    void* obj = g_create(self, rtti, b, name);
    InterlockedIncrement(&g_calls[kCreate]);
    if (g_trace != INVALID_HANDLE_VALUE) {
        char c[128], s[256], at[128];
        Trace("CreateObject      %-14s class=%s name=\"%s\" b=%d -> %p", Caller(_ReturnAddress(), at, sizeof(at)),
              ClassOf(g_rttiName, rtti, c, sizeof(c)), name ? Str(name, s, sizeof(s)) : "(none)", (int)b, obj);
    }
    return obj;
}

static void* WReplCreate(void* self, const void* rtti, unsigned a, unsigned b, bool c, const TtlString* name)
{
    NoteIfCharacter("ReplCreateObject", name);
    void* obj = g_replCreate(self, rtti, a, b, c, name);
    InterlockedIncrement(&g_calls[kReplCreate]);
    if (g_trace != INVALID_HANDLE_VALUE) {
        char cl[128], s[256], at[128];
        Str(name, s, sizeof(s));
        // 0.12 research: for character spawns, the callers above, to tell encounter spawns from ambient ones
        char chain[512] = "";
        if (name && strncmp(s, "Character;", 10) == 0) {
            void* fr[10];
            USHORT k = RtlCaptureStackBackTrace(0, 10, fr, nullptr);
            void* ret = _ReturnAddress();
            USHORT i = 0;
            while (i < k && fr[i] != ret) ++i;
            size_t used = 0;
            for (USHORT j = i + 1; j < k && j <= i + 5 && used < sizeof(chain) - 40; ++j) {
                char w[96];
                used += _snprintf_s(chain + used, sizeof(chain) - used, _TRUNCATE, " < %s", Caller(fr[j], w, sizeof(w)));
            }
        }
        Trace("ReplCreateObject  %-14s class=%s name=\"%s\" %u %u %d -> %p%s", Caller(_ReturnAddress(), at, sizeof(at)),
              ClassOf(g_rttiName, rtti, cl, sizeof(cl)), name ? s : "(none)", a, b, (int)c, obj, chain);
    }
    return obj;
}

static void WSetPresets(void* self, const TtlString* text)
{
    NoteIfCharacter("SetAndProcessPresets", text);
    if (g_trace != INVALID_HANDLE_VALUE) {
        char c[128], s[512], at[128];
        Str(text, s, sizeof(s));
        // 0.12 research: callers above, for character presets not set by the crowd (+0x20C75D)
        char chain[512] = "";
        HMODULE gd = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
        void* ret = _ReturnAddress();
        if (strncmp(s, "Character;", 10) == 0 && gd && (ULONG_PTR)ret != (ULONG_PTR)gd + 0x20C75D) {
            void* fr[10];
            USHORT k = RtlCaptureStackBackTrace(0, 10, fr, nullptr);
            USHORT i = 0;
            while (i < k && fr[i] != ret) ++i;
            size_t used = 0;
            for (USHORT j = i + 1; j < k && j <= i + 5 && used < sizeof(chain) - 40; ++j) {
                char w[96];
                used += _snprintf_s(chain + used, sizeof(chain) - used, _TRUNCATE, " < %s", Caller(fr[j], w, sizeof(w)));
            }
        }
        Trace("SetAndProcessPresets %-11s obj=%p (%s) \"%s\"%s", Caller(ret, at, sizeof(at)), self,
              ClassOf(g_objectName, self, c, sizeof(c)), s, chain);
    }
    InterlockedIncrement(&g_calls[kSetPresets]);
    g_setPresets(self, text);
}

static void WProcPresets(void* self, const TtlString* text)
{
    char c[128], s[512], at[128];
    Trace("ProcessPresets    %-14s obj=%p (%s) \"%s\"", Caller(_ReturnAddress(), at, sizeof(at)), self,
          ClassOf(g_objectName, self, c, sizeof(c)), Str(text, s, sizeof(s)));
    InterlockedIncrement(&g_calls[kProcPresets]);
    g_procPresets(self, text);
}

static void WCharNames(void* self, const TtlString* a, const TtlString* b)
{
    char c[128], s1[256], s2[256], at[128];
    Trace("SetCharacterNames %-14s obj=%p (%s) \"%s\" \"%s\"", Caller(_ReturnAddress(), at, sizeof(at)), self,
          ClassOf(g_objectName, self, c, sizeof(c)), Str(a, s1, sizeof(s1)), Str(b, s2, sizeof(s2)));
    InterlockedIncrement(&g_calls[kCharNames]);
    g_charNames(self, a, b);
}

static bool WCharExists(const void* self, const TtlString* text)
{
    bool r = g_charExists(self, text);
    InterlockedIncrement(&g_calls[kCharExists]);
    char s[256], at[128];
    Trace("CharacterPresetExists %-10s obj=%p \"%s\" = %d", Caller(_ReturnAddress(), at, sizeof(at)), self,
          Str(text, s, sizeof(s)), (int)r);
    return r;
}

static bool WMeshExist(const TtlString* text)
{
    bool r = g_meshExist(text);
    InterlockedIncrement(&g_calls[kMeshExist]);
    char s[256], at[128];
    Trace("MeshExist         %-14s \"%s\" = %d", Caller(_ReturnAddress(), at, sizeof(at)), Str(text, s, sizeof(s)), (int)r);
    return r;
}

// ---------------------------------------------------------------- AI and animation file access (Blinded research)
// Only with the trace on. Records every lookup or open of an AI or animation file, and whether it was found.

static bool InterestingFile(const char* p)
{
    char low[260];
    size_t i = 0;
    for (; p[i] && i < sizeof(low) - 1; ++i) low[i] = (char)((p[i] >= 'A' && p[i] <= 'Z') ? p[i] + 32 : p[i]);
    low[i] = 0;
    return strstr(low, "ai/") || strstr(low, "ai\\") || strstr(low, "anim") || strstr(low, "blinded") ||
           strstr(low, "guardian") || strstr(low, "hr_") || strstr(low, "hellraid");
}

void TraceFileAccess(const char* how, const char* path, int found, void* ret)
{
    if (g_trace == INVALID_HANDLE_VALUE || !path) return;
    char p[260], at[128];
    SafeStr(path, p, sizeof(p));
    if (!InterestingFile(p)) return;
    Trace("FILE %-22s %-26s %s %s", how, Where(ret, at, sizeof(at)), found < 0 ? "  " : found ? "ok" : "--", p);
}

using ExistFn     = bool (*)(const char*);
using FileOpenFn  = bool (*)(void*, const char*, int, int);
struct FileHooks { ExistFn exists, doesExist; FileOpenFn fileOpen, cachedOpen; };
static FileHooks g_fh[2];   // 0 = gamedll, 1 = engine

#define FILE_WATCHERS(N, WHO)                                                                              \
    static bool WExists##N(const char* p) { bool r = g_fh[N].exists(p);                                    \
        TraceFileAccess(WHO " exists", p, r, _ReturnAddress()); return r; }                                \
    static bool WDoesExist##N(const char* p) { bool r = g_fh[N].doesExist(p);                              \
        TraceFileAccess(WHO " does_file_exist", p, r, _ReturnAddress()); return r; }                       \
    static bool WFileOpen##N(void* s, const char* p, int m, int f) { bool r = g_fh[N].fileOpen(s, p, m, f); \
        TraceFileAccess(WHO " file::open", p, r, _ReturnAddress()); return r; }                            \
    static bool WCachedOpen##N(void* s, const char* p, int m, int f) { bool r = g_fh[N].cachedOpen(s, p, m, f); \
        TraceFileAccess(WHO " cachedrdfile::open", p, r, _ReturnAddress()); return r; }
FILE_WATCHERS(0, "gamedll")
FILE_WATCHERS(1, "engine")

static int InstallFileWatchers(int n, HMODULE mod, const char* name, void* ex, void* de, void* fo, void* co)
{
    const char* f = "filesystem_x64_rwdi.dll";
    g_fh[n].exists     = (ExistFn)   PatchImportPublic(mod, name, f, "?exists@fs@@YA_NPEBD@Z", ex);
    g_fh[n].doesExist  = (ExistFn)   PatchImportPublic(mod, name, f, "?does_file_exist@fs@@YA_NPEBD@Z", de);
    g_fh[n].fileOpen   = (FileOpenFn)PatchImportPublic(mod, name, f, "?open@file@fs@@UEAA_NPEBDW4TYPE@EFSMode@@W4FLAGS@FFSOpenFlags@@@Z", fo);
    g_fh[n].cachedOpen = (FileOpenFn)PatchImportPublic(mod, name, f, "?open@cachedrdfile@fs@@UEAA_NPEBDW4TYPE@EFSMode@@W4FLAGS@FFSOpenFlags@@@Z", co);
    return !!g_fh[n].exists + !!g_fh[n].doesExist + !!g_fh[n].fileOpen + !!g_fh[n].cachedOpen;
}

// ---------------------------------------------------------------- setup and summaries

void SpawnWatchLevelChange(const char* to)
{
    if (g_trace == INVALID_HANDLE_VALUE) return;
    Trace("==== level change -> %s", to);
    Log("Spawn trace so far: CreateObject %ld, ReplCreateObject %ld, SetAndProcessPresets %ld, ProcessPresets %ld, "
        "SetCharacterNames %ld, CharacterPresetExists %ld, MeshExist %ld (trace lines %ld)",
        g_calls[0], g_calls[1], g_calls[2], g_calls[3], g_calls[4], g_calls[5], g_calls[6], g_traceLines);
}

void InstallSpawnWatch()
{
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    HMODULE engine  = GetModuleHandleW(L"engine_x64_rwdi.dll");
    if (!gamedll || !engine) return;
    const char* e = "engine_x64_rwdi.dll";

    // Always: note AI spawns (the character preset text) for the crash report.
    g_create      = (CreateFn)    PatchImportPublic(gamedll, "gamedll", e, "?CreateObject@IGSObject@@QEAAPEAV1@AEBVCRTTI@@_NPEBV?$string_base@D@ttl@@@Z", (void*)WCreate);
    g_replCreate  = (ReplCreateFn)PatchImportPublic(gamedll, "gamedll", e, "?ReplCreateObject@IGSObject@@QEAAPEAV1@AEBVCRTTI@@II_NPEBV?$string_base@D@ttl@@@Z", (void*)WReplCreate);
    g_setPresets  = (StrFn)       PatchImportPublic(gamedll, "gamedll", e, "?SetAndProcessPresets@IGSObject@@QEAAXAEBV?$string_base@D@ttl@@@Z", (void*)WSetPresets);
    Log("Spawn notes for crash reports: %s", g_create && g_replCreate && g_setPresets ? "on" : "only partly on");

    // Research trace: only with RandomiserHook\trace_spawns.txt.
    wchar_t flag[MAX_PATH], file[MAX_PATH];
    _snwprintf_s(flag, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\trace_spawns.txt", g_gameDir);
    if (GetFileAttributesW(flag) == INVALID_FILE_ATTRIBUTES) return;
    _snwprintf_s(file, MAX_PATH, _TRUNCATE, L"%srandomiser_spawn_trace.log", g_gameDir);
    g_trace = CreateFileW(file, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    g_t0 = GetTickCount64();
    Trace("Script Hook Randomiser %s spawn trace. Columns: seconds since start, thread, function, caller (gamedll+offset), details",
          HOOK_VERSION);
    g_rttiName   = (ClassNameFn)GetProcAddress(engine, "?GetClassNameA@CRTTI@@UEBAPEBDXZ");
    g_objectName = (ClassNameFn)GetProcAddress(engine, "?GetClassNameA@CRTTIObject@@QEBAPEBDXZ");
    int fg = InstallFileWatchers(0, gamedll, "gamedll", (void*)WExists0, (void*)WDoesExist0, (void*)WFileOpen0, (void*)WCachedOpen0);
    int fe = InstallFileWatchers(1, engine, "engine", (void*)WExists1, (void*)WDoesExist1, (void*)WFileOpen1, (void*)WCachedOpen1);
    Log("Spawn trace: AI and animation file lookups traced (%d of 4 in gamedll, %d of 4 in engine)", fg, fe);
    g_procPresets = (StrFn)       PatchImportPublic(gamedll, "gamedll", e, "?ProcessPresets@IGSObject@@QEAAXAEBV?$string_base@D@ttl@@@Z", (void*)WProcPresets);
    g_charNames   = (Str2Fn)      PatchImportPublic(gamedll, "gamedll", e, "?SetCharacterNames@IModelObject@@QEAAXAEBV?$string_base@D@ttl@@0@Z", (void*)WCharNames);
    g_charExists  = (ExistsFn)    PatchImportPublic(gamedll, "gamedll", e, "?CharacterPresetExists@IModelObject@@QEBA_NAEBV?$string_base@D@ttl@@@Z", (void*)WCharExists);
    g_meshExist   = (MeshFn)      PatchImportPublic(gamedll, "gamedll", e, "?MeshExist@IModelObject@@SA_NAEBV?$string_base@D@ttl@@@Z", (void*)WMeshExist);

    Log("Spawn trace: ON (RandomiserHook\\trace_spawns.txt found), writing randomiser_spawn_trace.log. Watching: %s%s%s%s%s%s%s",
        g_create ? "CreateObject " : "", g_replCreate ? "ReplCreateObject " : "", g_setPresets ? "SetAndProcessPresets " : "",
        g_procPresets ? "ProcessPresets " : "", g_charNames ? "SetCharacterNames " : "",
        g_charExists ? "CharacterPresetExists " : "", g_meshExist ? "MeshExist" : "");
}
