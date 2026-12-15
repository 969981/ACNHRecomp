// The second screen's buttons (runtime/src/second_screen_buttons.h): held while down, and at least a moment after a
// quick tap, so the game, which reads the controller once a frame, sees every tap.
#include <cstdio>

#include "second_screen_buttons.h"

namespace {
int failed = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    failed++;
    std::fprintf(stderr, "FAILED: %s\n", what);
}
constexpr uint64_t kMs = 1'000'000, kX = 1ull << 2, kPlus = 1ull << 10, kGear = 1ull << 63;
}  // namespace

int main() {
    using nx::plat::HeldButtons;
    HeldButtons h;
    check(h.mask(0) == 0, "nothing held at first");

    // A tap of 10 ms: held for the least hold, then let go.
    h.press(kX, 1000 * kMs);
    h.release(kX);
    check(h.mask(1010 * kMs) == kX, "a quick tap is held a moment");
    check(h.mask(1099 * kMs) == kX, "still held just before the least hold ends");
    check(h.mask(1100 * kMs) == 0, "let go once the least hold is over");
    check(h.mask(1200 * kMs) == 0, "and stays let go");

    // Held long: down until released, then let go at once.
    h.press(kPlus, 2000 * kMs);
    check(h.mask(2500 * kMs) == kPlus, "held while the finger is down");
    h.release(kPlus);
    check(h.mask(2500 * kMs) == 0, "let go at once after a long press");

    // Two at once, one of them the settings gear (bit 63).
    h.press(kX, 3000 * kMs);
    h.press(kGear, 3001 * kMs);
    check(h.mask(3050 * kMs) == (kX | kGear), "two held together");
    h.release(kX);
    check(h.mask(3200 * kMs) == kGear, "one let go, the other held");
    h.release(kGear);
    check(h.mask(3200 * kMs) == 0, "both let go");

    // A press again while held starts its least hold again; a release of a button never pressed does nothing.
    h.press(kX, 4000 * kMs);
    h.press(kX, 4050 * kMs);
    h.release(kX);
    h.release(kPlus);
    check(h.mask(4120 * kMs) == kX, "a second press starts the least hold again");
    check(h.mask(4150 * kMs) == 0, "and it ends 100 ms after it");

    // clear(): nothing held, not even what is down or within its least hold.
    h.press(kX, 5000 * kMs);
    h.press(kPlus, 5000 * kMs);
    h.release(kPlus);
    h.clear();
    check(h.mask(5001 * kMs) == 0, "clear lets everything go");

    // More buttons down than slots: the extra ones are not pressed, the others still are.
    for (int i = 0; i < HeldButtons::kSlots + 2; i++) h.press(1ull << i, 6000 * kMs);
    const uint64_t all = h.mask(6001 * kMs);
    check(all == (1ull << HeldButtons::kSlots) - 1, "as many as there are slots");
    h.press(0, 6000 * kMs);
    check(h.mask(6001 * kMs) == all, "a zero bit presses nothing");

    if (failed) return 1;
    std::puts("second_screen: ok");
    return 0;
}
