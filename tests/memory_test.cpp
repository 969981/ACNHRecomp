// The guest memory map's readable check, which the stall sampler and backtraces walk frame records with
// (kernel_watch.cpp): a stale or garbage fp in reserved but uncommitted memory must be refused, not read. The host
// side (reserve, commit) is stubbed: only the map is under test. Exit code 0: every case passed.
#include <cstdio>
#include <cstdlib>

#include "kernel.h"
#include "platform.h"

namespace nx {
void log(const char*, ...) {}
void fatal(const char* fmt, ...) {
    std::printf("fatal: %s\n", fmt);
    std::exit(1);
}
namespace plat {
bool reserve(uint64_t, uint64_t) { return true; }
bool commit(uint64_t, uint64_t) { return true; }
void decommit(uint64_t, uint64_t) {}
}  // namespace plat
}  // namespace nx

namespace {

int g_failed = 0;

void expect(bool ok, const char* what, int line) {
    if (!ok) std::printf("FAIL line %d: %s\n", line, what), g_failed++;
}
#define EXPECT(x) expect((x), #x, __LINE__)

}  // namespace

int main() {
    using namespace nx;
    memory_init();
    const uint64_t stack = kStackBase + 0x10000, rec = 16;
    vm_set(stack, 0x4000, kMemStack, 3);  // a thread stack (MapMemory)
    vm_set(kHeapBase, kHeapMax, kMemInaccessible, 0);  // SetHeapSize(0x10000)
    vm_set(kHeapBase, 0x10000, kMemHeap, 3);
    vm_set(kModuleBase + 0x1000, 0x1000, kMemCode, 5);  // .text
    vm_set(kModuleBase + 0x2000, 0x1000, kMemCode, 1);  // .rodata

    EXPECT(vm_readable(stack, rec));
    EXPECT(vm_readable(stack + 0x4000 - rec, rec));
    EXPECT(!vm_readable(stack + 0x4000 - 8, rec));  // the record runs past the stack's end
    EXPECT(!vm_readable(stack - rec, rec));  // free stack-region address
    EXPECT(vm_readable(kHeapBase + 0x8000, rec));
    EXPECT(!vm_readable(kHeapBase + 0x10000, rec));  // heap reserved past its size: never committed
    EXPECT(!vm_readable(kKernelBase + 0x100000, rec));  // kernel region past kernel_alloc
    EXPECT(!vm_readable(kThunkBase, rec));  // HLE addresses, never mapped
    EXPECT(!vm_readable(kModuleBase + 0x10000, rec));  // between modules
    EXPECT(vm_readable(kModuleBase + 0x1000, rec));
    EXPECT(vm_readable(kModuleBase + 0x2000, rec));
    EXPECT(!vm_readable(0x1000, rec));  // below the address space
    EXPECT(!vm_readable(~0ull - 8, rec));  // past it

    if (g_failed) return 1;
    std::printf("memory: all cases passed\n");
    return 0;
}
