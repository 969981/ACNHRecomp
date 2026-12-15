// Write watches (runtime/src/write_watch.cpp). Linux only: this program's own mprotect() is the one write_watch.cpp
// calls, so a take can be run while the fault handler is opening a page, as the render thread can.
//   c++ -std=c++20 -Iruntime/src tests/write_watch_linux_test.cpp runtime/src/write_watch.cpp -ldl
// or through CMake (-DNX_TESTS=ON, ctest). Exit code 0: every case passed.
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>

#include "platform.h"

namespace {

int g_failed = 0;
void expect(bool ok, const char* what, int line) {
    if (!ok) std::printf("FAIL line %d: %s\n", line, what), g_failed++;
}
#define EXPECT(x) expect((x), #x, __LINE__)

// When set, the next mprotect that opens a page runs a take of this watch first.
uint64_t g_take_on_open = 0;
bool g_take_ran = false;

}  // namespace

extern "C" int mprotect(void* addr, size_t len, int prot) noexcept {
    static const auto real = reinterpret_cast<int (*)(void*, size_t, int)>(dlsym(RTLD_NEXT, "mprotect"));
    if (g_take_on_open && prot == (PROT_READ | PROT_WRITE)) {
        uint64_t watch = g_take_on_open;
        g_take_on_open = 0;
        g_take_ran = nx::plat::write_watch_take(watch);
    }
    return real(addr, len, prot);
}

namespace {

void check() {
    const uint64_t ps = uint64_t(sysconf(_SC_PAGESIZE));
    void* mem = mmap(nullptr, 2 * ps, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    EXPECT(mem != MAP_FAILED);
    if (mem == MAP_FAILED) return;
    const uint64_t addr = reinterpret_cast<uint64_t>(mem);
    uint64_t lo = 0, hi = 0;

    EXPECT(nx::plat::write_watch_add(addr, 2 * ps));
    nx::plat::write_watch_take(addr);  // written until the first take
    EXPECT(!nx::plat::write_watch_take(addr, &lo, &hi));
    EXPECT(lo == 0 && hi == 0);

    // A fault with nothing in between: the page is reported once.
    EXPECT(nx::plat::write_watch_fault(reinterpret_cast<void*>(addr + ps + 0x10)));
    EXPECT(nx::plat::write_watch_take(addr, &lo, &hi));
    EXPECT(lo == ps && hi == 2 * ps);
    EXPECT(!nx::plat::write_watch_take(addr));

    // An address outside every watch is not ours.
    EXPECT(!nx::plat::write_watch_fault(reinterpret_cast<void*>(addr + 2 * ps)));

    // A take between the fault's record and the page opening: it consumes the record and re-protects the range, then
    // the fault opens the page. The page takes no more faults, so the write must still be pending afterwards.
    g_take_on_open = addr;
    g_take_ran = false;
    EXPECT(nx::plat::write_watch_fault(reinterpret_cast<void*>(addr + 0x10)));
    EXPECT(g_take_on_open == 0);
    EXPECT(g_take_ran);
    static_cast<volatile char*>(mem)[0x10] = 1;  // the page is open: this store does not fault
    EXPECT(nx::plat::write_watch_take(addr, &lo, &hi));
    EXPECT(lo == 0 && hi == ps);

    nx::plat::write_watch_remove(addr);
    munmap(mem, 2 * ps);
}

}  // namespace

int main() {
    check();
    if (g_failed) {
        std::printf("%d failed\n", g_failed);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
