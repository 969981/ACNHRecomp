// The kernel's types, laid out as the SDK has them
#pragma once

#include <cstddef>
#include <cstdint>

namespace nx {

struct MemoryInfo {
    uint64_t address;
    uint64_t size;
    uint32_t state;
    uint32_t attribute;
    uint32_t permission;
    uint32_t ipc_count;
    uint32_t device_count;
    uint32_t _pad_24;
};
static_assert(sizeof(MemoryInfo) == 0x28);

// A thread's TLS region (TPIDRRO_EL0)
struct ThreadLocalRegion {
    uint8_t message_buffer[0x100];  // IPC requests and replies
    uint8_t _unk_100[0xf0];
    uint64_t thread_pointer;  // nn::os moves it to TPIDR_EL0 (sdk __get_tp)
    uint64_t thread;          // nn::os::ThreadType* (sdk GetCurrentThread)
};
static_assert(offsetof(ThreadLocalRegion, thread_pointer) == 0x1f0);
static_assert(sizeof(ThreadLocalRegion) == 0x200);

// What TPIDR_EL0 points at: the AArch64 TLS ABI's control block, then main's static TLS block (.tdata, .tbss)
struct ThreadControlBlock {
    uint64_t _unk_0;
    uint64_t _unk_8;
};
static_assert(sizeof(ThreadControlBlock) == 0x10);

}  // namespace nx
