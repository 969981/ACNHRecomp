// Which controller drives player 1 on Windows, where one does, and which ones players 2 to 4 (platform_sdl.cpp). No
// SDL calls here: tests/pad_choice_test.cpp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <vector>

namespace nx::plat {

// The first of SDL's list, as long as it is connected, unless another one's button is pressed and it does not react:
// it is one that gives no input (a receiver, another program's virtual controller, an interface of the controller that
// stays silent). The one in use is passed on at once; only the change takes kTogether.
//
// - Buttons already down when a controller connects do not count until they are pressed again, nor do triggers make a
//   controller take over (some rest half way), but they show that the one in use reacts.
// - Two that react to the same press, within kTogether of each other, are copies of one controller (the real one and
//   DS4Windows' virtual one, say): the first in SDL's list is the one in use. Each such press (up to 5) also makes the
//   other copy's next press alone not count: a button the remapping leaves out.
// - While the one in use has a button down that changed in the last kBusy, it is being played with; one that stays
//   down longer may be stuck.
class PadChoice {
public:
    struct Pad {
        uint32_t id = 0;
        uint64_t buttons = 0;                      // without the triggers
        int left_trigger = 0, right_trigger = 0;  // 0..32767
    };

    // Each sample: the open controllers in SDL's order. The id of the one in use, 0: none.
    uint32_t choose(const std::vector<Pad>& pads, uint64_t now_ms) {
        std::vector<Known> known;
        for (const Pad& p : pads) {
            const auto old = std::find_if(known_.begin(), known_.end(), [&](const Known& k) { return k.id == p.id; });
            Known k = old != known_.end() ? *old : Known{};
            uint64_t down = p.buttons;
            if (p.left_trigger > (k.down & kLeftTrigger ? kTriggerUp : kTriggerDown)) down |= kLeftTrigger;
            if (p.right_trigger > (k.down & kRightTrigger ? kTriggerUp : kTriggerDown)) down |= kRightTrigger;
            if (old == known_.end()) {
                k.id = p.id;
            } else if (down != k.down) {
                k.changed = now_ms;
                const uint64_t pressed = down & ~k.down;
                if (pressed) k.pressed = now_ms, k.any = true;
                if ((pressed & ~(kLeftTrigger | kRightTrigger)) && !k.waits) k.waits = true, k.since = now_ms;
            }
            k.down = down;
            known.push_back(k);
        }
        known_ = std::move(known);
        auto used = find(used_);
        if (used == known_.end()) {
            used = known_.begin();
            used_ = used != known_.end() ? used->id : 0;
            for (Known& k : known_) k.waits = false, k.together = 0;
            return used_;
        }
        used->waits = false;
        for (auto k = known_.begin(); k != known_.end(); ++k) {
            if (!k->waits) continue;
            if (used->any && used->pressed + kTogether >= k->since && used->pressed <= k->since + kTogether) {
                k->waits = false;
                k->together = std::min(k->together + 1, 5);
                if (k < used) return use(*used, *k);
            } else if (now_ms - k->since > kTogether) {
                k->waits = false;
                const bool busy = (used->down & ~(kLeftTrigger | kRightTrigger)) && now_ms - used->changed < kBusy;
                if (busy) continue;
                if (k->together) k->together--;
                else return use(*used, *k);
            }
        }
        return used_;
    }

private:
    static constexpr uint64_t kTogether = 50, kBusy = 2000;  // ms
    static constexpr int kTriggerDown = 12000, kTriggerUp = 6000;
    static constexpr uint64_t kLeftTrigger = 1ull << 62, kRightTrigger = 1ull << 63;
    struct Known {
        uint32_t id = 0;
        uint64_t down = 0, pressed = 0, changed = 0;  // what is down, when something was pressed and changed
        bool any = false;                             // something was pressed
        bool waits = false;                           // a press at `since` the one in use has not reacted to yet
        uint64_t since = 0;
        int together = 0;  // presses together with the one in use
    };

    std::vector<Known>::iterator find(uint32_t id) {
        return std::find_if(known_.begin(), known_.end(), [&](const Known& k) { return k.id == id; });
    }
    uint32_t use(Known& used, Known& next) {
        used.together = next.together, next.together = 0;
        for (Known& k : known_) k.waits = false;
        return used_ = next.id;
    }

    std::vector<Known> known_;
    uint32_t used_ = 0;
};

// Party Play on Windows: players 2 to 4, one more controller each, joining as on the console (and as on macOS and
// Linux): a controller that is no one's yet joins as the next free player when one of its buttons is pressed. Player 1
// is PadChoice's, given only the controllers no other player has. Windows shows some controllers twice or more (a
// remapper's virtual one beside the real one, Steam Input), and has some that never react (receivers), so:
// - Nobody joins until player 1's controller has reacted to a press: till then, a press picks player 1 (PadChoice).
//   Once it has, player 1 keeps it until it disconnects: another controller's press is another player's.
// - A press within kTogether of one on a player's controller is that controller's copy's: it does not join, and (as
//   in PadChoice) the copy's next press alone does not count either, up to 5. Two that press together and belong to no
//   one: the first in SDL's list joins, the other is its copy.
// - Buttons already down when a controller connects, and the triggers, do not join.
// A player keeps their controller until it disconnects; the others keep theirs.
class PartySeats {
public:
    static constexpr int kSeats = 4;  // platform.h kMaxPlayers

    // Each sample, before PadChoice: the open controllers in SDL's order and player 1's (0: none).
    void update(const std::vector<PadChoice::Pad>& pads, uint32_t player1, uint64_t now_ms) {
        std::vector<Known> known;
        for (const PadChoice::Pad& p : pads) {
            const auto old = std::find_if(known_.begin(), known_.end(), [&](const Known& k) { return k.id == p.id; });
            Known k = old != known_.end() ? *old : Known{p.id, p.buttons};
            const uint64_t pressed = p.buttons & ~k.down;
            if (old != known_.end() && pressed) {
                k.pressed = now_ms, k.any = true;
                if (!k.waits && !seated(k.id) && k.id != player1) k.waits = true, k.since = now_ms;
            }
            k.down = p.buttons;
            known.push_back(k);
        }
        known_ = std::move(known);
        for (uint32_t& s : seats_)  // disconnected, or player 1's now
            if (s && (s == player1 || find(s) == known_.end())) s = 0;
        const auto p1 = find(player1);
        for (Known& k : known_) {
            if (!k.waits || now_ms - k.since <= kTogether) continue;
            k.waits = false;
            if (k.id == player1 || seated(k.id) || p1 == known_.end() || !p1->any) continue;
            bool copy = together(*p1, k.since);
            for (uint32_t s : seats_)
                if (s) copy |= together(*find(s), k.since);
            if (copy) {
                k.together = std::min(k.together + 1, 5);
                continue;
            }
            if (k.together) {
                k.together--;
                continue;
            }
            for (int seat = 1; seat < kSeats; seat++)
                if (!seats_[seat]) {
                    seats_[seat] = k.id;
                    break;
                }
        }
    }

    // What PadChoice picks player 1 from: the controllers no other player has; only player 1's once it has reacted.
    std::vector<PadChoice::Pad> for_player1(const std::vector<PadChoice::Pad>& pads, uint32_t player1) {
        const auto p1 = find(player1);
        const bool kept = p1 != known_.end() && p1->any;
        std::vector<PadChoice::Pad> out;
        for (const PadChoice::Pad& p : pads)
            if (kept ? p.id == player1 : !seated(p.id)) out.push_back(p);
        return out;
    }

    // The controller of player `seat` + 1 (1..3; 0: none) and whether a controller is player 2's to 4's.
    uint32_t seat(int seat) const { return seat > 0 && seat < kSeats ? seats_[seat] : 0; }
    bool seated(uint32_t id) const {
        return id && std::find(std::begin(seats_), std::end(seats_), id) != std::end(seats_);
    }
    void clear() { std::fill(std::begin(seats_), std::end(seats_), 0u); }

private:
    static constexpr uint64_t kTogether = 50;  // ms, as PadChoice
    struct Known {
        uint32_t id = 0;
        uint64_t down = 0;  // what is down (without the triggers)
        uint64_t pressed = 0, since = 0;
        bool any = false, waits = false;
        int together = 0;
    };
    static bool together(const Known& k, uint64_t at) {
        return k.any && (k.pressed > at ? k.pressed - at : at - k.pressed) <= kTogether;
    }
    std::vector<Known>::iterator find(uint32_t id) {
        return std::find_if(known_.begin(), known_.end(), [&](const Known& k) { return k.id == id; });
    }

    std::vector<Known> known_;
    uint32_t seats_[kSeats] = {};  // [0] unused: player 1 is PadChoice's
};

}  // namespace nx::plat
