// glyph_font.cpp: ACNH's Font/ScalableFont.sarc.zs with the button icons of its ParkExt font redrawn for a controller
// style, in C++ so that every game folder gets them (the launcher's preparation has no Python): the same shapes as
// tools/make_button_glyphs.py, which documents where the icons come from.
#pragma once

#include <string>

namespace nx {

// The archive with ParkExt's icons redrawn for style (xbox, playstation, switch) and input.layout (console, xbox);
// empty, with *error set, when the archive or its fonts cannot be read.
std::string button_glyph_archive(const std::string& sarc_zs, const std::string& style, const std::string& layout,
                                 std::string* error);

}  // namespace nx
