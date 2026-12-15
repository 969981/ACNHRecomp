// BC texture decoding on the CPU (docs/nvn/ANDROID-PORT.md D1, DEBUG-2.md #85): for GPUs without
// textureCompressionBC (Mali, most Android phones but Adreno and Xclipse), a BC texture is decoded when it is uploaded
// and stored as RGBA8 (BC1-3, BC7), R8 (BC4) or RG8 (BC5), UNORM, SNORM or sRGB as the BC format was. D1's ASTC
// side table (transcoded on the Mac) is meant to replace this for the game's own files; this stays the fallback.
// BC6H (HDR) is not decoded: its images stay unsupported, and are logged. The decoders: nvn_bc_decode.h, and their
// Rust twin (README "Rust").
// NX_FORCE_BC_DECODE=1: decode even where the GPU has BC (checking it on the Mac against the native path).
#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "nvn_bc_decode.h"
#include "nvn_vk.h"
#if defined(NX_HAVE_RUST)
#include "dodo_rs.h"
#endif

namespace nx::nvn {

namespace {

BcKind kind(uint32_t nvn) {
    switch (nvn) {
        case 0x41: case 0x45: return kBc1;
        case 0x42: case 0x46: return kBc1a;
        case 0x43: case 0x47: return kBc2;
        case 0x44: case 0x48: return kBc3;
        case 0x49: return kBc4;
        case 0x4a: return kBc4s;
        case 0x4b: return kBc5;
        case 0x4c: return kBc5s;
        case 0x4d: case 0x4e: return kBc7;
        case 0x4f: case 0x50: return kBc6;
        default: return kBcNone;
    }
}

}  // namespace

bool bc_view_format(const GpuImage& img, uint32_t nvn, VkFormat& out) {
    if (!bc_host_decode(img.nvn_format)) return false;
    // A view of a decoded image: the decoded format of the view's BC format when it decodes to the same texel size
    // (BC7 UNORM seen as BC7 sRGB), else the image's own.
    bool same = nvn && bc_host_decode(nvn) && bc_decoded_bytes(nvn) == bc_decoded_bytes(img.nvn_format);
    out = same ? bc_decoded_format(nvn) : img.format;
    return true;
}

bool bc_host_decode(uint32_t nvn_format) {
    BcKind k = kind(nvn_format);
    if (k == kBcNone || k == kBc6) return false;
    static const bool force = std::getenv("NX_FORCE_BC_DECODE") != nullptr;
    return force || !vk_features().textureCompressionBC;
}

VkFormat bc_decoded_format(uint32_t nvn_format) {
    bool srgb = nvn_format >= 0x45 && nvn_format <= 0x48 ? true : nvn_format == 0x4e;
    switch (kind(nvn_format)) {
        case kBc4: return VK_FORMAT_R8_UNORM;
        case kBc4s: return VK_FORMAT_R8_SNORM;
        case kBc5: return VK_FORMAT_R8G8_UNORM;
        case kBc5s: return VK_FORMAT_R8G8_SNORM;
        default: return srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    }
}

uint32_t bc_decoded_bytes(uint32_t nvn_format) { return bc_kind_texel_bytes(kind(nvn_format)); }

void bc_decode(uint32_t nvn_format, const uint8_t* blocks, uint32_t width, uint32_t height, uint32_t slices,
               uint8_t* out) {
    const BcKind k = kind(nvn_format);
#if defined(NX_HAVE_RUST)
    // The Rust twin (rust/dodo_rs/src/bc.rs): the same texels, block rows over the thread pool. NX_RUST=0: the C++.
    static_assert(kBc1 == DODO_BC1 && kBc1a == DODO_BC1A && kBc2 == DODO_BC2 && kBc3 == DODO_BC3 && kBc4 == DODO_BC4 &&
                  kBc4s == DODO_BC4S && kBc5 == DODO_BC5 && kBc5s == DODO_BC5S && kBc7 == DODO_BC7);
    const uint64_t bw = (width + 3) / 4, bh = (height + 3) / 4;
    const uint64_t in = bw * bh * slices * (k == kBc1 || k == kBc1a || k == kBc4 || k == kBc4s ? 8 : 16);
    const uint64_t out_len = uint64_t(width) * height * slices * bc_kind_texel_bytes(k);
    if (k != kBcNone && k != kBc6 && dodo_rs_enabled() &&
        dodo_bc_decode(k, blocks, size_t(in), width, height, slices, out, size_t(out_len)) == 0)
        return;
#endif
    bc_decode_blocks(k, blocks, width, height, slices, out);
}

}  // namespace nx::nvn
