// glyph_font.cpp: ACNH's Font/ScalableFont.sarc.zs with the button icons of its ParkExt font redrawn for a controller
// style or the keyboard, in C++ so that every game folder gets them (the launcher's preparation has no Python): the
// pad shapes are those of tools/make_button_glyphs.py, which documents where the icons come from.
//
// Every variant of ParkExt made here shares one layout (icon_layout): the same tables at the same offsets, every
// table but glyf and hmtx byte for byte, every glyph at the same offset. The game's font engine copies most tables
// when it loads the font and keeps pointers into the rest, so a variant can replace the loaded one while the game
// runs (acnh/font_swap.cpp).
#pragma once

#include <array>
#include <memory>
#include <string>

namespace nx {

// A key the keyboard icons show: its name in the player's keyboard layout (SDL_GetKeyName) and its US name
// (SDL_GetScancodeName), shown when the label font cannot draw the first. Empty: not bound.
struct KeyName {
    std::string shown, us;
};
// In platform_sdl.cpp's kKeyNames order: move up/down/left/right, camera up/down/left/right, A B X Y L R ZL ZR + -,
// d-pad up/down/left/right.
using KeyNames = std::array<KeyName, 22>;

// The game's ParkExt with room for every variant: each icon glyph's slot and the limits shared by all of them.
struct IconLayout;
// Read once from the game's Font/ScalableFont.sarc.zs; null, with *error set, when its fonts cannot be read.
std::shared_ptr<const IconLayout> icon_layout(const std::string& sarc_zs, std::string* error);
// One variant of ParkExt (TrueType) in that layout. style: switch, xbox, playstation, playstation5 or keyboard; layout (input.layout):
// console or xbox, ignored for the keyboard; keys: the keyboard's. Empty, with *error set, on a bad argument.
std::string icon_font(const IconLayout& layout, const std::string& style, const std::string& face_layout,
                      const KeyNames* keys, std::string* error);
// The font the game loads at boot: its own icons in the shared layout's tables, no bigger than its own ParkExt (the
// game's font heap has no room for a variant). Each variant can then take its place (acnh/font_swap.cpp). Empty, with
// *error set, when it would be bigger.
std::string icon_base(const IconLayout& layout, std::string* error);
// The game's archive with ParkExt replaced by `ttf` (icon_base's); empty when it cannot be written.
std::string icon_archive(const IconLayout& layout, const std::string& ttf);

}  // namespace nx
