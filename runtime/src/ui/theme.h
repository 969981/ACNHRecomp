// The Animal Crossing look shared by the settings screen (ui.cpp, settings.cpp) and the launcher (launcher/):
// ImGui colours and rounded shapes, the menu fonts and the small vector icons.
//
// Sizes are "design pixels" for a 1280x720 window times a scale (theme_scale), so a screen reads the same on a 13"
// laptop, a 4K monitor or a portrait phone. docs/UI_DESIGN.md is the design every menu follows: its colours, type,
// parts, states and sizes; a new menu or control is built from it.
#pragma once

#include <string>
#include <vector>

#include "imgui.h"

namespace nx::ui {

struct ThemeFonts {
    ImFont* body = nullptr;   // 20 design pixels
    ImFont* title = nullptr;  // 30 design pixels
    ImFont* icons = nullptr;  // the embedded icon font (theme_set_embedded_icons), 56 design pixels; else nullptr
};

// Fonts compiled into the program (the launcher's Fredoka and Nunito), used in place of the system's for the body or the
// title; the system's cover and CJK fonts are still merged under them. Call before theme_build_fonts.
void theme_set_embedded_fonts(const void* body, int body_size, const void* title, int title_size);
// An icon font compiled into the program (the launcher's Lucide), built as ThemeFonts::icons over the private-use
// area. Call before theme_build_fonts.
void theme_set_embedded_icons(const void* data, int size);

// Design 1280x720: the shorter side decides (a portrait window is laid out on its width).
float theme_scale(float width, float height);

// Rebuilds ImGui's font atlas at `scale` for ui_language() (a CJK font merged in for ja/ko/zh). `user_font` is a
// .ttf tried before the system's ("" = none). The renderer backend must recreate its font texture afterwards.
ThemeFonts theme_build_fonts(float scale, const std::string& user_font);

// ImGui's own widgets and windows in Project Dodo's colours (the kTheme* below); every size times `scale`.
void theme_apply_style(float scale);

// Project Dodo's colours, from its emblem (tools/make_emblem.py): the dodo's dark green tile, its cream and its coral.
// The header band, tabs and key guides are dodo green; the page is cream; coral is the one action that matters and the
// lit row. Ink is a deep green (never black); leaf green says done or on, lagoon teal marks progress, bell orange
// warnings and brick red errors, quitting and deleting.
constexpr ImU32 kThemeHeader = IM_COL32(20, 69, 61, 255), kThemeHeaderSoft = IM_COL32(43, 99, 88, 255);  // #14453D
constexpr ImU32 kThemeCream = IM_COL32(255, 243, 220, 255);                                              // #FFF3DC
constexpr ImU32 kThemeAccent = IM_COL32(255, 122, 92, 255), kThemeAccentPale = IM_COL32(255, 225, 212, 255);  // #FF7A5C
constexpr ImU32 kThemeInk = IM_COL32(29, 59, 53, 255), kThemeInkSoft = IM_COL32(92, 122, 114, 255);
constexpr ImU32 kThemeSand = IM_COL32(255, 243, 220, 255), kThemeSandDeep = IM_COL32(234, 219, 190, 255);
constexpr ImU32 kThemeBoard = IM_COL32(255, 250, 239, 255);
constexpr ImU32 kThemeLeaf = IM_COL32(120, 195, 106, 255), kThemeLeafDeep = IM_COL32(62, 140, 80, 255);
constexpr ImU32 kThemeLeafPale = IM_COL32(227, 243, 220, 255);
constexpr ImU32 kThemeLagoon = IM_COL32(78, 182, 165, 255), kThemeLagoonDeep = IM_COL32(31, 122, 106, 255);
constexpr ImU32 kThemeSun = kThemeAccent, kThemeSunDeep = IM_COL32(214, 88, 60, 255);  // the one action: coral
constexpr ImU32 kThemeBell = IM_COL32(240, 164, 58, 255), kThemeCoral = IM_COL32(206, 72, 64, 255);  // errors: brick
constexpr ImU32 kThemeDim = IM_COL32(196, 200, 186, 255);  // a switch that is off, a slider's empty part

ImU32 theme_shade(ImU32 c, float k);         // k < 1 darker, k > 1 lighter (toward white), alpha kept
ImU32 theme_mix(ImU32 a, ImU32 b, float t);  // a..b
ImU32 theme_ink_on(ImU32 face);              // bark on a light face, paper on a dark one

// The two-lobed leaf, the Importer's emblem, centred at c and `size` tall, turned by `turn` radians.
void theme_leaf(ImDrawList* dl, ImVec2 c, float size, float turn);
// The Project Dodo emblem (the app's icon, tools/make_emblem.py), `size` square with its margin, centred at c.
void theme_emblem(ImDrawList* dl, ImVec2 c, float size);
// The board's stitched edge: a dashed rounded rectangle (dashes and gaps of 6 design pixels).
void theme_stitch(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float scale);
// A row of short dashes `w` wide at p: the Importer's divider.
void theme_dashes(ImDrawList* dl, ImVec2 p, float w, float scale);
// A face with a lip under it; `lift` (hovered) raises it off the lip, `down` (pressed) sinks it onto it.
void theme_lip(ImDrawList* dl, ImVec2 p, ImVec2 size, float lip, float rounding, ImU32 face, ImU32 lip_col, ImU32 border,
               float border_w, bool down, float lift = 0);
// The last item's hover eased in and out (about 0.1 s), with the pointing hand while hovered.
float theme_hover(bool clickable = true);
// The last item has keyboard or controller focus (not a mouse click's).
bool theme_nav_focused();
// The Importer's pill button with a lip: `face` kThemeBoard (quiet paper), kThemeSun (the one action that matters),
// kThemeCoral (quit, delete) or any colour. size.x: 0 the text's width, < 0 the rest of the line; its height is the
// frame height. Navigable and disabled like ImGui::Button.
bool theme_button(const char* label, ImVec2 size = ImVec2(0, 0), ImU32 face = kThemeBoard);

ImU32 theme_rgb(int r, int g, int b, int a = 255);

enum ThemeIcon {
    kIconLeaf, kIconScreen, kIconNote, kIconController, kIconHouse, kIconInfo,  // the settings pages
    kIconFolder, kIconKey, kIconBox, kIconPlus, kIconCheck, kIconCross, kIconPlay, kIconGear, kIconGlobe,
    kIconWarning, kIconText, kIconUp, kIconDown, kIconTrash,
    kIconSpeaker, kIconSpeakerOff,  // Audio: a group's volume, muted
};

// An icon at centre c with radius r: Lucide's glyph with the embedded icon font (theme_set_embedded_icons), else a
// drawn line icon. Play is always the drawn, filled triangle.
void theme_icon(ImDrawList* dl, int icon, ImVec2 c, float r, ImU32 col);

// ---- Project Dodo's screen (docs/UI_DESIGN.md) -------------------------------------------------------------------
// One card: a dodo-green header band with the emblem, the name and the page tabs, a cream page of rows in one column,
// key guides and the lit row's explanation in the footer. Based on the Horizons fork's F1 and launcher redesign
// (ProjectHorizons/Horizons 6799542 by Rafa, MIT): its row, focus, switch and key-guide mechanics, in Dodo's own shapes
// and colours.

// The header band from a to b: dodo green with a cream line along its bottom edge.
void theme_header(ImDrawList* dl, ImVec2 a, ImVec2 b, float scale);
// The emblem, "Project Dodo" in cream and, with `tagline`, "New Horizons Recomp" under it, centred on left_cy's y.
// Returns the width it takes.
float theme_brand(ImDrawList* dl, ImVec2 left_cy, float scale, ImFont* title, ImFont* body, bool tagline);
float theme_brand_width(float scale, ImFont* title, ImFont* body, bool tagline);
// The page tabs on the header: a pill per page with its icon, the open one cream with its name, the others icons only;
// the shoulder keys' caps (l, r) at the ends. `right_cy`: the strip's right end and its centre height. Returns the page
// clicked (a tab, or the one before or after for a cap), else -1. Without l and r (nullptr) nothing is clickable: the
// setup's steps, done ones with a check.
int theme_tabs(ImVec2 right_cy, int count, int selected, const int* icons, const char* name, const char* l,
               const char* r, float scale, ImFont* font);
float theme_tabs_width(int count, const char* name, const char* l, const char* r, float scale, ImFont* font);
// The lit row's bar: pale coral, a coral tab at its left.
void theme_focus_bar(ImDrawList* dl, ImVec2 a, ImVec2 b, float scale);
// A section heading's rule `w` wide at p: a short coral stroke, then a thin sand line.
void theme_rule(ImDrawList* dl, ImVec2 p, float w, float scale);
// A keyboard or controller is driving: the focused item is the lit one, not the one under the pointer (ImGui's rule,
// until the mouse moves or clicks).
bool theme_nav_driving();
// Left / right on a focused value: -1, 1 or 0 from the arrow keys or, with `pad`, the d-pad and left stick.
int theme_value_step(bool pad = true);
// An on/off switch at the right of a..b, centred on its height: dodo green with the cream knob at the right when on,
// pale grey when off, eased per item (call it right after the switch's item).
void theme_switch(ImDrawList* dl, ImVec2 a, ImVec2 b, bool on, float scale);
float theme_switch_width(float scale);
// A row's value right-aligned in `width` from p, centred in `h`; with `arrows` (the row lit) chevrons either side.
// Returns -1 or 1 while the pointer is over a chevron, else 0.
int theme_value(ImVec2 p, float width, float h, const char* text, ImU32 col, bool arrows, float scale);
// A value's list: a cream panel under its row, its top right corner at `anchor`, the current choice marked with a
// coral dot, the one hovered or focused on the focus bar. Draws popup `id` when open. Returns the choice picked, else
// -1. `inside`: called in the popup after the choices (touch scrolling).
int theme_choice_list(const char* id, ImVec2 anchor, const std::vector<std::string>& labels, int current, float scale,
                      void (*inside)() = nullptr);
// A key guide: a dodo-green pill with the key in a cream cap ("" for none) and what it does. `right_cy`: its right
// end and centre height. Returns whether it was clicked; *width its width. `nav`: it joins keyboard navigation.
bool theme_key_guide(const char* key, const char* label, ImVec2 right_cy, float scale, float* width = nullptr,
                     bool nav = false);
float theme_key_guide_width(const char* key, const char* label, float scale);

}  // namespace nx::ui
