// The wait for the play report thread, looking every millisecond instead of every half second. GrowUp, the daily
// update that runs as a save loads (before the title, and again as the island loads), files a play report for each
// batch of what it goes through and waits until the play report thread has handed it to nn::prepo (main+3e26e50, called
// with a 5 s limit from main+250d7b4 and others). The game's wait sleeps half a second each time it finds a report
// still queued, so a report handed on within a millisecond costs 0.5 s: 17 of them before the title (8.5 s of the
// boot) and 2 as the island loads. This is the same wait with a 1 ms sleep.
#include <chrono>
#include <cstdint>
#include <thread>

#include <nx/guest.h>
#include <nx/runtime.h>

#include "acnh_types.h"
#include "mods.h"

namespace nx {

namespace {

constexpr uint64_t kWait = 0x3e26e50;           // bool (PlayReportMgr*, int ms; < 0: no limit)
constexpr uint64_t kTickFrequency = 0x59e7888;  // int64, the game's copy of the system tick frequency
constexpr uint64_t kSave = 0x73617665;          // 'save', the message that hands the queued reports on
constexpr uint32_t kWaiting = 0x10;
uint64_t g_main = 0;

// sead::Thread's sendMessage (vtable 0x18): (thread, message, 1: try, do not block). On a copy of the context: the
// wait's own callee-saved registers and stack stay as they are.
void send_message(CPU& c, acnh::PlayReportThread* thread, uint64_t message) {
    CPU saved = c;
    c.x[0] = reinterpret_cast<uint64_t>(thread), c.x[1] = message, c.x[2] = 1;
    call(c, (*as<const uint64_t*>(c.x[0]))[3]);
    c = saved;
}

// main+3e26e50 as the game has it, but for the length of the sleep (main+3e26f00: half the tick frequency)
void wait(CPU& c, uint64_t, Fn, int) {
    auto* mgr = as<acnh::PlayReportMgr>(c.x[0]);
    const int32_t limit_ms = int32_t(c.x[1]);
    __atomic_fetch_or(&mgr->flags, kWaiting, __ATOMIC_SEQ_CST);
    mgr->wait_from = int64_t(system_tick());
    const int64_t frequency = *as<int64_t>(g_main + kTickFrequency);
    c.x[0] = 1;
    for (acnh::PlayReportThread* thread; (thread = mgr->thread) != nullptr;) {
        if (!(__atomic_load_n(&thread->flags, __ATOMIC_ACQUIRE) & 1)) return;
        if (limit_ms >= 0 && frequency) {
            const int64_t ticks = int64_t(system_tick()) - mgr->wait_from;
            if (ticks / frequency * 1000 + ticks % frequency * 1000 / frequency > limit_ms) {
                __atomic_fetch_and(&mgr->flags, ~kWaiting, __ATOMIC_SEQ_CST);
                c.x[0] = 0;
                return;
            }
        }
        if (thread->written - __atomic_load_n(&thread->taken, __ATOMIC_ACQUIRE) < 1) send_message(c, thread, kSave);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

}  // namespace

void play_report_wait_install(uint64_t main) {  // game.cpp, 3.0.3 only
    g_main = main;
    if (!set_detour(main + kWait, wait, 0)) log("acnh: no play report wait at main+%llx", (unsigned long long)kWait);
}

}  // namespace nx
