// 0.24: "Dialogue from anywhere", rolled in game every time a line plays (RandomiserHook\dialogue_live.txt:
// "everyone" or "same"). Replaces 0.13's dialogue_shuffle.pak, which shuffled the dialogue files once at menu Apply
// (the user: the Script Hook is for in-game randomness, not 2.0-style rolls at Apply).
//
// Characters say lines through the engine's IModelObject::PlaySpeech, imported by gamedll in two versions:
//   PlaySpeech(const string& id, const string&, const string&, const string&, float, float, float, bool, unsigned)
//   PlaySpeech(SSpeechParams&)
// The hook swaps both imports. In the string version, when the first string is a dialogue line id from
// dialogue_lines.txt (tools\make_dialogue_lines.ps1: every <line id> in the game's dialogue files, with its voice
// group), it passes a random line instead, so the voice and its subtitle change together. The pick only uses lines
// whose speech bank the current map loads (tested 24 Nov: DLC lines in Harran had no voice):
//   Harran's maps      base lines                    the map slums_interior          interior lines
//   (0.24.1 "shared": base and interior lines on every Harran map, with Early\voice_banks.pak loading both banks)
//   DLC maps           base lines + that DLC's lines (stadium DW_DLC16, wasteland* DW_DLC17, tunnel DW_DLC24, hellraid DW_DLC49)
// "same": only lines of the same speaker (the id's first word, e.g. Jade_...), so Jade only says Jade lines.
// Research logging: the first calls of both versions are logged with their strings, to confirm which argument is
// the line id (if none matches, nothing is swapped and the log shows what the game passes).
#include "hook.h"
#include <stdio.h>
#include <string.h>

struct TtlStr { const char* text; unsigned length; unsigned capacity; };   // ttl::string_base<char>
using PlayStrFn = bool (*)(void* self, const TtlStr* a, const TtlStr* b, const TtlStr* c, const TtlStr* d, float f1, float f2, float f3, bool flag, unsigned n);
using PlayParFn = bool (*)(void* self, void* params);
static PlayStrFn g_playStr;
static PlayParFn g_playPar;

struct Line { char id[80]; char speaker[32]; unsigned char group; };   // group: 0 base, 1 int, 2+ DLC folders
static Line* g_lines;
static int g_linesN;
static char g_groupNames[16][16];
static int g_groupsN;
static int* g_hash;   // open addressing, size 16384, -1 = empty
static const int kHash = 32768;   // 0.24.5: ~11,400 recorded voices
static const int kMaxLines = 20000;
static bool g_same, g_shared, g_dlcAll;   // g_dlcAll (0.24.9): "DLC voices in Harran" (Early\voice_banks.pak loads the DLC banks there)
static volatile LONG g_swaps, g_logStr, g_logPar, g_unknownLogged;

static unsigned HashStr(const char* s) { unsigned h = 2166136261u; while (*s) { unsigned char c = (unsigned char)*s++; if (c >= 'A' && c <= 'Z') c += 32; h ^= c; h *= 16777619u; } return h; }   // 0.24.5: case-blind (the banks store ids in lower case)
static int FindLine(const char* id)
{
    unsigned h = HashStr(id) & (kHash - 1);
    for (int i = 0; i < kHash; ++i, h = (h + 1) & (kHash - 1)) {
        int k = g_hash[h];
        if (k < 0) return -1;
        if (_stricmp(g_lines[k].id, id) == 0) return k;
    }
    return -1;
}
static thread_local unsigned long long t_rng;
static unsigned Rand(unsigned n)
{
    if (!t_rng) { LARGE_INTEGER q; QueryPerformanceCounter(&q); t_rng = (q.QuadPart ^ ((unsigned long long)GetCurrentThreadId() << 32)) | 1; }
    t_rng ^= t_rng >> 12; t_rng ^= t_rng << 25; t_rng ^= t_rng >> 27;
    return (unsigned)(((t_rng * 0x2545F4914F6CDD1Dull) >> 33) % n);
}
// Which voice groups the current map can play.
static void AllowedGroups(bool* allow)
{
    for (int i = 0; i < 16; ++i) allow[i] = false;
    char lvl[64];
    CurrentLevel(lvl, sizeof(lvl));
    const char* dlc = nullptr;
    // 0.24.1: only the map "slums_interior" loads the small interior bank (the other slums_int* maps call map_default).
    // With "shared" (Early\voice_banks.pak: the interior bank on every Harran map, the base banks on slums_interior),
    // base and interior lines mix on every map.
    if (g_shared) { allow[0] = true; allow[1] = true; }
    else if (_stricmp(lvl, "slums_interior") == 0) { allow[1] = true; if (g_dlcAll) for (int g = 2; g < g_groupsN; ++g) allow[g] = true; return; }
    if (_stricmp(lvl, "stadium") == 0) dlc = "DW_DLC16";
    else if (_strnicmp(lvl, "wasteland", 9) == 0) dlc = "DW_DLC17";
    else if (_stricmp(lvl, "tunnel") == 0) dlc = "DW_DLC24";
    else if (_stricmp(lvl, "hellraid") == 0) dlc = "DW_DLC49";
    allow[0] = true;
    if (dlc) for (int g = 2; g < g_groupsN; ++g) if (_stricmp(g_groupNames[g], dlc) == 0) allow[g] = true;
    // 0.24.9: on Harran's maps (any map that isn't a DLC map) every DLC group, when their banks are loaded there
    if (!dlc && g_dlcAll) for (int g = 2; g < g_groupsN; ++g) allow[g] = true;
}
static const char* PickLine(int from)
{
    bool allow[16];
    AllowedGroups(allow);
    for (int tries = 0; tries < 400; ++tries) {
        const Line& l = g_lines[Rand((unsigned)g_linesN)];
        if (!allow[l.group]) continue;
        if (g_same && _stricmp(l.speaker, g_lines[from].speaker) != 0) continue;
        return l.id;
    }
    return nullptr;   // nothing fitting found quickly: keep the original line
}

static bool HPlayStr(void* self, const TtlStr* a, const TtlStr* b, const TtlStr* c, const TtlStr* d, float f1, float f2, float f3, bool flag, unsigned n)
{
    char sa[96] = "", sb[96] = "", sc[96] = "", sd[96] = "";
    if (a) SafeStr(a->text, sa, sizeof(sa));
    int k = sa[0] ? FindLine(sa) : -1;
    if (InterlockedIncrement(&g_logStr) <= 30) {
        if (b) SafeStr(b->text, sb, sizeof(sb)); if (c) SafeStr(c->text, sc, sizeof(sc)); if (d) SafeStr(d->text, sd, sizeof(sd));
        Log("Dialogue: PlaySpeech(\"%s\", \"%s\", \"%s\", \"%s\", %.2f, %.2f, %.2f, %d, %u)%s", sa, sb, sc, sd, f1, f2, f3, flag ? 1 : 0, n,
            k >= 0 ? " [a dialogue line]" : "");
    }
    if (k >= 0) {
        const char* pick = PickLine(k);
        if (pick) {
            TtlStr swapped = { pick, (unsigned)strlen(pick), (unsigned)strlen(pick) + 1 };   // ours; the engine only reads it
            LONG s = InterlockedIncrement(&g_swaps);
            if (s <= 200) Log("Dialogue: %s -> %s", sa, pick);
            return g_playStr(self, &swapped, b, c, d, f1, f2, f3, flag, n);
        }
    }
    return g_playStr(self, a, b, c, d, f1, f2, f3, flag, n);
}
// 0.24.5/0.24.6: one pick for every part of a line. A line reaches the hook up to three times: PlaySpeech (lip-sync,
// chatter subtitle), the sound manager (the voice) and the level's ShowSubtitle (conversation and radio subtitles), in
// whatever order. The first to see it rolls the pick; the others, within 4 seconds, get the same one. A name that already
// is a recent pick stays as it is.
struct Decision { char from[80]; char to[80]; DWORD tick; DWORD life; };
static Decision g_dec[64];
static SRWLOCK g_decLock = SRWLOCK_INIT;
static int g_decAt;
// The pick for line k (id as the game named it), copied to out. False when nothing should change.
static bool Decide(const char* id, int k, char* out, size_t n, bool* rolled = nullptr)
{
    DWORD now = GetTickCount();
    bool hit = false, same = false;
    if (rolled) *rolled = false;
    AcquireSRWLockExclusive(&g_decLock);
    for (int i = 0; i < 64 && !hit; ++i) {
        Decision& d = g_dec[i];
        if (!d.from[0] || now - d.tick > d.life) continue;
        if (_stricmp(d.from, id) == 0) { strncpy_s(out, n, d.to, _TRUNCATE); hit = true; }
        else if (_stricmp(d.to, id) == 0) { same = hit = true; }
    }
    if (!hit) {
        const char* pick = PickLine(k);
        if (pick) {
            Decision& d = g_dec[g_decAt++ & 63];
            strncpy_s(d.from, id, _TRUNCATE); strncpy_s(d.to, pick, _TRUNCATE); d.tick = now; d.life = 4000;
            strncpy_s(out, n, pick, _TRUNCATE); hit = true;
            if (rolled) *rolled = true;
        }
    }
    ReleaseSRWLockExclusive(&g_decLock);
    return hit && !same && _stricmp(out, id) != 0;
}
// 0.24.8: a pick made on a dialogue line record (below): PlaySpeech and the voice then see the picked id and leave it.
static void RecordPick(const char* from, const char* to)
{
    AcquireSRWLockExclusive(&g_decLock);
    Decision& d = g_dec[g_decAt++ & 63];
    strncpy_s(d.from, from, _TRUNCATE); strncpy_s(d.to, to, _TRUNCATE); d.tick = GetTickCount(); d.life = 60000;
    ReleaseSRWLockExclusive(&g_decLock);
}
// 0.24.7: the newest pick made for this line in the last 30 seconds (lookup only, never rolls). For UI text, which can
// be set again and again while a line is on screen.
static bool RecentPick(const char* id, size_t idLen, char* out, size_t n)
{
    DWORD now = GetTickCount(), best = 0xFFFFFFFF;
    bool hit = false;
    AcquireSRWLockShared(&g_decLock);
    for (int i = 0; i < 64; ++i) {
        const Decision& d = g_dec[i];
        if (!d.from[0] || now - d.tick > 30000 || now - d.tick >= best) continue;
        if (strlen(d.from) == idLen && _strnicmp(d.from, id, idLen) == 0) { strncpy_s(out, n, d.to, _TRUNCATE); best = now - d.tick; hit = true; }
    }
    ReleaseSRWLockShared(&g_decLock);
    return hit;
}
// 0.24.2: the game plays every dialogue line through PlaySpeech(SSpeechParams&) (0.24.1 log: the string version was
// never called). The params record, from that log:
//   +0x00  const char*  subtitle key "&<line id>&" (encounter chatter; null for quest dialogue)
//   +0x08  const char*  speaker name key ("&omar_Name&")
//   +0x28  ttl::string  sound file "<line id>.ogg" (text, length, capacity)
// The hook points those at a random line's id for the length of the call and then puts the game's own pointers back,
// so the game never frees or keeps our text (the engine copies what it needs).
static bool HPlayPar(void* self, void* params)
{
    if (!params) return g_playPar(self, params);
    char snd[128] = "", key[128] = "";
    TtlStr* s = (TtlStr*)((BYTE*)params + 0x28);
    const char** sub = (const char**)params;
    __try { SafeStr(s->text, snd, sizeof(snd)); if (*sub) SafeStr(*sub, key, sizeof(key)); } __except (EXCEPTION_EXECUTE_HANDLER) { return g_playPar(self, params); }
    char id[128];
    strcpy_s(id, snd);
    size_t n = strlen(id);
    if (n > 4 && _stricmp(id + n - 4, ".ogg") == 0) id[n - 4] = 0;
    int k = id[0] ? FindLine(id) : -1;
    if (InterlockedIncrement(&g_logPar) <= 15) Log("Dialogue: PlaySpeech(\"%s\", subtitle \"%s\")%s", snd, key, k >= 0 ? " [a dialogue line]" : "");
    // 0.24.3: PlaySpeech is the lip-sync side (CSpeechMgr: "No morph weights"); swapping it alone changed nothing
    // audible. 0.24.5: swapped again, together with the voice (Remember), and only to lines that have a recorded voice
    // (0.24.2 and 0.24.4 both picked from a list with 608 voiceless lines, the likely cause of the minute of silence).
    if (k < 0) return g_playPar(self, params);
    char pick[80];
    if (!Decide(id, k, pick, sizeof(pick))) return g_playPar(self, params);
    char newSnd[128], newKey[128];
    _snprintf_s(newSnd, sizeof(newSnd), _TRUNCATE, "%s.ogg", pick);
    _snprintf_s(newKey, sizeof(newKey), _TRUNCATE, "&%s&", pick);
    TtlStr oldS = *s;
    const char* oldSub = *sub;
    s->text = newSnd; s->length = (unsigned)strlen(newSnd); s->capacity = s->length;
    bool keyWasLine = key[0] == '&' && _strnicmp(key + 1, id, strlen(id)) == 0;
    if (keyWasLine) *sub = newKey;
    LONG c = InterlockedIncrement(&g_swaps);
    if (c <= 200) Log("Dialogue: %s -> %s (lip-sync%s)", id, pick, keyWasLine ? ", subtitle" : "");
    bool r = false;
    __try { r = g_playPar(self, params); }
    __finally { *s = oldS; *sub = oldSub; }
    return r;
}
// ---------------------------------------------------------------- 0.24.3 research: which sound call plays the voice
// Each watcher calls the game's function first with exactly the same arguments (so floats in xmm registers and stack
// arguments go through untouched), then looks at the name it was given: a ttl::string, or a sound-parameters record
// (its first 16 fields read as strings). A name whose file part is a dialogue line id is logged with the function and
// argument; the first 4 calls of each function are logged anyway, to see the name format.
// The watchers are assembly stubs (sound_stubs.asm) that save every argument register, call SoundInspect, restore them
// and jump to the game's function: a C wrapper can't promise to leave the float arguments in xmm2/xmm3 untouched.
extern "C" void* g_swOrig[10];
void* g_swOrig[10];
extern "C" void SoundStub0(); extern "C" void SoundStub1(); extern "C" void SoundStub2(); extern "C" void SoundStub3(); extern "C" void SoundStub4();
extern "C" void SoundStub5(); extern "C" void SoundStub6(); extern "C" void SoundStub7(); extern "C" void SoundStub8(); extern "C" void SoundStub9();
struct SoundWatch { const char* import; const char* label; int nameArg; bool params; volatile LONG calls, hits; };
static SoundWatch g_sw[] = {
    { "?PlaySound2D@IGSObject@@QEAAHAEBV?$string_base@D@ttl@@_NMMMIMI@Z", "IGSObject::PlaySound2D", 1, false },
    { "?PlaySound3D@IGSObject@@QEAAHAEBV?$string_base@D@ttl@@AEBVvec3@@_NMMMI@Z", "IGSObject::PlaySound3D", 1, false },
    { "?PlaySoundA@IGSObject@@QEBAHAEAUSSoundParameters@@@Z", "IGSObject::PlaySound(params)", 1, true },
    { "?AttachSound@IModelObject@@QEAAHHAEBV?$string_base@D@ttl@@_NMMAEBVvec3@@M@Z", "IModelObject::AttachSound", 2, false },
    { "?AttachSound@IModelObject@@QEAAHHAEAUSSoundParameters@@AEBVvec3@@@Z", "IModelObject::AttachSound(params)", 2, true },
    { "?AttachSound@IControlObject@@QEAAHAEAUSSoundParameters@@AEBVvec3@@@Z", "IControlObject::AttachSound(params)", 1, true },
    { "?AttachSound@IControlObject@@QEAAHAEBV?$string_base@D@ttl@@_NMMAEBVvec3@@MI@Z", "IControlObject::AttachSound", 1, false },
    { "?PlaySound3D@IControlObject@@QEAAHAEAUSSoundParameters@@AEBVvec3@@@Z", "IControlObject::PlaySound3D(params)", 1, true },
    { "?PlaySound3D@IControlObject@@QEAAHAEBV?$string_base@D@ttl@@_NMMAEBVvec3@@M@Z", "IControlObject::PlaySound3D", 1, false },
    { "?PlaySound3DAtPosition@IControlObject@@QEAAHAEAUSSoundParameters@@AEBVvec3@@@Z", "IControlObject::PlaySound3DAtPosition", 1, true },
};
static bool LineInName(const char* s, char* idOut, size_t n)
{
    const char* b = s; for (const char* p = s; *p; ++p) if (*p == '/' || *p == '\\') b = p + 1;
    strncpy_s(idOut, n, b, _TRUNCATE);
    char* dot = strrchr(idOut, '.'); if (dot) *dot = 0;
    return idOut[0] && FindLine(idOut) >= 0;
}
static void Inspect(int w, void* arg)
{
    SoundWatch& s = g_sw[w];
    LONG c = InterlockedIncrement(&s.calls);
    char text[128] = "", id[128] = "", where[16] = "";
    bool hit = false;
    __try {
        if (!s.params) { SafeStr(((TtlStr*)arg)->text, text, sizeof(text)); hit = LineInName(text, id, sizeof(id)); strcpy_s(where, "name"); }
        else for (int i = 0; i < 16 && !hit; ++i) {
            char t[128] = "";
            SafeStr(((const char**)arg)[i], t, sizeof(t));
            if (t[0] && LineInName(t, id, sizeof(id))) { hit = true; strcpy_s(text, t); _snprintf_s(where, sizeof(where), _TRUNCATE, "field +0x%X", i * 8); }
            else if (i == 0 && !text[0]) strcpy_s(text, t);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (hit && InterlockedIncrement(&s.hits) <= 25) Log("Dialogue research: %s got a dialogue line in %s: \"%s\"", s.label, where, text);
    else if (!hit && c <= 4) Log("Dialogue research: %s (call %ld): first name \"%s\"", s.label, c, text);
}
extern "C" void SoundInspect(int w, void* a2, void* a3)
{
    if (w < 0 || w >= (int)ARRAYSIZE(g_sw)) return;
    void* arg = g_sw[w].nameArg == 1 ? a2 : a3;
    if (arg) Inspect(w, arg);
}static void WatchSounds(HMODULE gamedll)
{
    void* hooks[] = { (void*)&SoundStub0, (void*)&SoundStub1, (void*)&SoundStub2, (void*)&SoundStub3, (void*)&SoundStub4,
                      (void*)&SoundStub5, (void*)&SoundStub6, (void*)&SoundStub7, (void*)&SoundStub8, (void*)&SoundStub9 };
    int n = 0;
    for (int i = 0; i < (int)ARRAYSIZE(g_sw); ++i) {
        // the original is stored before the import is swapped, so a stub can never jump through an empty slot
        HMODULE engine = GetModuleHandleW(L"engine_x64_rwdi.dll");
        g_swOrig[i] = engine ? (void*)GetProcAddress(engine, g_sw[i].import) : nullptr;
        if (!g_swOrig[i]) continue;
        void* old = PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", g_sw[i].import, hooks[i]);
        if (old) { g_swOrig[i] = old; ++n; }
    }
    Log("Dialogue research: %d of %d sound functions watched for dialogue lines", n, (int)ARRAYSIZE(g_sw));
}
// ---------------------------------------------------------------- 0.24.4: the voice itself
// 0.24.3's log: no dialogue name reached any of gamedll's sound imports, so the voice is started inside the engine.
// The engine's speech start (+0x2EBE40, behind PlaySpeech) loads the lip-sync data by the record's name and only plays
// the sound itself when the record asks for it. Every engine sound is created through the global sound manager
// ([engine+0xA3EE58]) vtable slot 0x200: (manager, &handle, const char* name, bool, ...), 38 calls in the engine.
// The hook swaps that vtable entry (a data write) for DlgSoundStub (sound_stubs.asm), which keeps every argument as
// it was except the name: when its file part is a dialogue line id, DlgSoundName returns the same path and extension
// with a random line's id instead (same rules as before: voice groups the map can play, same speaker when chosen).
// The 0.24.3 gamedll sound-import watchers stay available as a trace (RandomiserHook\trace_sounds.txt).
extern "C" void DlgSoundStub();
extern "C" void* g_dlgOrig;
void* g_dlgOrig;
static char g_nameRing[64][192];
static volatile LONG g_nameRingAt, g_dlgOther;
extern "C" const char* DlgSoundName(const char* name)
{
    char s[192];
    if (!name) return nullptr;
    SafeStr(name, s, sizeof(s));
    if (!s[0] || s[0] == '(') return nullptr;
    const char* base = s; for (const char* p = s; *p; ++p) if (*p == '/' || *p == '\\') base = p + 1;
    char id[128]; strncpy_s(id, base, _TRUNCATE);
    char* dot = strrchr(id, '.');
    const char* ext = strrchr(base, '.');
    if (dot) *dot = 0;
    int k = id[0] ? FindLine(id) : -1;
    if (k < 0) { if (InterlockedIncrement(&g_dlgOther) <= 6) Log("Dialogue: sound \"%s\" (not a dialogue line)", s); return nullptr; }
    char pick[80];
    if (!Decide(id, k, pick, sizeof(pick))) return nullptr;
    LONG at = InterlockedIncrement(&g_nameRingAt) & 63;
    char* out = g_nameRing[at];   // kept for 64 more lines, in case the engine holds the pointer for a moment
    _snprintf_s(out, sizeof(g_nameRing[0]), _TRUNCATE, "%.*s%s%s", (int)(base - s), s, pick, ext ? ext : "");
    LONG c = InterlockedIncrement(&g_swaps);
    if (c <= 200) Log("Dialogue: voice %s -> %s", s, out);
    return out;
}
// ---------------------------------------------------------------- 0.24.6: conversation and radio subtitles
// The engine shows every subtitle through the level's virtual ILevel::OnShowSubtitle(const ttl::string& text,
// const ttl::string& speaker, int, IModelObject*, unsigned) (engine export; the engine's own one is empty). The game's
// override (LevelDI and the level classes built on it, gamedll+0x476900) builds "speaker: text" (it uses
// &Subtitle_SpeakerSeparator&) for the subtitle UI. Chatter got its subtitle from PlaySpeech's "&id&" key (0.24.5); the
// rest come here. The hook swaps every vtable entry pointing at that function (data writes) for HShowSub, which gives
// the game the picked line's text ("&id&" key, or the bare id) and, when the picked line is someone else's, no
// speaker name (better than the wrong one). Only integer and pointer arguments, so a plain C wrapper is safe.
using ShowSubFn = void (*)(void* self, const TtlStr* text, const TtlStr* speaker, int a, void* obj, unsigned b);
static ShowSubFn g_showSub;
static volatile LONG g_subLog, g_subSwaps;
static void HShowSub(void* self, const TtlStr* text, const TtlStr* speaker, int a, void* obj, unsigned b)
{
    char t[160] = "", sp[96] = "";
    __try { if (text) SafeStr(text->text, t, sizeof(t)); if (speaker) SafeStr(speaker->text, sp, sizeof(sp)); } __except (EXCEPTION_EXECUTE_HANDLER) { t[0] = 0; }
    char id[128]; bool amp = t[0] == '&';
    strncpy_s(id, t + (amp ? 1 : 0), _TRUNCATE);
    size_t n = strlen(id);
    if (amp && n && id[n - 1] == '&') id[--n] = 0;
    int k = (n && !strchr(id, ' ') && !strchr(id, '&')) ? FindLine(id) : -1;
    if (InterlockedIncrement(&g_subLog) <= 12) Log("Dialogue: subtitle \"%s\" (speaker \"%s\", %d, %u)%s", t, sp, a, b, k >= 0 ? " [a dialogue line]" : "");
    char pick[80];
    if (k < 0 || !Decide(id, k, pick, sizeof(pick))) { g_showSub(self, text, speaker, a, obj, b); return; }
    char nt[128];
    _snprintf_s(nt, sizeof(nt), _TRUNCATE, amp ? "&%s&" : "%s", pick);
    TtlStr newText = { nt, (unsigned)strlen(nt), (unsigned)strlen(nt) };
    int pk = FindLine(pick);
    bool sameSpeaker = pk >= 0 && _stricmp(g_lines[pk].speaker, g_lines[k].speaker) == 0;
    static const char kEmpty[1] = "";
    TtlStr noSpeaker = { kEmpty, 0, 0 };
    if (InterlockedIncrement(&g_subSwaps) <= 100) Log("Dialogue: subtitle %s -> %s%s", id, pick, sameSpeaker ? "" : " (speaker name hidden)");
    g_showSub(self, &newText, sameSpeaker || !speaker ? speaker : &noSpeaker, a, obj, b);
}
static void HookSubtitles(HMODULE gamedll)
{
    BYTE* lo = (BYTE*)gamedll;
    auto nt = (IMAGE_NT_HEADERS*)(lo + ((IMAGE_DOS_HEADER*)lo)->e_lfanew);
    static const BYTE kStart[] = { 0x44, 0x89, 0x4C, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08 };
    BYTE* fn = lo + 0x476900;
    if (0x476900 + sizeof(kStart) > nt->OptionalHeader.SizeOfImage || memcmp(fn, kStart, sizeof(kStart)) != 0) { Log("Dialogue: subtitle function not where this version has it; subtitles unchanged"); return; }
    g_showSub = (ShowSubFn)fn;
    int patched = 0;
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec) {
        if (memcmp(sec->Name, ".rdata", 6) != 0) continue;
        void** p = (void**)(lo + sec->VirtualAddress);
        size_t cnt = sec->Misc.VirtualSize / sizeof(void*);
        for (size_t i = 0; i < cnt; ++i) {
            if (p[i] != fn) continue;
            DWORD old;
            if (!VirtualProtect(&p[i], sizeof(void*), PAGE_READWRITE, &old)) continue;
            p[i] = (void*)&HShowSub;
            VirtualProtect(&p[i], sizeof(void*), old, &old);
            ++patched;
        }
    }
    Log("Dialogue: subtitles watched (%d level function tables)", patched);
}
// ---------------------------------------------------------------- 0.24.7: subtitles set straight on the UI
// 0.24.6 log: ILevel::OnShowSubtitle only carries chatter subtitles (already right from PlaySpeech's "&id&" key).
// Conversation and radio subtitles are put on screen by the game some other way, so the hook watches the text the game
// gives the UI: gamedll's imports IUIText::SetText(const ttl::string&) and IUIElementControl::SetText(const ttl::string&,
// int). Any "&<line id>&" key in that text that names a line picked in the last 30 seconds is replaced by the picked
// line's key; nothing else changes. The wide-text versions (SetTextExplicit, already translated text) are watched only
// to log what they're given, in case subtitles arrive that way.
using UiSetTextFn = void (*)(void* self, const TtlStr* s);
using UiSetText2Fn = void (*)(void* self, const TtlStr* s, int i);
struct TtlWStr { const wchar_t* text; unsigned length; unsigned capacity; };
using UiSetTextWFn = void (*)(void* self, const TtlWStr* s);
using UiSetTextW2Fn = void (*)(void* self, const TtlWStr* s, int i);
static UiSetTextFn g_uiSet; static UiSetText2Fn g_uiSet2; static UiSetTextWFn g_uiSetW; static UiSetTextW2Fn g_uiSetW2;
static volatile LONG g_uiLog, g_uiSwaps, g_uiWLog;
// Writes the text with every recently picked "&id&" swapped into out; false when nothing was swapped.
static bool SwapKeys(const char* s, unsigned len, char* out, size_t n)
{
    if (!s || !len || len > 400 || !memchr(s, '&', len)) return false;
    size_t o = 0; bool any = false;
    for (unsigned i = 0; i < len && o + 1 < n; ) {
        if (s[i] == '&') {
            const char* e = (const char*)memchr(s + i + 1, '&', len - i - 1);
            if (e) {
                size_t kl = e - (s + i + 1);
                char pick[80];
                if (kl > 3 && kl < 80 && RecentPick(s + i + 1, kl, pick, sizeof(pick))) {
                    int w = _snprintf_s(out + o, n - o, _TRUNCATE, "&%s&", pick);
                    if (w < 0) return false;
                    o += w; i = (unsigned)(e - s) + 1; any = true;
                    continue;
                }
            }
        }
        out[o++] = s[i++];
    }
    out[o] = 0;
    return any;
}
static bool UiSwap(const TtlStr* s, char* buf, size_t n, TtlStr* ns, const char* via)
{
    bool r = false;
    __try {
        if (!s || !s->text) return false;
        r = SwapKeys(s->text, s->length, buf, n);
        if (!r && InterlockedCompareExchange(&g_uiLog, 0, 0) < 15 && s->length > 2 && s->length < 200 && memchr(s->text, '&', s->length)) {
            char t[200]; SafeStr(s->text, t, sizeof(t));
            // log only keys that look like dialogue lines (helps tell what form subtitles take)
            const char* a = strchr(t, '&'); const char* b = a ? strchr(a + 1, '&') : nullptr;
            if (a && b) { char id[128]; size_t l = min((size_t)(b - a - 1), sizeof(id) - 1); memcpy(id, a + 1, l); id[l] = 0; if (FindLine(id) >= 0 && InterlockedIncrement(&g_uiLog) <= 15) Log("Dialogue: UI text %s \"%s\" (no pick for it)", via, t); }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (r) {
        ns->text = buf; ns->length = (unsigned)strlen(buf); ns->capacity = ns->length;
        if (InterlockedIncrement(&g_uiSwaps) <= 60) { char t[160]; SafeStr(s->text, t, sizeof(t)); Log("Dialogue: UI text %s \"%s\" -> \"%s\"", via, t, buf); }
    }
    return r;
}
static void HUiSet(void* self, const TtlStr* s) { char b[512]; TtlStr ns; if (UiSwap(s, b, sizeof(b), &ns, "IUIText")) s = &ns; g_uiSet(self, s); }
static void HUiSet2(void* self, const TtlStr* s, int i) { char b[512]; TtlStr ns; if (UiSwap(s, b, sizeof(b), &ns, "IUIElementControl")) s = &ns; g_uiSet2(self, s, i); }
static void LogWide(const TtlWStr* s, const char* via)
{
    __try {
        if (s && s->text && s->length > 12 && s->length < 300 && InterlockedIncrement(&g_uiWLog) <= 25) {
            char t[200]; int w = WideCharToMultiByte(CP_UTF8, 0, s->text, (int)min(s->length, 190u), t, sizeof(t) - 1, nullptr, nullptr); t[w > 0 ? w : 0] = 0;
            Log("Dialogue: UI wide text %s \"%s\"", via, t);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void HUiSetW(void* self, const TtlWStr* s) { LogWide(s, "IUIText"); g_uiSetW(self, s); }
static void HUiSetW2(void* self, const TtlWStr* s, int i) { LogWide(s, "IUIElementControl"); g_uiSetW2(self, s, i); }
static void HookUiText(HMODULE gamedll)
{
    g_uiSet = (UiSetTextFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetText@IUIText@@UEAAXAEBV?$string_base@D@ttl@@@Z", (void*)HUiSet);
    g_uiSet2 = (UiSetText2Fn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetText@IUIElementControl@@UEAAXAEBV?$string_base@D@ttl@@H@Z", (void*)HUiSet2);
    g_uiSetW = (UiSetTextWFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetTextExplicit@IUIText@@UEAAXAEBV?$string_base@_W@ttl@@@Z", (void*)HUiSetW);
    g_uiSetW2 = (UiSetTextW2Fn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll", "?SetTextExplicit@IUIElementControl@@UEAAXAEBV?$string_base@_W@ttl@@H@Z", (void*)HUiSetW2);
    Log("Dialogue: UI text watched (%s%s%s%s)", g_uiSet ? "IUIText " : "", g_uiSet2 ? "IUIElementControl " : "", g_uiSetW ? "wide " : "", g_uiSetW2 ? "wide2" : "");
}
// ---------------------------------------------------------------- 0.24.8: the line record itself (like the Apply version)
// The Apply version (0.13 / 2.0) swapped line ids in data/dialogs/*.xml, and voice, lip-sync and subtitle all matched,
// because they all come from the line's id. In game each line is a record (classes DialogSpeechLineDI and da_Speech;
// DialogChoiceDI, the player's reply choices, shares the code but is left alone) whose +0x08 is the id (char*).
// Its vtable slot 2 (gamedll+0x392E50) builds the subtitle key "&" id "&", and slot 3 (+0x393080) the sound name
// id ".ogg"; slot 1 (+0x392E10) sets the id and copies it with the game's own string copy (+0x3936B0).
// The hook swaps slots 2 and 3 in those two vtables (data writes). When either is asked for a line that hasn't been
// asked about in the last 1.5 s (a new play of it), the record gets a random line's id, copied with the game's own
// copy (the old text is left allocated, about 40 bytes a line, so nothing that still holds it can read freed memory).
// While a line plays, repeated calls keep the same pick. PlaySpeech and the voice see the picked id and leave it.
using LineStrFn = void* (*)(void* self, void* out);
using GameStrdupFn = char* (*)(const char* s);
static LineStrFn g_lineSub, g_lineSnd;
static GameStrdupFn g_gameStrdup;
struct RecTouch { void* rec; DWORD last; };
static RecTouch g_touch[64];
static int g_touchAt;
static SRWLOCK g_touchLock = SRWLOCK_INIT;
static volatile LONG g_recLog, g_recSwaps;
static void TouchLine(void* rec, const char* via)
{
    DWORD now = GetTickCount();
    AcquireSRWLockExclusive(&g_touchLock);
    RecTouch* t = nullptr;
    for (int i = 0; i < 64; ++i) if (g_touch[i].rec == rec) { t = &g_touch[i]; break; }
    bool fresh = !t || now - t->last > 1500;
    if (!t) { t = &g_touch[g_touchAt++ & 63]; t->rec = rec; }
    t->last = now;
    ReleaseSRWLockExclusive(&g_touchLock);
    if (!fresh) return;
    char id[96] = "";
    char** idp = (char**)((BYTE*)rec + 8);
    __try { if (*idp) SafeStr(*idp, id, sizeof(id)); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    int k = id[0] ? FindLine(id) : -1;
    if (InterlockedIncrement(&g_recLog) <= 20) Log("Dialogue: line record %p \"%s\" (%s, new play)%s", rec, id, via, k >= 0 ? "" : " [not a recorded voice]");
    if (k < 0) return;
    const char* pick = PickLine(k);
    if (!pick || _stricmp(pick, id) == 0) return;
    char* copy = g_gameStrdup(pick);
    if (!copy) return;
    __try { *idp = copy; } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    RecordPick(id, pick);
    if (InterlockedIncrement(&g_recSwaps) <= 200) Log("Dialogue: line %s -> %s (voice, lip-sync and subtitle)", id, pick);
}
static void* HLineSub(void* self, void* out) { TouchLine(self, "subtitle"); return g_lineSub(self, out); }
static void* HLineSnd(void* self, void* out) { TouchLine(self, "sound"); return g_lineSnd(self, out); }
static void HookLineRecords(HMODULE gamedll)
{
    BYTE* lo = (BYTE*)gamedll;
    auto nt = (IMAGE_NT_HEADERS*)(lo + ((IMAGE_DOS_HEADER*)lo)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < 0x148D488 + 0x20) { Log("Dialogue: line records: game code too small for this version"); return; }
    static const BYTE kSetId[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x8B, 0xFA, 0x48, 0x8B, 0x49, 0x08 };
    static const BYTE kSnd[] = { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x4C, 0x8B, 0x79, 0x08 };
    static const BYTE kSub[] = { 0x48, 0x89, 0x5C, 0x24, 0x20, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x4C, 0x8B, 0x71, 0x08 };
    BYTE* setId = lo + 0x392E10; BYTE* sub = lo + 0x392E50; BYTE* snd = lo + 0x393080;
    if (memcmp(setId, kSetId, sizeof(kSetId)) || memcmp(sub, kSub, sizeof(kSub)) || memcmp(snd, kSnd, sizeof(kSnd))) { Log("Dialogue: line records: code isn't what this version expects; subtitles unchanged"); return; }
    // the game's string copy, called from SetId at +0x392E39 (E8 rel32)
    BYTE* call = lo + 0x392E39;
    if (call[0] != 0xE8) { Log("Dialogue: line records: string copy not found; subtitles unchanged"); return; }
    g_gameStrdup = (GameStrdupFn)(call + 5 + *(int*)(call + 1));
    if ((BYTE*)g_gameStrdup != lo + 0x3936B0) { Log("Dialogue: line records: string copy not where expected; subtitles unchanged"); return; }
    g_lineSub = (LineStrFn)sub; g_lineSnd = (LineStrFn)snd;
    static const DWORD kVts[] = { 0x148D488 /* DialogSpeechLineDI */, 0x148B090 /* da_Speech */ };
    int patched = 0;
    for (DWORD v : kVts) {
        void** vt = (void**)(lo + v);
        if (vt[1] != setId || vt[2] != sub || vt[3] != snd) continue;
        DWORD old;
        if (!VirtualProtect(&vt[2], 16, PAGE_READWRITE, &old)) continue;
        vt[2] = (void*)&HLineSub; vt[3] = (void*)&HLineSnd;
        VirtualProtect(&vt[2], 16, old, &old);
        ++patched;
    }
    Log("Dialogue: line records watched (%d of 2 line classes); each line gets a random id when it starts", patched);
}
static DWORD WINAPI DlgPatchThread(LPVOID)
{
    HMODULE engine = GetModuleHandleW(L"engine_x64_rwdi.dll");
    if (!engine) return 0;
    auto dos = (IMAGE_DOS_HEADER*)engine; auto nt = (IMAGE_NT_HEADERS*)((BYTE*)engine + dos->e_lfanew);
    BYTE* lo = (BYTE*)engine; BYTE* hi = lo + nt->OptionalHeader.SizeOfImage;
    if (0xA3EE58 + 8 > nt->OptionalHeader.SizeOfImage) { Log("Dialogue: engine too small for this version; voices unchanged"); return 0; }
    for (int i = 0; i < 1200; ++i) {   // up to 10 minutes: the sound manager is made when audio starts
        void* mgr = *(void* volatile*)(lo + 0xA3EE58);
        if (mgr) {
            __try {
                void** vt = *(void***)mgr;
                if ((BYTE*)vt < lo || (BYTE*)vt >= hi || (BYTE*)vt[0x200 / 8] < lo || (BYTE*)vt[0x200 / 8] >= hi) { Log("Dialogue: sound manager isn't what this version expects; voices unchanged"); return 0; }
                g_dlgOrig = vt[0x200 / 8];
                DWORD old;
                if (!VirtualProtect(&vt[0x200 / 8], 8, PAGE_READWRITE, &old)) { Log("Dialogue: could not patch the sound manager"); return 0; }
                vt[0x200 / 8] = (void*)&DlgSoundStub;
                VirtualProtect(&vt[0x200 / 8], 8, old, &old);
                Log("Dialogue: sound manager watched (create-sound slot 0x200); voices are swapped as they start");
            } __except (EXCEPTION_EXECUTE_HANDLER) { Log("Dialogue: exception while patching the sound manager; voices unchanged"); }
            return 0;
        }
        Sleep(500);
    }
    Log("Dialogue: the sound manager never appeared; voices unchanged");
    return 0;
}
void InstallDialogueLive()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\dialogue_live.txt", g_gameDir);
    FILE* f = nullptr;
    if (_wfopen_s(&f, sw, L"rb") != 0 || !f) { Log("Dialogue (in game): off"); return; }
    char mode[32] = "", extra[32] = "";
    if (!fgets(mode, sizeof(mode), f)) mode[0] = 0;
    while (fgets(extra, sizeof(extra), f)) { if (_strnicmp(extra, "shared", 6) == 0) g_shared = true; if (_strnicmp(extra, "dlc", 3) == 0) g_dlcAll = true; }
    fclose(f);
    g_same = _strnicmp(mode, "same", 4) == 0;
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\dialogue_lines.txt", g_gameDir);
    if (_wfopen_s(&f, sw, L"rb") != 0 || !f) { Log("Dialogue (in game): no dialogue_lines.txt (press Apply in the menu); off"); return; }
    g_lines = (Line*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Line) * kMaxLines);
    g_hash = (int*)HeapAlloc(GetProcessHeap(), 0, sizeof(int) * kHash);
    if (!g_lines || !g_hash) { fclose(f); Log("Dialogue (in game): out of memory; off"); return; }
    for (int i = 0; i < kHash; ++i) g_hash[i] = -1;
    strcpy_s(g_groupNames[0], "base"); strcpy_s(g_groupNames[1], "int"); g_groupsN = 2;
    char line[256];
    while (g_linesN < kMaxLines && fgets(line, sizeof(line), f)) {
        if (line[0] == '#') continue;
        char grp[32], id[128], spk[64] = "";
        int got = sscanf_s(line, "%31s %127s %63s", grp, (unsigned)sizeof(grp), id, (unsigned)sizeof(id), spk, (unsigned)sizeof(spk));
        if (got < 2 || strlen(id) >= sizeof(Line::id)) continue;
        int g = -1;
        for (int i = 0; i < g_groupsN; ++i) if (_stricmp(g_groupNames[i], grp) == 0) g = i;
        if (g < 0) { if (g_groupsN >= 16) continue; strcpy_s(g_groupNames[g_groupsN], grp); g = g_groupsN++; }
        Line& l = g_lines[g_linesN];
        strcpy_s(l.id, id); l.group = (unsigned char)g;
        if (got == 3) strncpy_s(l.speaker, spk, _TRUNCATE);   // 0.24.5: the list names the speaker (chatter: the person, not the encounter)
        else { size_t u = strcspn(id, "_"); if (u >= sizeof(l.speaker)) u = sizeof(l.speaker) - 1; memcpy(l.speaker, id, u); l.speaker[u] = 0; }
        unsigned h = HashStr(id) & (kHash - 1);
        while (g_hash[h] >= 0) h = (h + 1) & (kHash - 1);
        g_hash[h] = g_linesN++;
    }
    fclose(f);
    if (g_linesN < 100) { Log("Dialogue (in game): only %d lines in dialogue_lines.txt; off", g_linesN); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) { Log("Dialogue (in game): game code not loaded; off"); return; }
    g_playStr = (PlayStrFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll",
        "?PlaySpeech@IModelObject@@QEAA_NAEBV?$string_base@D@ttl@@000MMM_NI@Z", (void*)HPlayStr);
    g_playPar = (PlayParFn)PatchImportPublic(gamedll, "gamedll", "engine_x64_rwdi.dll",
        "?PlaySpeech@IModelObject@@QEAA_NAEAUSSpeechParams@@@Z", (void*)HPlayPar);
    {
        wchar_t tr[MAX_PATH];
        _snwprintf_s(tr, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\trace_sounds.txt", g_gameDir);
        if (GetFileAttributesW(tr) != INVALID_FILE_ATTRIBUTES) WatchSounds(gamedll);
        HookSubtitles(gamedll);
        HookLineRecords(gamedll);
        wchar_t ut[MAX_PATH];
        _snwprintf_s(ut, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\trace_dialogue_ui.txt", g_gameDir);
        if (GetFileAttributesW(ut) != INVALID_FILE_ATTRIBUTES) HookUiText(gamedll);   // 0.24.7 research, now a trace
        HANDLE th = CreateThread(nullptr, 0, DlgPatchThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    }
    Log("Dialogue (in game): on (%s%s): %d lines in %d voice groups; every line rolled when it plays; speech calls watched: %s%s",
        g_same ? "same speaker" : "anyone says anything", g_shared ? (g_dlcAll ? ", base, interior and DLC lines shared in Harran" : ", base and interior lines shared") : "", g_linesN, g_groupsN, g_playStr ? "string" : "-", g_playPar ? " params" : "");
}

void DialogueLiveLevelChange(const char* to)
{
    if (g_swaps) Log("Dialogue (in game): %ld lines swapped before %s", g_swaps, to);
}
