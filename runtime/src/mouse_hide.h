// The mouse pointer hidden over the window while a controller is played (input.hide_mouse), shown again as soon as the
// mouse moves or clicks. Used by the SDL hosts' sample_input, on the main thread (SDL's cursor calls want it).
#pragma once

#include <SDL3/SDL_mouse.h>

#include "platform.h"

namespace nx::plat {

// What of a controller is pressed or pushed now: its buttons (bits 0..23), and bits 32, 33 for its sticks out of their
// dead zone. Read before the keyboard adds to the PadState: its keys do not hide the pointer.
inline uint64_t pad_held(const PadState& p) {
    return (p.buttons & 0xFFFFFF) | uint64_t(p.lx || p.ly) << 32 | uint64_t(p.rx || p.ry) << 33;
}

// `held`: pad_held of the controllers, together. Only a new press or push hides the pointer, so a stick held (or one
// that drifts past the dead zone) does not take it away again while the mouse is used.
inline void hide_mouse_for_pad(bool enabled, uint64_t held, float mx, float my, SDL_MouseButtonFlags mb) {
    static bool hidden = false;
    static uint64_t last_held = 0;
    static float last_x = mx, last_y = my;
    const bool pressed = held & ~last_held, mouse = mx != last_x || my != last_y || mb;
    last_held = held, last_x = mx, last_y = my;
    const bool hide = enabled && !mouse && (hidden || pressed);
    if (hide == hidden) return;
    hidden = hide;
    if (hide) SDL_HideCursor();
    else SDL_ShowCursor();
}

}  // namespace nx::plat
