// Buttons pressed on a panel of the app's own, the second screen's (android/java/.../SecondScreen.java,
// platform_android_second_screen.cpp): each is held while its finger is down, and for at least kMinHoldNs after it went
// down, so a tap shorter than a frame still reaches the game, which reads the controller once a frame (at 20 fps too).
// Apart from Android so the desktop tests can run it (tests/second_screen_test.cpp).
#pragma once

#include <cstdint>
#include <mutex>

namespace nx::plat {

class HeldButtons {
public:
    static constexpr int kSlots = 8;
    static constexpr uint64_t kMinHoldNs = 100'000'000;

    // `bit`: a pad button (platform.h); `now`: monotonic nanoseconds. A press of a bit already down starts its hold again.
    void press(uint64_t bit, uint64_t now) {
        if (!bit) return;
        std::lock_guard lk(lock_);
        Slot* s = find(bit);
        if (!s) s = find(0);
        if (!s) return;  // more buttons down at once than slots: the extra ones are not pressed
        s->bit = bit, s->down = true, s->since = now;
    }

    void release(uint64_t bit) {
        std::lock_guard lk(lock_);
        if (Slot* s = bit ? find(bit) : nullptr) s->down = false;
    }

    // The buttons held now; a released one whose least hold is over frees its slot.
    uint64_t mask(uint64_t now) {
        std::lock_guard lk(lock_);
        uint64_t m = 0;
        for (Slot& s : slots_) {
            if (!s.bit) continue;
            if (s.down || now - s.since < kMinHoldNs) m |= s.bit;
            else s = Slot{};
        }
        return m;
    }

    // Nothing held any more, not even for its least hold (the app went to the background, the panel went away).
    void clear() {
        std::lock_guard lk(lock_);
        for (Slot& s : slots_) s = Slot{};
    }

private:
    struct Slot {
        uint64_t bit = 0;  // 0: free
        bool down = false;
        uint64_t since = 0;
    };
    Slot* find(uint64_t bit) {
        for (Slot& s : slots_)
            if (s.bit == bit) return &s;
        return nullptr;
    }
    std::mutex lock_;
    Slot slots_[kSlots];
};

}  // namespace nx::plat
