// DualSense HD haptics (#143): the game's HD rumble played on a DualSense's voice coils, as sound.
//
// Wired (USB), a DualSense is also a 4-channel USB audio device: channels 1-2 are its speaker / headphone jack, 3-4
// drive its left and right voice-coil actuators. The game's vibration values (per Joy-Con side: a low band and a high
// band, each an amplitude and a frequency; nn::hid::VibrationValue) become sine waves at those frequencies on channels
// 3-4. Over Bluetooth there is no audio device (Sony's audio-over-HID path is not used here): SDL's rumble as before.
//
// Off by default (input.hd_haptics). SDL rumble stays the fallback: setting off, no DualSense audio device with 4
// channels, a controller that is not a wired DualSense, or the audio device failing or going away.
//
// This header has the parts that need no hardware (tests/hd_haptics_test.cpp): the signal generator and the device
// matching. hd_haptics_sdl.cpp opens the device on the desktop hosts.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Gamepad;

namespace nx::haptics {

// One side's vibration, as the game sends it (nn::hid::VibrationValue): amplitudes 0..1, frequencies in Hz.
struct Vibration {
    float amp_low = 0, freq_low = 160, amp_high = 0, freq_high = 320;
};

// The signal generator: two actuators (0 left, 1 right), each the sum of two sines (the low and the high band).
// Not thread-safe: the caller locks around set() and render().
class Synth {
public:
    static constexpr int kSides = 2;
    static constexpr float kCap = 0.8f;        // no sample is ever louder than this (the safety cap)
    static constexpr float kRampMs = 4.0f;     // the time a band takes from 0 to full and back: no clicks
    static constexpr float kStrength = 2.0f;   // the game's amplitudes are low (svc_hid.cpp's rumble uses 3x)
    // The Switch's HD rumble bands (low 40-626 Hz, high 80-1252 Hz), with a little room.
    static constexpr float kLowMin = 40, kLowMax = 640, kHighMin = 80, kHighMax = 1300;

    explicit Synth(int sample_rate = 48000);

    // A side's new vibration, played for `hold_ms` unless another comes first (the game sends them all the time
    // while something vibrates; when it stops sending, the side fades out). `strength`: the player's scale, 0..2.
    void set(int side, const Vibration& v, uint32_t hold_ms, float strength = 1.0f);
    // Both sides fade out now.
    void stop();
    // `frames` interleaved frames of `channels` floats. The haptic sides go to channels 3 and 4 (indexes 2 and 3);
    // every other channel, the speaker's, is silence. Fewer than 4 channels: all silence (never the speaker).
    void render(float* out, int frames, int channels);
    // Nothing is playing or fading.
    bool idle() const;

private:
    struct Band {
        double phase = 0;     // radians
        float freq = 0;       // Hz, now
        float amp = 0;        // now (moves toward target by at most `step_` per sample)
        float target = 0;
    };
    struct Side {
        Band band[2];         // low, high
        uint32_t hold = 0;    // frames left before it fades out
    };
    int rate_;
    float step_;
    Side side_[kSides];
};

// The target of a vibration's bands: amplitudes summed and scaled, the share of each band kept, the sum at most 1;
// frequencies clamped into their band (a bad one, 0 or not a number, the band's resting frequency, 160 or 320 Hz).
void band_targets(const Vibration& v, float strength, float amp[2], float freq[2]);

// ---- device matching ----

struct AudioDevice {
    uint32_t id = 0;
    std::string name;
    int channels = 0;  // the device's own format; 0 not known
};

// A DualSense's audio device by its name: "DualSense Wireless Controller", "DualSense Edge Wireless Controller",
// Windows' "Speakers (DualSense Wireless Controller)", PipeWire's "DualSense wireless controller (PS5) ...", and
// "Wireless Controller" alone (Windows names it so too). Not a DualShock 4 (also "Wireless Controller", but with 2
// channels: excluded by pick_device) nor an Xbox pad.
bool is_dualsense_name(std::string_view name);

// The device to play on: the first DualSense with 4 channels or more; -1 none. A DualSense whose device shows only 2
// channels (an audio profile without the rear pair) is skipped: SDL would mix channels 3-4 into the speaker.
int pick_device(const std::vector<AudioDevice>& devices);

enum class Link { Unknown, Wired, Wireless };

// Player 1's controller can take the haptics: a DualSense (SDL's PS5 type) that is not on Bluetooth.
bool pad_allows(bool is_ps5, Link link);

// ---- the backend (hd_haptics_sdl.cpp; a stub where there is no SDL) ----

bool enabled();  // input.hd_haptics (and input.rumble) on
// From the game's thread: a vibration of the game for a side (0 left, 1 right, 2 both).
void set_vibration(uint32_t device, const Vibration& v);
// On the main thread, from a host's rumble: true when the haptics play it (the caller sends no SDL rumble); opens the
// device when needed (every 2 s at most), closes it when it is no longer wanted.
bool take_rumble(SDL_Gamepad* pad);

}  // namespace nx::haptics
