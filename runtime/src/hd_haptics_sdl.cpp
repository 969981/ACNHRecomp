// DualSense HD haptics on the desktop hosts (hd_haptics.h): the DualSense's USB audio device opened with SDL3, the
// signal generator in its callback. Android (no SDL): a stub, SDL rumble's place is the host's own vibration there.
#include "hd_haptics.h"

#include <algorithm>
#include <atomic>
#include <mutex>

#include <nx/runtime.h>

#include "config.h"
#include "platform.h"

#if !defined(__ANDROID__)
#include <SDL3/SDL.h>
#endif

namespace nx::haptics {

namespace {
constexpr uint32_t kHoldMs = 60;  // as svc_hid.cpp's rumble: the game repeats its values while they last
constexpr int kRate = 48000;      // the DualSense's USB audio rate

struct Options {
    bool on = false;
    float strength = 1.0f;
};
Options options() {
    static std::mutex m;
    static Options o;
    static uint64_t gen = ~0ull;
    std::lock_guard lk(m);
    if (uint64_t g = config_generation(); g != gen) {
        gen = g;
        o.on = config_get_bool("input.rumble", true) && config_get_bool("input.hd_haptics", false);
        o.strength = float(std::clamp(config_get_int("input.hd_haptics_strength", 100), 10, 200)) / 100.0f;
    }
    return o;
}

std::mutex g_lock;  // g_synth: the game's thread (set) and the audio callback (render)
Synth g_synth(kRate);
std::atomic<bool> g_open{false};
}  // namespace

bool enabled() { return options().on; }

void set_vibration(uint32_t device, const Vibration& v) {
    const Options o = options();
    if (!o.on || !g_open.load(std::memory_order_acquire)) return;
    std::lock_guard lk(g_lock);
    // The game's left Joy-Con to the left actuator, the right one to the right; a device of both (a Pro Controller's
    // combined handle, or an unknown one) to both.
    if (device == 0 || device >= 2) g_synth.set(0, v, kHoldMs, o.strength);
    if (device == 1 || device >= 2) g_synth.set(1, v, kHoldMs, o.strength);
}

#if !defined(__ANDROID__)

namespace {
// Main thread only.
SDL_AudioStream* g_stream = nullptr;
SDL_AudioDeviceID g_device = 0;
uint64_t g_next_try = 0, g_next_check = 0;
bool g_said_none = false;

void SDLCALL fill(void*, SDL_AudioStream* stream, int additional, int) {
    constexpr int kChunk = 256, kChannels = 4;
    float buf[kChunk * kChannels];
    int frames = additional / int(sizeof(float) * kChannels);
    while (frames > 0) {
        const int n = std::min(frames, kChunk);
        {
            std::lock_guard lk(g_lock);
            g_synth.render(buf, n, kChannels);
        }
        if (!SDL_PutAudioStreamData(stream, buf, n * int(sizeof(float)) * kChannels)) return;
        frames -= n;
    }
}

void close_stream(const char* why) {
    if (!g_stream) return;
    g_open.store(false, std::memory_order_release);
    SDL_DestroyAudioStream(g_stream);  // stops the callback first
    g_stream = nullptr, g_device = 0;
    {
        std::lock_guard lk(g_lock);
        g_synth = Synth(kRate);
    }
    nx::log("haptics: DualSense audio closed (%s); SDL rumble again", why);
}

std::vector<AudioDevice> playback_devices() {
    std::vector<AudioDevice> list;
    int count = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
    if (!ids) return list;
    for (int i = 0; i < count; i++) {
        AudioDevice d;
        d.id = ids[i];
        const char* name = SDL_GetAudioDeviceName(ids[i]);
        d.name = name ? name : "";
        SDL_AudioSpec spec{};
        int frames = 0;
        if (SDL_GetAudioDeviceFormat(ids[i], &spec, &frames)) d.channels = spec.channels;
        list.push_back(std::move(d));
    }
    SDL_free(ids);
    return list;
}

bool still_there(SDL_AudioDeviceID id) {
    int count = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
    bool found = false;
    for (int i = 0; ids && i < count; i++) found |= ids[i] == id;
    SDL_free(ids);
    return found;
}

bool open_stream() {
    const std::vector<AudioDevice> list = playback_devices();
    const int i = pick_device(list);
    if (i < 0) {
        if (!g_said_none) {
            g_said_none = true;
            nx::log("haptics: no DualSense audio device with 4 channels (USB only); SDL rumble");
            for (const AudioDevice& d : list)
                if (is_dualsense_name(d.name)) nx::log("haptics:   %s: %d channels", d.name.c_str(), d.channels);
        }
        return false;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 4, kRate};
    SDL_AudioStream* s = SDL_OpenAudioDeviceStream(list[size_t(i)].id, &spec, fill, nullptr);
    if (!s) {
        nx::log("haptics: %s did not open: %s", list[size_t(i)].name.c_str(), SDL_GetError());
        return false;
    }
    {
        std::lock_guard lk(g_lock);
        g_synth = Synth(kRate);
    }
    g_stream = s, g_device = list[size_t(i)].id, g_said_none = false;
    g_open.store(true, std::memory_order_release);
    if (!SDL_ResumeAudioStreamDevice(s)) {
        close_stream(SDL_GetError());
        return false;
    }
    nx::log("haptics: HD haptics on %s (4 channels, 3-4 the actuators)", list[size_t(i)].name.c_str());
    return true;
}
}  // namespace

bool take_rumble(SDL_Gamepad* pad) {
    if (!enabled() || !pad) {
        close_stream(!pad ? "no controller" : "turned off");
        return false;
    }
    const bool ps5 = SDL_GetGamepadType(pad) == SDL_GAMEPAD_TYPE_PS5;
    const SDL_JoystickConnectionState state = SDL_GetGamepadConnectionState(pad);
    const Link link = state == SDL_JOYSTICK_CONNECTION_WIRED      ? Link::Wired
                      : state == SDL_JOYSTICK_CONNECTION_WIRELESS ? Link::Wireless
                                                                  : Link::Unknown;
    if (!pad_allows(ps5, link)) {
        close_stream("not a wired DualSense");
        return false;
    }
    const uint64_t now = plat::monotonic_ns();
    if (g_stream && now >= g_next_check) {
        g_next_check = now + 2'000'000'000ull;
        if (!still_there(g_device)) close_stream("the device went away");
    }
    if (!g_stream) {
        // The audio device can come a second or two after the controller: tried again every 2 s.
        if (now < g_next_try) return false;
        g_next_try = now + 2'000'000'000ull;
        if (!open_stream()) return false;
        SDL_RumbleGamepad(pad, 0, 0, 0);  // the HID rumble stopped: not both at once
    }
    return true;
}

#else

bool take_rumble(SDL_Gamepad*) { return false; }

#endif

}  // namespace nx::haptics
