// Smaller textures (textures.h) on synthetic files only (no game data): BNTX files made here, with textures of several
// formats, sizes and block heights laid out as nvn_tiling.cpp lays them out, filled with noise (block-compressed data
// packs about as badly). Checked: what is made smaller is, to the runtime, the old texture's levels 1 and below texel
// for texel (both untiled with nvn_tiling.cpp); what is not taken is byte for byte as it was; romfs.pak from a layout
// with a changed entry. And the space saved, on a zstd'd model archive holding them.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <zstd.h>

#include "nvn_tiling.h"
#include "romfs_pak.h"
#include "textures.h"

namespace np = nx::prepare;
namespace fs = std::filesystem;

namespace {

int failures = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            failures++;                                                       \
        }                                                                     \
    } while (0)

uint32_t rd32(const std::string& s, size_t at) {
    uint32_t v = 0;
    for (int i = 3; i >= 0; i--) v = v << 8 | uint8_t(s[at + i]);
    return v;
}
uint64_t rd64(const std::string& s, size_t at) { return rd32(s, at) | uint64_t(rd32(s, at + 4)) << 32; }
uint16_t rd16(const std::string& s, size_t at) { return uint16_t(uint8_t(s[at]) | uint8_t(s[at + 1]) << 8); }
void wr(std::string& s, size_t at, uint64_t v, int n) {
    for (int i = 0; i < n; i++) s[at + i] = char(v >> (8 * i));
}

uint64_t rng = 0x9e3779b97f4a7c15ull;
uint8_t noise() {
    rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
    return uint8_t(rng >> 24);
}

struct Tex {
    const char* what = "";
    uint32_t format = 0;  // channel << 8 | type
    uint32_t w = 0, h = 0, levels = 0, layers = 1;
    uint32_t bh0 = 0;   // packaged block height (GOBs); 0: nvn's default
    uint16_t tile = 0;  // 0 block linear, 1 pitch
    bool aligned_size = false;  // image size to a whole level-0 block
    bool expect = false;        // made smaller
    uint32_t bw = 1, bh = 1, bpb = 4;
    // in the file
    size_t info = 0, start = 0;
    uint32_t image = 0;
    nx::nvn::TextureLayout layout;
};

// A BNTX holding `tex` (their data in order, 512-aligned, from 0x1000), as tools/maxwell/bntx.py reads one.
std::string make_bntx(std::vector<Tex>& tex) {
    const size_t infos = 0x48, first_info = infos + 8 * tex.size(), info_size = 0x90 + 8 * 16;
    std::string s(0x1000, '\0');
    std::memcpy(&s[0], "BNTX\0\0\0\0", 8);
    std::memcpy(&s[0x20], "NX  ", 4);
    wr(s, 0x24, tex.size(), 4);
    wr(s, 0x28, infos, 8);
    const size_t brtd = 0xff0;
    wr(s, 0x30, brtd, 8);
    size_t at = 0x1000;
    for (size_t k = 0; k < tex.size(); k++) {
        Tex& t = tex[k];
        const size_t info = first_info + k * info_size, mips = info + 0x90;
        t.info = info;
        wr(s, infos + 8 * k, info, 8);
        std::memcpy(&s[info], "BRTI", 4);
        s[info + 0x11] = 2;
        wr(s, info + 0x12, t.tile, 2);
        wr(s, info + 0x16, t.levels, 2);
        wr(s, info + 0x18, 1, 2);
        wr(s, info + 0x1c, t.format, 4);
        wr(s, info + 0x24, t.w, 4), wr(s, info + 0x28, t.h, 4), wr(s, info + 0x2c, 1, 4), wr(s, info + 0x30, t.layers, 4);
        const uint32_t rows = (t.h + t.bh - 1) / t.bh;
        const uint32_t bh0 = t.bh0 ? t.bh0 : nx::nvn::default_block_height_gobs(rows);
        uint32_t lg = 0;
        while ((1u << lg) < bh0) lg++;
        wr(s, info + 0x34, 0x10000u | lg, 4);  // a high bit set, as some files have: kept
        wr(s, info + 0x38, 0x10007, 4);
        t.layout = nx::nvn::block_linear_layout(t.w, t.h, t.layers, t.levels, t.bw, t.bh, t.bpb, bh0);
        uint64_t image = t.layout.tiled_size;
        if (t.aligned_size) image = (image + 512ull * bh0 - 1) / (512ull * bh0) * (512ull * bh0);
        t.image = uint32_t(image);
        wr(s, info + 0x50, image, 4);
        wr(s, info + 0x54, 512, 4);
        wr(s, info + 0x70, mips, 8);
        at = (at + 511) & ~size_t(511);
        t.start = at;
        for (uint32_t l = 0; l < t.levels; l++) wr(s, mips + 8 * l, at + t.layout.levels[l].tiled_offset, 8);
        s.resize(at + image);
        for (size_t i = at; i < at + image; i++) s[i] = char(noise());
        at += image;
    }
    std::memcpy(&s[brtd], "BRTD", 4);
    wr(s, brtd + 8, s.size() - brtd, 8);
    wr(s, 0x1c, s.size(), 4);
    return s;
}

// The texels the runtime would upload for level `level` (untiled), from a BNTX's texture as its BRTI says.
std::vector<uint8_t> texels(const std::string& f, size_t base, const Tex& t, uint32_t level) {
    const size_t info = base + t.info;
    const uint32_t w = rd32(f, info + 0x24), h = rd32(f, info + 0x28), levels = rd16(f, info + 0x16);
    const uint32_t bh0 = nx::nvn::packaged_block_height_gobs(rd32(f, info + 0x34));
    const uint64_t start = base + rd64(f, base + rd64(f, info + 0x70));
    std::vector<uint8_t> linear;
    const auto lv = nx::nvn::deswizzle_texture(reinterpret_cast<const uint8_t*>(f.data()) + start, f.size() - start,
                                               w, h, 1, levels, t.bw, t.bh, t.bpb, linear, bh0);
    if (level >= lv.size()) return {};
    return std::vector<uint8_t>(linear.begin() + lv[level].offset, linear.begin() + lv[level].offset + lv[level].layer_size);
}

std::vector<Tex> textures() {
    std::vector<Tex> v;
    // what, format, width, height, levels, layers, packaged block height, tile mode, whole-block size, taken; block
    auto add = [&](const char* what, uint32_t format, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers,
                   uint32_t bh0, uint16_t tile, bool aligned_size, bool expect, uint32_t bw, uint32_t bh, uint32_t bpb) {
        Tex t;
        t.what = what, t.format = format, t.w = w, t.h = h, t.levels = levels, t.layers = layers, t.bh0 = bh0;
        t.tile = tile, t.aligned_size = aligned_size, t.expect = expect, t.bw = bw, t.bh = bh, t.bpb = bpb;
        v.push_back(t);
    };
    add("BC1 1024x1024, full chain", 0x1a01, 1024, 1024, 11, 1, 0, 0, false, true, 4, 4, 8);
    add("ASTC8x8 2048x1024, a smaller packaged block height, a whole-block size", 0x3401, 2048, 1024, 12, 1, 4, 0, true,
        true, 8, 8, 16);
    add("BC7 1000x600, odd sides", 0x2006, 1000, 600, 10, 1, 0, 0, false, true, 4, 4, 16);
    add("RGBA8 512x512, 4 levels", 0x0b01, 512, 512, 4, 1, 0, 0, false, true, 1, 1, 4);
    add("RGBA8 512x512, one level (UI)", 0x0b01, 512, 512, 1, 1, 0, 0, false, false, 1, 1, 4);
    add("BC3 128x128, small", 0x1c01, 128, 128, 8, 1, 0, 0, false, false, 4, 4, 16);
    add("BC1 512x512 cube", 0x1a01, 512, 512, 10, 6, 0, 0, false, false, 4, 4, 8);
    add("BC1 512x512 pitch linear", 0x1a01, 512, 512, 10, 1, 0, 1, false, false, 4, 4, 8);
    return v;
}

// A Model/X.Nin_NX_NVN.zs as the game has them, in shape: zstd of a SARC whose BFRES embeds the BNTX, with other
// members around it.
std::string model_archive(const std::string& bntx, size_t& bntx_at) {
    std::string s = "SARC";
    s.resize(0x100);
    std::string fres = "FRES    ";
    fres.resize(0x400);
    for (size_t i = 8; i < fres.size(); i++) fres[i] = char(i * 7);  // its tables (compress well)
    s += fres;
    bntx_at = s.size();
    s += bntx;
    std::string vertices(256 << 10, '\0');  // vertex buffers: some noise, some pattern
    for (size_t i = 0; i < vertices.size(); i++) vertices[i] = char(i % 3 ? noise() : 0);
    s += vertices;
    return s;
}

std::string zstd(const std::string& in, int level) {
    std::string z(ZSTD_compressBound(in.size()), '\0');
    z.resize(ZSTD_compress(z.data(), z.size(), in.data(), in.size(), level));
    return z;
}
std::string unzstd(const std::string& in) {
    const unsigned long long n = ZSTD_getFrameContentSize(in.data(), in.size());
    std::string out(size_t(n), '\0');
    out.resize(ZSTD_decompress(out.data(), out.size(), in.data(), in.size()));
    return out;
}

void test_bntx() {
    std::vector<Tex> tex = textures();
    const std::string before = make_bntx(tex);
    std::string after = before;
    np::TextureShrinkStats st;
    const uint32_t n = np::shrink_bntx(reinterpret_cast<uint8_t*>(after.data()), after.size(), {}, st);
    uint32_t expected = 0;
    for (const Tex& t : tex) expected += t.expect;
    CHECK(n == expected);
    CHECK(st.textures == tex.size() && st.textures_changed == expected);
    CHECK(after.size() == before.size());
    for (const Tex& t : tex) {
        const size_t i = t.info;
        if (!t.expect) {  // untouched: its BRTI, mip offsets and data as they were
            CHECK(after.compare(i, 0x90 + 8 * 16, before, i, 0x90 + 8 * 16) == 0);
            CHECK(after.compare(t.start, t.image, before, t.start, t.image) == 0);
            if (after.compare(t.start, t.image, before, t.start, t.image) != 0) std::fprintf(stderr, "  %s\n", t.what);
            continue;
        }
        std::printf("%-72s", t.what);
        CHECK(rd32(after, i + 0x24) == std::max(1u, t.w >> 1) && rd32(after, i + 0x28) == std::max(1u, t.h >> 1));
        CHECK(rd16(after, i + 0x16) == t.levels - 1);
        CHECK((rd32(after, i + 0x34) & ~0xfu) == (rd32(before, i + 0x34) & ~0xfu));  // the rest of the layout kept
        CHECK(nx::nvn::packaged_block_height_gobs(rd32(after, i + 0x34)) == t.layout.levels[1].block_height_gobs);
        // The runtime's layout of the new texture: its levels where the old levels 1.. were, and its data inside
        const uint32_t bh1 = nx::nvn::packaged_block_height_gobs(rd32(after, i + 0x34));
        const auto now = nx::nvn::block_linear_layout(t.w >> 1, t.h >> 1, 1, t.levels - 1, t.bw, t.bh, t.bpb, bh1);
        const uint64_t mips = rd64(after, i + 0x70);
        for (uint32_t l = 0; l + 1 < t.levels; l++) {
            CHECK(rd64(after, mips + 8 * l) == t.start + t.layout.levels[l + 1].tiled_offset);
            CHECK(rd64(after, mips + 8 * l) - rd64(after, mips) == now.levels[l].tiled_offset);
        }
        CHECK(now.tiled_size <= rd32(after, i + 0x50));
        CHECK(rd64(after, mips) + rd32(after, i + 0x50) <= t.start + t.image);
        // Texel for texel, each new level is the old level one down
        bool same = true;
        for (uint32_t l = 0; l + 1 < t.levels; l++) {
            const auto a = texels(after, 0, t, l), b = texels(before, 0, t, l + 1);
            same &= !a.empty() && a == b;
        }
        CHECK(same);
        // Level 0's bytes are zeros now
        const uint64_t size0 = t.layout.levels[1].tiled_offset;
        CHECK(after.find_first_not_of('\0', t.start) >= t.start + size0);
        std::printf(" %ux%u -> %ux%u, %u -> %u levels, %llu bytes of %u dropped\n", t.w, t.h, t.w >> 1, t.h >> 1,
                    t.levels, t.levels - 1, (unsigned long long)size0, t.image);
    }
    // Run again: each taken one is taken again (another level down); nothing else changes.
    std::string twice = after;
    np::TextureShrinkStats st2;
    CHECK(np::shrink_bntx(reinterpret_cast<uint8_t*>(twice.data()), twice.size(), {}, st2) >= 1);

    // Damaged or not understood: nothing at all is changed
    std::string bad = before;
    wr(bad, tex[0].info + 0x70, bad.size() + 64, 8);  // a mip offset table out of the file
    np::TextureShrinkStats st3;
    CHECK(np::shrink_bntx(reinterpret_cast<uint8_t*>(bad.data()), bad.size(), {}, st3) == 0);
    std::string odd = before;  // level 2's offset not where the layout puts it: that texture only is left
    const uint64_t mips0 = rd64(odd, tex[0].info + 0x70);
    wr(odd, mips0 + 16, rd64(odd, mips0 + 16) + 512, 8);
    std::string odd_before = odd;
    np::TextureShrinkStats st4;
    CHECK(np::shrink_bntx(reinterpret_cast<uint8_t*>(odd.data()), odd.size(), {}, st4) == expected - 1);
    CHECK(odd.compare(tex[0].start, tex[0].image, odd_before, tex[0].start, tex[0].image) == 0);
    std::string cut = before.substr(0, before.size() - 1);  // shorter than its header says
    np::TextureShrinkStats st5;
    CHECK(np::shrink_bntx(reinterpret_cast<uint8_t*>(cut.data()), cut.size(), {}, st5) == 0);
}

void test_archive() {
    std::vector<Tex> tex = textures();
    const std::string bntx = make_bntx(tex);
    size_t at = 0;
    const std::string raw = model_archive(bntx, at);
    const std::string zs = zstd(raw, 19);  // the game's files are packed hard
    std::string out;
    np::TextureShrinkStats st;
    CHECK(np::shrink_zs(zs, out, {}, st));
    CHECK(st.files == 1 && st.files_changed == 1);
    const std::string back = unzstd(out);
    CHECK(back.size() == raw.size());
    CHECK(back.compare(0, at, raw, 0, at) == 0);  // around the BNTX, as it was
    CHECK(back.compare(at + bntx.size(), std::string::npos, raw, at + bntx.size(), std::string::npos) == 0);
    std::string expect = bntx;
    np::TextureShrinkStats ignored;
    np::shrink_bntx(reinterpret_cast<uint8_t*>(expect.data()), expect.size(), {}, ignored);
    CHECK(back.compare(at, bntx.size(), expect) == 0);
    const double saved = 1.0 - double(out.size()) / double(zs.size());
    std::printf("model archive: %zu bytes unpacked, %zu packed -> %zu packed (%.1f%% saved); textures %llu -> %llu "
                "bytes (%.1f%% of their data dropped)\n", raw.size(), zs.size(), out.size(), saved * 100,
                (unsigned long long)st.texture_bytes, (unsigned long long)(st.texture_bytes - st.texture_bytes_dropped),
                100.0 * double(st.texture_bytes_dropped) / double(st.texture_bytes));
    // The levels 0 dropped are gone from the packed file, about all of them (the noise in them did not pack at all)
    CHECK(double(zs.size() - out.size()) > 0.97 * double(st.texture_bytes_dropped));

    // Nothing to take: false, nothing written
    std::vector<Tex> small = {tex[4], tex[5]};
    const std::string zs2 = zstd(model_archive(make_bntx(small), at), 19);
    std::string out2 = "untouched";
    np::TextureShrinkStats st2;
    CHECK(!np::shrink_zs(zs2, out2, {}, st2) && out2 == "untouched" && st2.files_changed == 0);
    CHECK(!np::shrink_zs("not zstd at all", out2, {}, st2) && out2 == "untouched");

    CHECK(np::texture_file_candidate("Model/Fish_Bass.Nin_NX_NVN.zs"));
    CHECK(!np::texture_file_candidate("Layout/Map.Nin_NX_NVN.zs"));
    CHECK(!np::texture_file_candidate("Model/readme.txt"));
}

// romfs.pak with a transform (textures.h's way in): the entries it changes get their new bytes and sizes, the index is
// right, and a pack without one is the plain one.
void test_pak() {
    const fs::path dir = fs::current_path() / "prepare_textures_test.tmp";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "romfs" / "Model", ec);
    auto put = [](const fs::path& p, const std::string& s) {
        FILE* f = std::fopen(p.string().c_str(), "wb");
        std::fwrite(s.data(), 1, s.size(), f);
        std::fclose(f);
    };
    auto get = [](const fs::path& p) {
        std::string s;
        if (FILE* f = std::fopen(p.string().c_str(), "rb")) {
            char b[4096];
            for (size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
            std::fclose(f);
        }
        return s;
    };
    for (int k = 0; k < 40; k++)  // more than the workers, and further ahead than they may read
        put(dir / "romfs" / "Model" / ("M" + std::to_string(100 + k) + ".Nin_NX_NVN.zs"), std::string(1000 + k, char('a' + k % 26)));
    put(dir / "romfs" / "Model" / "Keep.Nin_NX_NVN.zs", std::string(777, 'k'));
    put(dir / "romfs" / "Z.txt", "zzz");
    np::RomfsPakLayout l;
    std::string e;
    CHECK(np::romfs_pak_layout((dir / "romfs").string(), l, e));
    const np::RomfsPakLayout plain = l;
    CHECK(l.files.size() == 42);
    np::RomfsPakTransform t;
    t.want = [](const np::RomfsPakEntry& x) { return np::texture_file_candidate(x.path); };
    t.apply = [](const np::RomfsPakEntry& x, const std::string& in, std::string& out) {
        if (x.path.find("Keep") != std::string::npos) return false;
        out = "small:" + std::to_string(in.size());
        return true;
    };
    t.threads = 4, t.ahead_bytes = 3000;
    const np::PakResult r = np::write_romfs_pak(l, (dir / "romfs.pak").string(), {}, &t);
    CHECK(r.ok && r.bytes == l.size && fs::file_size(dir / "romfs.pak", ec) == l.size);
    const std::string pak = get(dir / "romfs.pak");
    CHECK(pak.compare(0, 4, "NXRP") == 0);
    // the index as the runtime reads it: u16 path length, path, u64 offset, u64 size
    size_t at = 12;
    bool right = pak.size() == l.size;
    for (const np::RomfsPakEntry& x : l.files) {
        const uint16_t n = rd16(pak, at);
        right &= pak.compare(at + 2, n, x.path) == 0;
        const uint64_t off = rd64(pak, at + 2 + n), size = rd64(pak, at + 10 + n);
        right &= off == x.offset && size == x.size && off % 16 == 0;
        const std::string want = x.path.find("Keep") != std::string::npos ? std::string(777, 'k')
                                 : x.path == "Z.txt"                        ? std::string("zzz")
                                     : "small:" + std::to_string(fs::file_size(dir / "romfs" / x.path, ec));
        right &= pak.compare(size_t(off), size_t(size), want) == 0;
        at += 18 + n;
    }
    CHECK(right);
    // without a transform: what write_romfs_pak(folder) writes
    np::RomfsPakLayout p2 = plain;
    CHECK(np::write_romfs_pak(p2, (dir / "plain.pak").string()).ok);
    CHECK(np::write_romfs_pak((dir / "romfs").string(), (dir / "folder.pak").string()).ok);
    CHECK(get(dir / "plain.pak") == get(dir / "folder.pak") && fs::file_size(dir / "plain.pak", ec) == plain.size);
    // cancelled while the workers run: no pack, and nothing left running
    std::atomic<bool> stop{false};
    np::PakOptions po;
    po.cancel = &stop;
    np::RomfsPakTransform slow = t;
    slow.apply = [&](const np::RomfsPakEntry&, const std::string&, std::string& out) {
        stop = true;
        out = "x";
        return true;
    };
    np::RomfsPakLayout p3 = plain;
    const np::PakResult rc = np::write_romfs_pak(p3, (dir / "cut.pak").string(), po, &slow);
    CHECK(!rc.ok && rc.cancelled && !fs::exists(dir / "cut.pak", ec) && !fs::exists(dir / "cut.pak.part", ec));
    fs::remove_all(dir, ec);
}

}  // namespace

int main() {
    test_bntx();
    test_archive();
    test_pak();
    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::printf("ok\n");
    return failures ? 1 : 0;
}
