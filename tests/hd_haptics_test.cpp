// DualSense HD haptics (runtime/src/hd_haptics.cpp): the signal generator and the device matching, with no hardware.
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include "hd_haptics.h"

using namespace nx::haptics;

namespace {
int g_failures = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            std::fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); \
            g_failures++;                                                 \
        }                                                                 \
    } while (0)

constexpr int kRate = 48000, kCh = 4;

std::vector<float> run(Synth& s, int frames, int channels = kCh) {
    std::vector<float> out(size_t(frames) * size_t(channels), 123.0f);
    s.render(out.data(), frames, channels);
    return out;
}
float peak(const std::vector<float>& b, int ch, int from = 0, int channels = kCh) {
    float p = 0;
    for (size_t i = size_t(from) * channels + ch; i < b.size(); i += channels) p = std::max(p, std::fabs(b[i]));
    return p;
}
float max_step(const std::vector<float>& b, int ch) {
    float m = 0;
    for (size_t i = kCh + ch; i < b.size(); i += kCh) m = std::max(m, std::fabs(b[i] - b[i - kCh]));
    return m;
}
int crossings(const std::vector<float>& b, int ch, int from) {
    int n = 0;
    for (size_t i = size_t(from + 1) * kCh + ch; i < b.size(); i += kCh) n += (b[i - kCh] < 0) != (b[i] < 0);
    return n;
}
}  // namespace

int main() {
    // Nothing set: silence on every channel (the buffer's old contents are overwritten).
    {
        Synth s(kRate);
        auto b = run(s, 1024);
        for (float v : b) CHECK(v == 0.0f);
        CHECK(s.idle());
    }
    // Channel placement: the left side on channel 3 (index 2) only, the right on 4; the speaker's two stay silent.
    {
        Synth s(kRate);
        s.set(0, {0.2f, 160, 0, 320}, 1000);
        auto b = run(s, 4800);
        CHECK(peak(b, 2) > 0.1f);
        CHECK(peak(b, 3) == 0.0f && peak(b, 0) == 0.0f && peak(b, 1) == 0.0f);
        Synth r(kRate);
        r.set(1, {0, 160, 0.2f, 320}, 1000);
        b = run(r, 4800);
        CHECK(peak(b, 3) > 0.1f && peak(b, 2) == 0.0f && peak(b, 0) == 0.0f);
    }
    // Fewer than 4 channels: silence (never into the speaker).
    {
        Synth s(kRate);
        s.set(0, {0.5f, 160, 0.5f, 320}, 1000);
        auto b = run(s, 4800, 2);
        for (float v : b) CHECK(v == 0.0f);
    }
    // Frequency: 160 Hz on the low band is 320 zero crossings a second, 1000 Hz on the high band 2000.
    for (float f : {160.0f, 1000.0f}) {
        Synth s(kRate);
        const bool high = f > 640;
        s.set(0, high ? Vibration{0, 160, 0.2f, f} : Vibration{0.2f, f, 0, 320}, 2000);
        auto b = run(s, kRate + 960);
        const int n = crossings(b, 2, 960);  // after the ramp
        CHECK(std::abs(n - int(2 * f)) <= 2);
        if (std::abs(n - int(2 * f)) > 2) std::fprintf(stderr, "  %g Hz: %d crossings\n", double(f), n);
    }
    // A frequency out of its band is clamped; a bad one is the band's resting frequency.
    {
        float amp[2], freq[2];
        band_targets({0.1f, 5.0f, 0.1f, 5000.0f}, 1.0f, amp, freq);
        CHECK(freq[0] == Synth::kLowMin && freq[1] == Synth::kHighMax);
        band_targets({0.1f, std::numeric_limits<float>::quiet_NaN(), 0.1f, 0.0f}, 1.0f, amp, freq);
        CHECK(freq[0] == 160.0f && freq[1] == 320.0f);
    }
    // Amplitude scaling: twice the amplitude, twice the peak (below the cap); strength scales too.
    {
        Synth a(kRate), b2(kRate), c(kRate);
        a.set(0, {0.1f, 200, 0, 320}, 1000);
        b2.set(0, {0.2f, 200, 0, 320}, 1000);
        c.set(0, {0.1f, 200, 0, 320}, 1000, 2.0f);
        const float pa = peak(run(a, 4800), 2, 960), pb = peak(run(b2, 4800), 2, 960), pc = peak(run(c, 4800), 2, 960);
        CHECK(std::fabs(pb / pa - 2.0f) < 0.02f);
        CHECK(std::fabs(pc / pa - 2.0f) < 0.02f);
        CHECK(std::fabs(pa - 0.1f * Synth::kStrength * Synth::kCap) < 0.01f);
    }
    // The cap: huge, infinite or not-a-number amplitudes never make a sample louder than kCap, nor a bad one.
    {
        const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
        for (Vibration v : {Vibration{50, 160, 50, 320}, Vibration{inf, 160, 1, 320}, Vibration{nan, nan, nan, nan},
                            Vibration{-3, 160, -3, 320}}) {
            Synth s(kRate);
            s.set(0, v, 1000, 2.0f);
            s.set(1, v, 1000, 1e9f);
            auto b = run(s, 9600);
            for (float x : b) CHECK(std::isfinite(x) && std::fabs(x) <= Synth::kCap + 1e-6f);
        }
        float amp[2], freq[2];
        band_targets({-3, 160, -3, 320}, 1.0f, amp, freq);
        CHECK(amp[0] == 0.0f && amp[1] == 0.0f);
    }
    // No clicks: from silence to full and back, no sample moves further than a full-level 1300 Hz sine can in one
    // sample (2 pi f / rate) plus the ramp's step.
    {
        Synth s(kRate);
        s.set(0, {1, 640, 1, 1300}, 50);  // full level, then it fades out by itself after 50 ms
        auto b = run(s, 9600);
        const float bound = Synth::kCap * (2.0f * 3.14159265f * 1300.0f / kRate + 2.0f / (Synth::kRampMs * 48.0f)) * 1.05f;
        CHECK(max_step(b, 2) <= bound);
        CHECK(b[2] == 0.0f);  // the first sample: no step from silence
        // Held 50 ms, faded in 4 ms: silent from 54 ms on.
        CHECK(peak(b, 2, 54 * 48 + 2) == 0.0f);
        CHECK(s.idle());
    }
    // A change of frequency while playing keeps the phase: no click either.
    {
        Synth s(kRate);
        s.set(0, {0.4f, 100, 0, 320}, 1000);
        auto a = run(s, 2400);
        s.set(0, {0.4f, 600, 0, 320}, 1000);
        auto b = run(s, 2400);
        a.insert(a.end(), b.begin(), b.end());
        CHECK(max_step(a, 2) <= Synth::kCap * 0.4f * Synth::kStrength * (2.0f * 3.14159265f * 600.0f / kRate) * 1.05f +
                                     1e-4f);
    }
    // stop(): both sides fade out within the ramp.
    {
        Synth s(kRate);
        s.set(0, {0.3f, 160, 0.3f, 320}, 5000);
        s.set(1, {0.3f, 160, 0.3f, 320}, 5000);
        run(s, 4800);
        s.stop();
        auto b = run(s, 480);
        CHECK(peak(b, 2, 200) == 0.0f && peak(b, 3, 200) == 0.0f);
        CHECK(s.idle());
    }
    // Device names.
    CHECK(is_dualsense_name("DualSense Wireless Controller"));
    CHECK(is_dualsense_name("DualSense Edge Wireless Controller"));
    CHECK(is_dualsense_name("Speakers (DualSense Wireless Controller)"));
    CHECK(is_dualsense_name("Speakers (Wireless Controller)"));
    CHECK(is_dualsense_name("DualSense wireless controller (PS5) Analog Surround 4.0"));
    CHECK(!is_dualsense_name("Xbox Wireless Controller"));
    CHECK(!is_dualsense_name("Speakers (Realtek(R) Audio)"));
    CHECK(!is_dualsense_name(""));
    // The pick: a DualSense with 4 channels; a 2-channel one (a DualShock 4, or a stereo profile) is not.
    CHECK(pick_device({}) == -1);
    CHECK(pick_device({{1, "Speakers (Realtek(R) Audio)", 8}, {2, "Speakers (Wireless Controller)", 2}}) == -1);
    CHECK(pick_device({{1, "Speakers (Realtek(R) Audio)", 8}, {2, "Wireless Controller", 2},
                       {3, "Speakers (DualSense Wireless Controller)", 4}}) == 2);
    CHECK(pick_device({{5, "DualSense Wireless Controller", 0}}) == -1);  // format not known: not used
    // The controller: a DualSense not on Bluetooth.
    CHECK(pad_allows(true, Link::Wired));
    CHECK(pad_allows(true, Link::Unknown));
    CHECK(!pad_allows(true, Link::Wireless));
    CHECK(!pad_allows(false, Link::Wired));

    if (g_failures) {
        std::fprintf(stderr, "hd_haptics_test: %d failures\n", g_failures);
        return 1;
    }
    std::printf("hd_haptics_test: ok\n");
    return 0;
}
