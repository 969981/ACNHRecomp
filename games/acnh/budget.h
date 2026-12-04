// The engine's memory budget table and the arithmetic of the fixes applied to it (game.cpp, tests/budget_test.cpp).
// The cScene reserve for Kapp'n's boat tours on 3.0.3 is darkwingduck32/ACNHRecomp f77fbb55 (MIT).
#ifndef NX_GAMES_ACNH_BUDGET_H
#define NX_GAMES_ACNH_BUDGET_H

#include <cstdint>

namespace nx {

// The engine splits its memory into fixed budgets, a table in main's read-only data (main+0x404d658):
// cSys, cGfx, cRes, cSnd, cScene, cOthers (the last one is created with size 0: whatever is left).
// cSys runs out here before the title (an allocation from AppSysHeap, created last in cSys with "the rest", fails at
// main+1450630): the engine creates task heaps in cSys with "the rest" too and trims them when the task is done, and
// our threads do not run in the console's order, so a heap is created while another is not trimmed yet. 64 MiB move
// from cOthers (a remainder) to cSys. Applied only where the table holds 3.0.3's values and main's code is 3.0.3's
// (budget_build).
struct BudgetTable {
    const char* version;
    uint64_t offset;      // in main
    uint64_t values[6];   // cSys, cGfx, cRes, cSnd, cScene, cOthers
    uint64_t code_at;            // the table alone does not tell 3.0.3 from 3.0.2: a word of main's code there
    uint32_t code_word;
    uint64_t scene_extra = 0;    // moved from cOthers into cScene (Kapp'n's boat tour)
};
// The model animation's fmul s8, s1, s0 tells 3.0.3 from 3.0.2, which has the same table at the same address.
// Kapp'n's open-sea cloud drawer allocates two sets of 90,000 vertices (12 + 8 + 16 bytes each), plus a 4-byte index
// per vertex, from cScene.
constexpr BudgetTable kBudget303 = {"3.0.3", 0x404d658, {0xa8df000, 0x9900000, 0x4a271f8, 0x900000, 0x23d00000,
                                                         0x65e00000},
                                    0x38b2b44, 0x1e200828, 8ull << 20};
constexpr uint64_t kSysExtra = 64ull << 20;

struct BudgetValues {
    uint64_t sys;
    uint64_t scene;
    uint64_t others;
};

// The three budgets the fixes move memory between, after they are applied.
constexpr BudgetValues budget_values(const BudgetTable& b) {
    return {b.values[0] + kSysExtra, b.values[4] + b.scene_extra,
            b.values[5] - kSysExtra - b.scene_extra};
}

}  // namespace nx

#endif
