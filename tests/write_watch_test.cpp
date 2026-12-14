// The Windows write watches (runtime/src/write_watch.cpp): a range in MEM_WRITE_WATCH memory, as platform_win.cpp
// reserves the guest's, reports the pages written between takes. Built by CMake with -DNX_TESTS=ON (ctest). Exit
// code 0: passed.
#include <cstdio>

#include <windows.h>

#include "platform.h"

int main() {
    using namespace nx::plat;
    int failed = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) std::printf("FAIL: %s\n", what), failed++;
    };
    const size_t size = 64 << 12;
    auto* mem = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE));
    auto* plain = static_cast<uint8_t*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(mem && plain, "allocations");
    if (!mem || !plain) return 1;
    const uint64_t addr = uint64_t(mem) + 0x100;  // a texture need not start on a page
    uint64_t lo = 0, hi = 0;

    check(!write_watch_add(uint64_t(plain), size), "memory without MEM_WRITE_WATCH is refused");
    check(write_watch_add(addr, size - 0x100), "added");
    check(write_watch_take(addr, &lo, &hi) && lo == 0 && hi == UINT64_MAX, "the first take: written, all of it");
    check(!write_watch_take(addr, &lo, &hi) && lo == 0 && hi == 0, "nothing written since");
    mem[5 * 4096 + 7] = 1, mem[9 * 4096] = 2;
    check(write_watch_take(addr, &lo, &hi), "a write is seen");
    check(lo == 5 * 4096 - 0x100 && hi == 10 * 4096 - 0x100, "the written pages, relative to the range");
    check(!write_watch_take(addr), "re-armed by the take");
    mem[0] = 3;  // before the range, on its first page
    check(write_watch_take(addr, &lo, &hi) && lo == 0 && hi == 4096 - 0x100, "its first page, clipped to the range");
    write_watch_remove(addr);
    mem[4096] = 4;
    check(write_watch_take(addr, &lo, &hi) && lo == 0 && hi == UINT64_MAX, "removed: unknown, written");
    std::printf(failed ? "%d failed\n" : "write_watch: ok\n", failed);
    return failed ? 1 : 0;
}
