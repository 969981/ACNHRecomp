// Which device the player used last, keyboard or controller, for the button icons (glyphs.cpp). The desktop samplers
// (platform_sdl/linux/mac.cpp) fold each input sample in.
#pragma once

#include <cstdint>

namespace nx {

enum class InputDevice : uint8_t { None, Keyboard, Pad };

// Only a new press counts: a button, a bound key or a mouse button going down, a stick leaving its deadzone. Held ones never switch,
// so a stick resting just past its deadzone does not take the icons back from the keyboard.
class LastDevice {
public:
    // pad_buttons: the controller's buttons; pad_stick: one of its sticks is out of its deadzone; keys: a key bound
    // to the game or a mouse button is held.
    InputDevice update(uint64_t pad_buttons, bool pad_stick, bool keys) {
        if ((pad_buttons & ~buttons_) || (pad_stick && !stick_)) device_ = InputDevice::Pad;
        if (keys && !keys_) device_ = InputDevice::Keyboard;
        buttons_ = pad_buttons, stick_ = pad_stick, keys_ = keys;
        return device_;
    }
    InputDevice device() const { return device_; }

private:
    InputDevice device_ = InputDevice::None;
    uint64_t buttons_ = 0;
    bool stick_ = false, keys_ = false;
};

}  // namespace nx
