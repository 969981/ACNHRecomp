// Animal Crossing: New Horizons (01006F8002326000): what the shared runtime needs to know about the game.
// Any version builds (games/acnh/versions.txt, docs/VERSIONS.md); the addresses below are 3.0.2's (3.0.3 shares the
// Phive guard's). The hooks only run in a build recompiled with a hook list that has them, and what runs without a
// hook is applied only when main is a known build.
// The game draws through NVN; what we know about it is in docs/ACNH.md.
#include <atomic>
#include <cstring>
#include <string_view>

#include <nx/game.h>
#include <nx/guest.h>
#include <nx/runtime.h>

#include "acnh_types.h"
#include "budget.h"
#include "modkit_libs.h"
#include "mods.h"

namespace nx {

void resource_sizes_install(const LoadedModule& main);  // resource_sizes.cpp
void play_report_wait_install(uint64_t main);  // play_report_wait.cpp
void font_swap_install(uint64_t main);         // font_swap.cpp
void audio_mute_install(uint64_t main);        // audio_mute.cpp
void smaa_install(uint64_t main);              // smaa.cpp

const game::Info game::kInfo = {"acnh", "Animal Crossing: New Horizons", 0x01006F8002326000ull,
                                "io.github.acnhrecomp", "private/acnh",
                                0 /* main.npdm: no system resource */,
                                // guiTouchManager::update (main+31c3b50) moves every touch 15 up: the UI then hits
                                // what the mouse points at.
                                15};

namespace {

uint64_t main_base() {
    const LoadedModule* m = module_at(find_symbol("nnMain"));
    return m ? m->base : 0;
}

// The known build whose budget table is in place (read before widen_budgets changes it), or null.
const BudgetTable* budget_build() {
    static const BudgetTable* found = [] {
        const LoadedModule* m = module_at(find_symbol("nnMain"));
        if (!m) return static_cast<const BudgetTable*>(nullptr);
        uint64_t base = m->base;
        for (const BudgetTable& b : kBudgetTables) {
            if (b.offset + sizeof b.values > m->size) continue;  // a smaller main (1.0.0 ends before 3.0.2's table)
            bool same = std::memcmp(as<void>(base + b.offset), b.values, sizeof b.values) == 0;
            if (same && b.code_at) same = ld<uint32_t>(base + b.code_at) == b.code_word;
            if (same) return &b;
        }
        return static_cast<const BudgetTable*>(nullptr);
    }();
    return found;
}

void widen_budgets(const BudgetTable& b) {
    auto* table = as<uint64_t>(main_base() + b.offset);
    const BudgetValues v = budget_values(b);
    table[0] = v.sys;
    if (b.scene_extra) {
        table[4] = v.scene;
        log("acnh %s: cScene budget %#llx -> %#llx (from cOthers)", b.version,
            (unsigned long long)b.values[4], (unsigned long long)v.scene);
    }
    table[5] = v.others;
    log("acnh %s: cSys budget %#llx -> %#llx (from cOthers)", b.version, (unsigned long long)b.values[0],
        (unsigned long long)v.sys);
}

}  // namespace

// The job workers (sead threads made by the factory at main+6c5b20, vtable main+4816770) register with Havok on a
// message (calc_, main+6d6514): if the Phive singleton exists (main+5a05378), they call its system's thread setup
// ([[[g]+8]+8]->vtable[0x20]) and keep the answer at this+0x18c (-1 until then, so the next message retries). The
// main thread publishes the singleton (main+3dfc120, in main+3dfc044) and only then builds the system (g->init,
// main+3dfc2a8: the 32 MB PhiveSystemHeap and Havok's memory router, ~3 ms here) and stores it at g+8. A worker
// that wakes in between loaded g+8 = null and faulted on address 8 (1 run in ~12, while the Nook Inc. scene loads).
// The wakeups come from the job queue (TrySendMessageQueue at main+3e42c08: the main thread and the workers wake
// idle workers); on the console the workers own cores 1 and 2 and a stale wakeup is handled within microseconds, here
// a host thread under load is woken milliseconds late and lands in that window. Hooked on the null check
// (cbz x8 at main+6d659c, x8 = g): a half-built singleton counts as no singleton, as the game's own physics step
// already does (main+3e01a98 tests g+8).
static void phive_half_built(CPU& c) {
    if (c.x[8] && !as<acnh::Phive>(c.x[8])->system) {
        c.x[8] = 0;
        static std::atomic<int> seen{0};
        if (seen++ < 4) log("acnh: a job worker woke while the Phive singleton is half built: its Havok setup waits");
    }
}
NX_HOOK(0x6d659c, phive_half_built);

void game::after_init() {
    const BudgetTable* b = budget_build();
    if (b) widen_budgets(*b);
    else log("acnh: memory budget table of this build not known: left alone (docs/VERSIONS.md)");
    // The play report wait's address and PlayReportMgr's layout are 3.0.3's (play_report_wait.cpp)
    if (b && std::string_view(b->version) == "3.0.3") play_report_wait_install(main_base());
    else log("acnh: main is not 3.0.3's: the play report wait keeps its half-second sleeps");
    // The font manager's update is 3.0.3's (font_swap.cpp)
    if (b && std::string_view(b->version) == "3.0.3") font_swap_install(main_base());
    else log("acnh: main is not 3.0.3's: the button icons stay the boot ones");
    // The sound system's address is 3.0.3's (audio_mute.cpp)
    if (b && std::string_view(b->version) == "3.0.3") audio_mute_install(main_base());
    else log("acnh: main is not 3.0.3's: the music, effects and dialog volumes are the game's own");
    // agl's SMAA is turned on at 3.0.3's addresses (smaa.cpp)
    if (b && std::string_view(b->version) == "3.0.3") smaa_install(main_base());
    resource_sizes_install(*module_at(main_base()));
    // Script mods know 3.0.3's main only (modkit/games/acnh: its classes' vtables, fields and functions)
    if (b && std::string_view(b->version) == "3.0.3")
        mods_load(b->version, main_base(), kModkitLibs, sizeof kModkitLibs / sizeof *kModkitLibs);
    else
        log("acnh: main is not 3.0.3's: script mods are not loaded");
}
void game::renderer_start() {}
void game::first_frame() {}

}  // namespace nx
