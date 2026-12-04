// movie's types (subsdk0's video and audio decoders), laid out as the game has them
#pragma once

#include <cstddef>
#include <cstdint>

namespace nx {

// movie::Decoder: a vtable and the implementation its constructor makes (subsdk0 movie::Decoder::Decoder)
struct MovieDecoder {
    uint64_t vtable;
    uint64_t impl;
};
static_assert(sizeof(MovieDecoder) == 0x10);

}  // namespace nx
