// 0.17.1: text colours the game code sets while it runs, for the rainbow / custom UI colours (RandomiserHook\ui_text.txt).
//
// ui_colours.pak (tools\make_ui_colours.ps1) recolours the colour values in the interface files. The inventory's text
// stayed grey anyway (user, 25 Nov, twice): its item names and stats are coloured by the game code at run time
// through the engine's IUIText / IUIElementControl::SetTextColor (5 overloads, imported by gamedll), e.g. from the
// item's tier (Color_White = 0 in data/enums/item_color.def; the RGB values are in the code).
// With ui_text.txt the hook swaps those imports in gamedll and changes white and grey text (not black, not coloured
// text, so tier colours keep their meaning):
//   rainbow          each text element gets its own rainbow colour (from its address, so it keeps it)
//   text #rrggbb     the custom "White and grey text" colour, keeping each text's own brightness
// Colours are 0..1 floats (vec3/vec4 or r,g,b,a).
#include "hook.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using V3Fn  = void (*)(void* self, const float* v);
using V4IFn = void (*)(void* self, const float* v, int i);
using FFn   = void (*)(void* self, float r, float g, float b, float a);

static V3Fn  g_t3, g_t4, g_c3;   // IUIText(vec3), IUIText(vec4), IUIElementControl(vec3)
static V4IFn g_c4;               // IUIElementControl(vec4, int)
static FFn   g_tf;               // IUIText(r, g, b, a)
static bool  g_rainbow;
static float g_pickH, g_pickS, g_pickV;
static volatile LONG g_changed;

static void Hsv(float r, float g, float b, float& h, float& s, float& v)
{
    float mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b), d = mx - mn;
    v = mx; s = mx > 0 ? d / mx : 0; h = 0;
    if (d > 0) { if (mx == r) { h = 60 * ((g - b) / d); if (h < 0) h += 360; } else if (mx == g) h = 60 * ((b - r) / d + 2); else h = 60 * ((r - g) / d + 4); }
}
static void Rgb(float h, float s, float v, float* out)
{
    int i = (int)(h / 60) % 6; float f = h / 60 - (int)(h / 60);
    float p = v * (1 - s), q = v * (1 - s * f), u = v * (1 - s * (1 - f));
    float r, g, b;
    switch (i) { case 0: r = v; g = u; b = p; break; case 1: r = q; g = v; b = p; break; case 2: r = p; g = v; b = u; break;
                 case 3: r = p; g = q; b = v; break; case 4: r = u; g = p; b = v; break; default: r = v; g = p; b = q; }
    out[0] = r; out[1] = g; out[2] = b;
}
// Changes rgb[0..2] in place when it is white or grey text; returns true if changed.
static bool Recolour(void* self, float* rgb)
{
    float h, s, v;
    Hsv(rgb[0], rgb[1], rgb[2], h, s, v);
    if (v < 0.25f || v > 1.01f || s >= 0.15f) return false;   // black, out of range, or already coloured
    if (g_rainbow) {
        unsigned x = (unsigned)(((ULONG_PTR)self >> 4) * 2654435761u);
        float hue = (float)((x >> 16) % 12) * 30.0f, sat = 0.7f, val = v >= 0.5f ? (v > 0.85f ? v : 0.85f) : 0.6f;
        if (hue >= 200 && hue <= 290) { sat = 0.55f; if (val < 0.9f && v >= 0.5f) val = 0.9f; }   // deep blue text is hard to read
        Rgb(hue, sat, val, rgb);
    } else {
        float val = v * g_pickV; float floor = v >= 0.5f ? 0.5f : 0.3f;
        if (val < floor) val = floor; if (val > 1) val = 1;
        Rgb(g_pickH, g_pickS, val, rgb);
    }
    if (InterlockedIncrement(&g_changed) == 1) Log("UI text: the first text colour set by the game code was changed");
    return true;
}

static void HT3(void* self, const float* v) { if (v) { float c[3] = { v[0], v[1], v[2] }; if (Recolour(self, c)) { g_t3(self, c); return; } } g_t3(self, v); }
static void HT4(void* self, const float* v) { if (v) { float c[4] = { v[0], v[1], v[2], v[3] }; if (Recolour(self, c)) { g_t4(self, c); return; } } g_t4(self, v); }
static void HC3(void* self, const float* v) { if (v) { float c[3] = { v[0], v[1], v[2] }; if (Recolour(self, c)) { g_c3(self, c); return; } } g_c3(self, v); }
static void HC4(void* self, const float* v, int i) { if (v) { float c[4] = { v[0], v[1], v[2], v[3] }; if (Recolour(self, c)) { g_c4(self, c, i); return; } } g_c4(self, v, i); }
static void HTF(void* self, float r, float g, float b, float a) { float c[3] = { r, g, b }; Recolour(self, c); g_tf(self, c[0], c[1], c[2], a); }

void InstallUiText()
{
    wchar_t sw[MAX_PATH];
    _snwprintf_s(sw, MAX_PATH, _TRUNCATE, L"%sRandomiserHook\\ui_text.txt", g_gameDir);
    FILE* f = nullptr;
    if (_wfopen_s(&f, sw, L"rb") != 0 || !f) { Log("UI text: off"); return; }
    char line[128] = "";
    if (!fgets(line, sizeof(line), f)) line[0] = 0;
    fclose(f);
    unsigned rgb = 0;
    if (_strnicmp(line, "rainbow", 7) == 0) g_rainbow = true;
    else if (sscanf_s(line, "text #%6x", &rgb) == 1) {
        Hsv(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, g_pickH, g_pickS, g_pickV);
    } else { Log("UI text: ui_text.txt says neither \"rainbow\" nor \"text #rrggbb\"; left off"); return; }
    HMODULE gamedll = GetModuleHandleW(L"gamedll_x64_rwdi.dll");
    if (!gamedll) { Log("UI text: game code not loaded; left off"); return; }
    const char* E = "engine_x64_rwdi.dll";
    g_t3 = (V3Fn)PatchImportPublic(gamedll, "gamedll", E, "?SetTextColor@IUIText@@QEAAXAEBVvec3@@@Z", (void*)HT3);
    g_t4 = (V3Fn)PatchImportPublic(gamedll, "gamedll", E, "?SetTextColor@IUIText@@QEAAXAEBVvec4@@@Z", (void*)HT4);
    g_tf = (FFn)PatchImportPublic(gamedll, "gamedll", E, "?SetTextColor@IUIText@@QEAAXMMMM@Z", (void*)HTF);
    g_c3 = (V3Fn)PatchImportPublic(gamedll, "gamedll", E, "?SetTextColor@IUIElementControl@@QEAAXAEBVvec3@@@Z", (void*)HC3);
    g_c4 = (V4IFn)PatchImportPublic(gamedll, "gamedll", E, "?SetTextColor@IUIElementControl@@QEAAXAEBVvec4@@H@Z", (void*)HC4);
    int n = !!g_t3 + !!g_t4 + !!g_tf + !!g_c3 + !!g_c4;
    Log("UI text: %s for text the game code colours (%d of 5 text colour calls watched)", g_rainbow ? "rainbow" : "custom text colour", n);
}
