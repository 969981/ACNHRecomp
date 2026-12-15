// Smaller textures (textures.h): BNTX textures described one level down, their level 0 zeroed, the file packed again.
#include "textures.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include <zstd.h>

#include "io_util.h"

namespace nx::prepare {

using detail::rd32;
using detail::rd64;

void TextureShrinkStats::add(const TextureShrinkStats& o) {
    files += o.files, files_changed += o.files_changed;
    textures += o.textures, textures_changed += o.textures_changed;
    texture_bytes += o.texture_bytes, texture_bytes_dropped += o.texture_bytes_dropped;
    bytes_in += o.bytes_in, bytes_out += o.bytes_out;
}

bool texture_file_candidate(const std::string& p) {
    return p.size() > 9 && p.compare(0, 6, "Model/") == 0 && p.compare(p.size() - 3, 3, ".zs") == 0;
}

namespace {

void wr16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v), p[1] = uint8_t(v >> 8); }
void wr32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = uint8_t(v >> (8 * i));
}
void wr64(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = uint8_t(v >> (8 * i));
}
uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

uint64_t div_up(uint64_t a, uint64_t b) { return (a + b - 1) / b; }
uint64_t align_up(uint64_t a, uint64_t b) { return div_up(a, b) * b; }

// nn::gfx's channel format (the image format's high byte): block width, height, bytes per block. tools/maxwell/bntx.py.
struct Format {
    uint8_t bw, bh, bpb;
};
Format format_of(uint32_t image_format) {
    const uint32_t c = image_format >> 8;
    if (c == 0x01 || c == 0x02) return {1, 1, 1};
    if ((c >= 0x03 && c <= 0x0a) || c == 0x3b) return {1, 1, 2};
    if (c >= 0x0b && c <= 0x14) return {1, 1, 4};
    if (c >= 0x15 && c <= 0x17) return {1, 1, 8};
    if (c == 0x18) return {1, 1, 12};
    if (c == 0x19) return {1, 1, 16};
    if (c == 0x1a || c == 0x1d) return {4, 4, 8};                 // BC1, BC4
    if (c == 0x1b || c == 0x1c || (c >= 0x1e && c <= 0x20)) return {4, 4, 16};  // BC2, BC3, BC5, BC6H, BC7
    static const uint8_t astc[][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8},
                                      {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
    if (c >= 0x2d && c <= 0x3a) return {astc[c - 0x2d][0], astc[c - 0x2d][1], 16};
    return {0, 0, 0};
}

// The block-linear mip chain of one 2D surface, as runtime/src/nvn/nvn_tiling.cpp's block_linear_layout walks it:
// levels back to back, each with min(level 0's block height, the smallest power of two >= its rows / 8, at most 32).
struct Chain {
    std::vector<uint64_t> offsets;  // of each level, from the start
    std::vector<uint32_t> block_heights;
    uint64_t size = 0;
};
Chain chain_of(uint32_t width, uint32_t height, uint32_t levels, const Format& f, uint32_t bh0) {
    Chain c;
    for (uint32_t l = 0; l < levels; l++) {
        const uint64_t w = div_up(std::max(1u, width >> l), f.bw), h = div_up(std::max(1u, height >> l), f.bh);
        uint32_t gobs = uint32_t(div_up(h, 8)), bh = 1;
        while (bh < gobs && bh < 32) bh <<= 1;
        bh = std::min(bh, bh0);
        c.offsets.push_back(c.size);
        c.block_heights.push_back(bh);
        c.size += align_up(w * f.bpb, 64) * align_up(h, 8ull * bh);
    }
    return c;
}

uint32_t log2_of(uint32_t v) {
    uint32_t s = 0;
    while ((1u << s) < v) s++;
    return s;
}

// One texture of the BNTX, read and checked; `ok` when it can be made half size.
struct Brti {
    size_t info = 0;  // from the BNTX's start
    uint32_t width = 0, height = 0, levels = 0, layout = 0, image_size = 0, alignment = 0;
    std::vector<uint64_t> mips;  // the levels' offsets, from the BNTX's start
    uint64_t start = 0, end = 0;  // its data
    bool ok = false;
    // what it becomes
    uint32_t new_layout = 0, new_image_size = 0;
    uint64_t dropped = 0;  // level 0's bytes
};

}  // namespace

uint32_t shrink_bntx(uint8_t* d, size_t size, const TextureShrinkOptions& opt, TextureShrinkStats& stats) {
    if (size < 0x48 || std::memcmp(d, "BNTX\0\0\0\0", 8) != 0 || std::memcmp(d + 0x20, "NX  ", 4) != 0) return 0;
    const uint64_t n = rd32(d + 0x1c);  // the file's size
    if (n < 0x48 || n > size) return 0;
    auto in = [&](uint64_t at, uint64_t len) { return at <= n && len <= n - at; };
    const uint64_t count = rd32(d + 0x24), infos = rd64(d + 0x28), brtd = rd64(d + 0x30);
    if (count == 0 || count > 0x10000 || !in(infos, 8 * count) || !in(brtd, 0x10) || std::memcmp(d + brtd, "BRTD", 4) != 0)
        return 0;
    const uint64_t data_start = brtd + 0x10, brtd_size = rd64(d + brtd + 8);
    if (brtd_size < 0x10 || !in(brtd, brtd_size)) return 0;
    const uint64_t data_end = brtd + brtd_size;

    std::vector<Brti> all;
    for (uint64_t k = 0; k < count; k++) {
        Brti t;
        const uint64_t info = rd64(d + infos + 8 * k);
        if (!in(info, 0x78) || std::memcmp(d + info, "BRTI", 4) != 0 || (info + 0x78 > data_start && info < data_end))
            return 0;  // not a BNTX as understood: none of it is touched
        const uint8_t* b = d + info;
        t.info = info;
        t.levels = rd16(b + 0x16);
        const uint16_t tile = rd16(b + 0x12), samples = rd16(b + 0x18);
        const uint32_t format = rd32(b + 0x1c);
        const int32_t w = int32_t(rd32(b + 0x24)), h = int32_t(rd32(b + 0x28)), depth = int32_t(rd32(b + 0x2c)),
                      layers = int32_t(rd32(b + 0x30));
        t.layout = rd32(b + 0x34), t.image_size = rd32(b + 0x50), t.alignment = rd32(b + 0x54);
        const uint64_t mips = rd64(b + 0x70);
        if (t.levels == 0 || t.levels > 16 || !in(mips, 8ull * t.levels)) return 0;
        for (uint32_t l = 0; l < t.levels; l++) t.mips.push_back(rd64(d + mips + 8 * l));
        t.start = t.mips[0], t.end = t.mips[0] + t.image_size;
        if (t.start < data_start || t.end > data_end || t.end < t.start) return 0;
        stats.textures++;
        stats.texture_bytes += t.image_size;
        all.push_back(t);

        Brti& c = all.back();
        const Format f = format_of(format);
        if (!f.bpb || tile != 0 || samples > 1 || depth != 1 || layers != 1 || w <= 0 || h <= 0 || c.levels < 2 ||
            uint32_t(w) < opt.min_side || uint32_t(h) < opt.min_side || (c.layout & 0xf) > 5)
            continue;
        c.width = uint32_t(w), c.height = uint32_t(h);
        const uint32_t bh0 = 1u << (c.layout & 0xf);
        const Chain was = chain_of(c.width, c.height, c.levels, f, bh0);
        bool same = true;
        for (uint32_t l = 0; l < c.levels; l++) same &= c.mips[l] - c.mips[0] == was.offsets[l];
        if (!same) continue;
        const uint32_t bh1 = was.block_heights[1];
        const Chain now = chain_of(std::max(1u, c.width >> 1), std::max(1u, c.height >> 1), c.levels - 1, f, bh1);
        const uint64_t size0 = was.offsets[1];
        for (uint32_t l = 0; l + 1 < c.levels; l++) same &= now.offsets[l] == was.offsets[l + 1] - size0;
        if (!same || now.size != was.size - size0) continue;
        // The image size: the chain, or the chain to a whole block (or to the texture's alignment), as it was.
        const uint64_t align = std::max<uint64_t>(c.alignment, 512);
        if (c.alignment & (c.alignment - 1) || align > 0x10000 || size0 % align) continue;  // level 1 keeps it
        uint64_t image = 0;
        if (c.image_size == was.size) image = now.size;
        else if (c.image_size == align_up(was.size, 512ull * bh0)) image = align_up(now.size, 512ull * bh1);
        else if (c.image_size == align_up(was.size, align)) image = align_up(now.size, align);
        else continue;
        if (size0 + image > c.image_size) continue;
        c.new_layout = (c.layout & ~0xfu) | log2_of(bh1);
        c.new_image_size = uint32_t(image);
        c.dropped = size0;
        c.ok = true;
    }
    // A texture whose data another one's overlaps (shared data) is left as it is.
    for (Brti& a : all)
        for (const Brti& b : all)
            if (&a != &b && a.ok && a.start < b.end && b.start < a.end) a.ok = false;

    uint32_t changed = 0;
    for (const Brti& t : all) {
        if (!t.ok) continue;
        uint8_t* b = d + t.info;
        wr16(b + 0x16, uint16_t(t.levels - 1));
        wr32(b + 0x24, std::max(1u, t.width >> 1));
        wr32(b + 0x28, std::max(1u, t.height >> 1));
        wr32(b + 0x34, t.new_layout);
        wr32(b + 0x50, t.new_image_size);
        // Each level one up; the last entry keeps a valid offset (the relocation table still names it).
        uint8_t* mips = d + rd64(b + 0x70);
        for (uint32_t l = 0; l + 1 < t.levels; l++) wr64(mips + 8 * l, t.mips[l + 1]);
        std::memset(d + t.start, 0, size_t(t.dropped));
        stats.textures_changed++;
        stats.texture_bytes_dropped += t.dropped;
        changed++;
    }
    return changed;
}

uint32_t shrink_textures_in(std::string& s, const TextureShrinkOptions& opt, TextureShrinkStats& stats) {
    static const char kMagic[8] = {'B', 'N', 'T', 'X', 0, 0, 0, 0};
    const std::string magic(kMagic, 8);
    uint32_t changed = 0;
    size_t pos = 0;
    while ((pos = s.find(magic, pos)) != std::string::npos) {
        uint8_t* d = reinterpret_cast<uint8_t*>(s.data()) + pos;
        const size_t left = s.size() - pos;
        changed += shrink_bntx(d, left, opt, stats);
        const uint64_t n = left >= 0x20 ? rd32(d + 0x1c) : 0;
        pos += n >= 8 && n <= left ? size_t(n) : 8;  // past a whole BNTX, or the magic only
    }
    return changed;
}

namespace {

bool unzstd(const std::string& in, std::string& out) {
    ZSTD_DStream* z = ZSTD_createDStream();
    if (!z) return false;
    ZSTD_initDStream(z);
    ZSTD_inBuffer src{in.data(), in.size(), 0};
    const unsigned long long known = ZSTD_getFrameContentSize(in.data(), in.size());
    out.clear();
    if (known != ZSTD_CONTENTSIZE_UNKNOWN && known != ZSTD_CONTENTSIZE_ERROR && known < (1ull << 31))
        out.reserve(size_t(known));
    std::string chunk(ZSTD_DStreamOutSize(), '\0');
    size_t r = 1;
    while (src.pos < src.size || r != 0) {
        ZSTD_outBuffer dst{chunk.data(), chunk.size(), 0};
        const size_t before = src.pos;
        r = ZSTD_decompressStream(z, &dst, &src);
        if (ZSTD_isError(r) || out.size() + dst.pos > (1ull << 31)) break;
        out.append(chunk.data(), dst.pos);
        if (src.pos == before && dst.pos == 0) break;  // no progress: cut short
    }
    ZSTD_freeDStream(z);
    return !ZSTD_isError(r) && r == 0 && src.pos == src.size;
}

}  // namespace

bool shrink_zs(const std::string& in, std::string& out, const TextureShrinkOptions& opt, TextureShrinkStats& stats) {
    stats.files++;
    stats.bytes_in += in.size();
    std::string raw;
    if (in.size() < 4 || rd32(reinterpret_cast<const uint8_t*>(in.data())) != 0xFD2FB528u || !unzstd(in, raw) ||
        !shrink_textures_in(raw, opt, stats)) {
        stats.bytes_out += in.size();
        return false;
    }
    std::string z(ZSTD_compressBound(raw.size()), '\0');
    const size_t k = ZSTD_compress(z.data(), z.size(), raw.data(), raw.size(), opt.zstd_level);
    if (ZSTD_isError(k) || k >= in.size()) {
        stats.bytes_out += in.size();
        return false;
    }
    z.resize(k);
    out = std::move(z);
    stats.files_changed++;
    stats.bytes_out += out.size();
    return true;
}

}  // namespace nx::prepare
