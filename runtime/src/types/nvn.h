// NVN's types that its functions take, laid out as the game has them
#pragma once

#include <cstddef>
#include <cstdint>

namespace nx::nvn {

struct CopyRegion {
    int32_t x = 0, y = 0, z = 0;
    int32_t width = 0, height = 0, depth = 0;
};
static_assert(sizeof(CopyRegion) == 0x18);

struct BufferRange {
    uint64_t address;
    uint64_t size;
};

// What nvnCommandBufferReportCounter writes (nvnDeviceGetTimestampInNanoseconds reads timestamp, sdk+4c2b40)
struct CounterData {
    uint64_t counter;
    uint64_t timestamp;
};
static_assert(sizeof(CounterData) == 0x10);

struct ShaderData {
    uint64_t code;
    uint64_t control;
};

struct MappingRequest {
    uint64_t physical_pool;  // 0: unmap
    uint64_t physical_offset;
    uint64_t virtual_offset;
    uint64_t size;
    uint32_t storage_class;
    uint32_t _pad_24;
};
static_assert(sizeof(MappingRequest) == 0x28);

}  // namespace nx::nvn
