// The last input device rule (runtime/src/input_device.h). Exit code 0: every case passed.
#include <cstdio>

#include "input_device.h"

using nx::InputDevice;
using nx::LastDevice;

namespace {

int g_failed = 0;
void expect(bool ok, const char* what, int line) {
    if (!ok) std::printf("FAIL line %d: %s\n", line, what), g_failed++;
}
#define EXPECT(x) expect((x), #x, __LINE__)

constexpr uint64_t kA = 1, kB = 2;

}  // namespace

int main() {
    {
        LastDevice d;
        EXPECT(d.update(0, false, false) == InputDevice::None);
        EXPECT(d.update(0, false, true) == InputDevice::Keyboard);    // a key press
        EXPECT(d.update(kA, false, true) == InputDevice::Pad);        // a new pad press wins over a held key
        EXPECT(d.update(kA, false, false) == InputDevice::Pad);       // released key: no change
        EXPECT(d.update(kA, false, true) == InputDevice::Keyboard);   // a held pad button does not take it back
        EXPECT(d.update(kA | kB, false, true) == InputDevice::Pad);   // another pad button does
    }
    {
        LastDevice d;
        d.update(0, false, true);
        EXPECT(d.update(0, false, false) == InputDevice::Keyboard);
        EXPECT(d.update(0, true, false) == InputDevice::Pad);         // a stick out of its deadzone
        EXPECT(d.update(0, true, true) == InputDevice::Keyboard);     // key pressed while the stick is held out
        EXPECT(d.update(0, true, true) == InputDevice::Keyboard);     // the stick resting out never switches back
        EXPECT(d.update(0, false, true) == InputDevice::Keyboard);
        EXPECT(d.update(0, true, true) == InputDevice::Pad);          // it leaves the deadzone again
    }
    {
        LastDevice d;  // flicker: a stick hovering at the deadzone while typing
        d.update(0, false, true);
        int switches = 0;
        InputDevice last = d.device();
        for (int i = 0; i < 100; i++) {
            InputDevice now = d.update(0, false, true);
            switches += now != last;
            last = now;
        }
        EXPECT(switches == 0);
    }
    std::printf(g_failed ? "%d failed\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
