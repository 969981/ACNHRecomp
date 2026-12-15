// DualSense HD haptics: the signal generator and the device matching (hd_haptics.h). No SDL, no hardware.
#include "hd_haptics.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace nx::haptics {

namespace {
constexpr double kTwoPi = 6.283185307179586;

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = char(std::tolower(static_cast<unsigned char>(c)));
    return r;
}
}  // namespace

void band_targets(const Vibration& v, float strength, float amp[2], float freq[2]) {
    const float al = std::max(0.0f, finite_or(v.amp_low, 0.0f)), ah = std::max(0.0f, finite_or(v.amp_high, 0.0f));
    strength = std::clamp(finite_or(strength, 1.0f), 0.0f, 2.0f);
    const float sum = al + ah;
    const float level = std::min(1.0f, sum * Synth::kStrength * strength);
    amp[0] = sum > 0.0f ? level * al / sum : 0.0f;
    amp[1] = sum > 0.0f ? level * ah / sum : 0.0f;
    const float fl = finite_or(v.freq_low, 0.0f), fh = finite_or(v.freq_high, 0.0f);
    freq[0] = fl > 0.0f ? std::clamp(fl, Synth::kLowMin, Synth::kLowMax) : 160.0f;
    freq[1] = fh > 0.0f ? std::clamp(fh, Synth::kHighMin, Synth::kHighMax) : 320.0f;
}

Synth::Synth(int sample_rate)
    : rate_(std::max(8000, sample_rate)), step_(1.0f / (kRampMs * 0.001f * float(std::max(8000, sample_rate)))) {}

void Synth::set(int side, const Vibration& v, uint32_t hold_ms, float strength) {
    if (side < 0 || side >= kSides) return;
    float amp[2], freq[2];
    band_targets(v, strength, amp, freq);
    Side& s = side_[side];
    for (int b = 0; b < 2; b++) {
        s.band[b].target = amp[b];
        // A band that is silent starts at its new frequency; one that plays changes frequency with its phase kept.
        s.band[b].freq = freq[b];
    }
    s.hold = uint32_t(std::min<uint64_t>(uint64_t(hold_ms) * uint64_t(rate_) / 1000u, 10u * uint64_t(rate_)));
}

void Synth::stop() {
    for (Side& s : side_) {
        s.hold = 0;
        for (Band& b : s.band) b.target = 0;
    }
}

bool Synth::idle() const {
    for (const Side& s : side_)
        for (const Band& b : s.band)
            if (b.amp > 0.0f || b.target > 0.0f) return false;
    return true;
}

void Synth::render(float* out, int frames, int channels) {
    if (!out || frames <= 0 || channels <= 0) return;
    std::fill(out, out + size_t(frames) * size_t(channels), 0.0f);
    if (channels < 4) return;  // no haptic channels: never the speaker
    for (int i = 0; i < frames; i++) {
        float* f = out + size_t(i) * size_t(channels);
        for (int sd = 0; sd < kSides; sd++) {
            Side& s = side_[sd];
            if (s.hold > 0 && --s.hold == 0)
                for (Band& b : s.band) b.target = 0;
            float sample = 0;
            for (Band& b : s.band) {
                if (b.amp < b.target) b.amp = std::min(b.target, b.amp + step_);
                else if (b.amp > b.target) b.amp = std::max(b.target, b.amp - step_);
                if (b.amp <= 0.0f) {
                    b.phase = 0;  // the next start is from zero: no step
                    continue;
                }
                sample += b.amp * float(std::sin(b.phase));
                b.phase += kTwoPi * double(b.freq) / double(rate_);
                if (b.phase >= kTwoPi) b.phase -= kTwoPi;
            }
            f[2 + sd] = std::clamp(sample * kCap, -kCap, kCap);
        }
    }
}

bool is_dualsense_name(std::string_view name) {
    const std::string n = lower(name);
    if (n.find("xbox") != std::string::npos) return false;
    return n.find("dualsense") != std::string::npos || n.find("wireless controller") != std::string::npos;
}

int pick_device(const std::vector<AudioDevice>& devices) {
    for (size_t i = 0; i < devices.size(); i++)
        if (devices[i].channels >= 4 && is_dualsense_name(devices[i].name)) return int(i);
    return -1;
}

bool pad_allows(bool is_ps5, Link link) { return is_ps5 && link != Link::Wireless; }

}  // namespace nx::haptics
