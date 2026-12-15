// glyphs.cpp: the button icon font to show now, for acnh/font_swap.cpp.
#pragma once

#include <cstdint>
#include <string>

namespace nx {

// A variant of ParkExt (TrueType bytes, alive until exit) and its number, which changes with the variant; null and
// 0 before the game opened its fonts or when the icons cannot be drawn.
struct IconFont {
    const std::string* ttf = nullptr;
    uint64_t id = 0;
};
// The variant wanted now (controls.glyphs, the last device, input.layout, the key bindings), once it is drawn: one
// still being drawn keeps the previous answer. Cheap, for every frame.
IconFont icon_font_wanted();
// The variant served when the game opened its fonts (what its engines loaded).
IconFont icon_font_at_boot();

}  // namespace nx
