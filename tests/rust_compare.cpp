// The C++ and the Rust (rust/dodo_rs) side by side: texture untiling (nvn_tiling.cpp), ASTC decoding (nvn_astc.cpp)
// and BC decoding (nvn_bc_decode.h) against their Rust twins. Built by CMake with -DNX_TESTS=ON and NX_RUST
// (rust/rust.cmake), the C++ without NX_HAVE_RUST (its own paths) and with the player's CPU flags.
//
//   rust_compare --test
//       the same bytes from both, on thousands of synthetic inputs (random data, edge sizes, every block footprint,
//       mip chains and arrays), with the Rust spread over its pool and on one thread; and short buffers refused.
//   rust_compare --bench [--quick] [name filter]
//       times both on synthetic workloads (a scene load's textures), median of several runs, and prints a Markdown
//       table: the C++ as the player runs it, the Rust on one thread and on its pool (NX_RUST_THREADS).
#define _CRT_SECURE_NO_WARNINGS
#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "dodo_rs.h"
#include "nvn_astc.h"
#include "nvn_bc_decode.h"
#include "nvn_tiling.h"

using namespace nx::nvn;

namespace {

int g_failed = 0;
uint64_t g_cases = 0;

void fail(const std::string& what) {
    if (g_failed++ < 20) std::printf("MISMATCH: %s\n", what.c_str());
}

std::vector<uint8_t> random_bytes(std::mt19937_64& rng, size_t n) {
    std::vector<uint8_t> v(n);
    size_t k = 0;
    for (; k + 8 <= n; k += 8) {
        uint64_t x = rng();
        std::memcpy(v.data() + k, &x, 8);
    }
    for (; k < n; k++) v[k] = uint8_t(rng());
    return v;
}

std::vector<DodoLevel> dodo_levels(const TextureLayout& t) {
    std::vector<DodoLevel> out;
    for (const LinearLevel& l : t.levels)
        out.push_back({l.offset, l.layer_size, l.tiled_offset, l.width_blocks, l.height_blocks, l.block_height_gobs});
    return out;
}

// ---- tiling -------------------------------------------------------------------------------------------------------

void test_tiling(std::mt19937_64& rng) {
    const uint32_t bpbs[] = {1, 2, 4, 8, 12, 16};
    // One level of up to 9 slices, as deswizzle_block_linear.
    for (int iter = 0; iter < 3000; iter++) {
        uint32_t bpb = bpbs[rng() % 6];
        uint32_t w = 1 + uint32_t(rng() % (iter < 1500 ? 40 : 600)), h = 1 + uint32_t(rng() % (iter < 1500 ? 40 : 600));
        uint32_t d = iter % 4 == 0 ? 1 + uint32_t(rng() % 9) : 1;
        uint32_t bh = 1u << (rng() % 6), bd = d > 1 ? 1u << (rng() % 4) : 1;
        if (iter % 50 == 0) bh = 3 + uint32_t(rng() % 60);  // not a power of two: rounded down by both
        std::vector<uint8_t> src = random_bytes(rng, block_linear_size(w, h, d, bpb, bh, bd));
        std::vector<uint8_t> want(uint64_t(w) * bpb * h * d, 0xCD), got(want.size(), 0xCD);
        deswizzle_block_linear(src.data(), want.data(), w, h, d, bpb, bh, bd);
        int r = dodo_deswizzle_block_linear(src.data(), src.size(), got.data(), got.size(), w, h, d, bpb, bh, bd);
        g_cases++;
        if (r != 0 || got != want)
            fail("deswizzle_block_linear " + std::to_string(w) + "x" + std::to_string(h) + "x" + std::to_string(d) +
                 " bpb " + std::to_string(bpb) + " bh " + std::to_string(bh) + " bd " + std::to_string(bd));
    }
    // Whole textures (mip chains, arrays), as deswizzle_layout: the gaps between levels left as they were.
    struct Fmt {
        uint32_t bw, bh, bytes;
    };
    const Fmt fmts[] = {{1, 1, 4}, {1, 1, 1}, {1, 1, 8}, {1, 1, 16}, {4, 4, 8}, {4, 4, 16}, {6, 5, 16}, {8, 8, 16},
                        {1, 1, 12}, {1, 1, 2}};
    for (int iter = 0; iter < 1500; iter++) {
        const Fmt f = fmts[rng() % (sizeof fmts / sizeof fmts[0])];
        uint32_t w = 1 + uint32_t(rng() % (iter < 1000 ? 300 : 2100)), h = 1 + uint32_t(rng() % (iter < 1000 ? 300 : 1100));
        uint32_t layers = iter % 3 == 0 ? 1 + uint32_t(rng() % 7) : 1, levels = 1 + uint32_t(rng() % 13);
        uint32_t bh0 = iter % 2 ? 0 : 1u << (rng() % 6);
        TextureLayout t = block_linear_layout(w, h, layers, levels, f.bw, f.bh, f.bytes, bh0);
        if (t.levels.empty()) continue;
        std::vector<uint8_t> tiled = random_bytes(rng, t.tiled_size);
        std::vector<uint8_t> want(t.linear_size, 0x5A), got(t.linear_size, 0x5A);
        deswizzle_layout(tiled.data(), t, f.bytes, want.data());
        std::vector<DodoLevel> lv = dodo_levels(t);
        int r = dodo_deswizzle_levels(tiled.data(), tiled.size(), got.data(), got.size(), lv.data(), lv.size(), t.layers,
                                      t.tiled_layer_stride, f.bytes);
        g_cases++;
        if (r != 0 || got != want)
            fail("deswizzle_layout " + std::to_string(w) + "x" + std::to_string(h) + " layers " +
                 std::to_string(layers) + " levels " + std::to_string(levels) + " bytes " + std::to_string(f.bytes));
        // Refused, not read past: a tiled buffer one byte short, a linear one one byte short.
        if (iter % 25 == 0) {
            g_cases++;
            if (dodo_deswizzle_levels(tiled.data(), tiled.size() - 1, got.data(), got.size(), lv.data(), lv.size(),
                                      t.layers, t.tiled_layer_stride, f.bytes) == 0 ||
                dodo_deswizzle_levels(tiled.data(), tiled.size(), got.data(), got.size() - 1, lv.data(), lv.size(),
                                      t.layers, t.tiled_layer_stride, f.bytes) == 0)
                fail("short buffers accepted");
        }
    }
}

// ---- ASTC ---------------------------------------------------------------------------------------------------------

const uint32_t kAstcSizes[][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6},
                                  {10, 8}, {10, 10}, {12, 10}, {12, 12}};

// Blocks that decode (no error colour) for a footprint: random bits, kept when the C++ decodes them. Real encoders
// pick from fewer modes, but every mode the decoder handles is exercised.
std::vector<uint8_t> valid_astc_blocks(std::mt19937_64& rng, size_t count, uint32_t bw, uint32_t bh) {
    std::vector<uint8_t> out;
    out.reserve(count * 16);
    uint8_t texels[12 * 12 * 4];
    while (out.size() < count * 16) {
        uint8_t b[16];
        uint64_t a = rng(), c = rng();
        std::memcpy(b, &a, 8), std::memcpy(b + 8, &c, 8);
        if ((b[0] & 0xFF) == 0xFC && (b[1] & 1) == 1) continue;  // void extent: rare in real data, too cheap here
        if (astc_decode_block(b, bw, bh, false, texels)) out.insert(out.end(), b, b + 16);
    }
    return out;
}

void test_astc(std::mt19937_64& rng) {
    for (const auto& fp : kAstcSizes) {
        const uint32_t bw = fp[0], bh = fp[1];
        for (int iter = 0; iter < 60; iter++) {
            uint32_t w = 1 + uint32_t(rng() % (iter < 40 ? 64 : 700)), h = 1 + uint32_t(rng() % (iter < 40 ? 64 : 500));
            uint32_t slices = iter % 5 == 0 ? 1 + uint32_t(rng() % 4) : 1;
            bool srgb = rng() & 1;
            uint64_t n = uint64_t((w + bw - 1) / bw) * ((h + bh - 1) / bh) * slices;
            // Half the images from random bits (mostly invalid blocks: the error paths), half from blocks that decode.
            std::vector<uint8_t> blocks = iter % 2 ? random_bytes(rng, n * 16) : valid_astc_blocks(rng, n, bw, bh);
            std::vector<uint8_t> want(uint64_t(w) * h * slices * 4, 0x11), got(want.size(), 0x11);
            uint64_t bad_want = astc_decode_image(blocks.data(), w, h, slices, bw, bh, srgb, want.data()), bad_got = ~0ull;
            int r = dodo_astc_decode_image(blocks.data(), blocks.size(), w, h, slices, bw, bh, srgb, got.data(), got.size(),
                                           &bad_got);
            g_cases++;
            if (r != 0 || got != want || bad_got != bad_want)
                fail("astc " + std::to_string(bw) + "x" + std::to_string(bh) + " image " + std::to_string(w) + "x" +
                     std::to_string(h) + "x" + std::to_string(slices) + (srgb ? " srgb" : ""));
        }
        // Block by block over many random blocks: each a 1-block image of the footprint.
        std::vector<uint8_t> blocks = random_bytes(rng, 20000 * 16);
        std::vector<uint8_t> valid = valid_astc_blocks(rng, 20000, bw, bh);
        blocks.insert(blocks.end(), valid.begin(), valid.end());
        for (int srgb = 0; srgb < 2; srgb++) {
            uint32_t n = uint32_t(blocks.size() / 16);
            std::vector<uint8_t> want(uint64_t(n) * bw * bh * 4), got(want.size());
            // n blocks in one row: an image n * bw wide.
            astc_decode_image(blocks.data(), n * bw, bh, 1, bw, bh, srgb, want.data());
            int r = dodo_astc_decode_image(blocks.data(), blocks.size(), n * bw, bh, 1, bw, bh, srgb, got.data(),
                                           got.size(), nullptr);
            g_cases += n;
            if (r != 0 || got != want) fail("astc " + std::to_string(bw) + "x" + std::to_string(bh) + " block sweep");
        }
    }
    // Refused: a footprint the decoder does not take, a short buffer.
    std::vector<uint8_t> blocks(16 * 4), out(8 * 8 * 4);
    g_cases++;
    if (dodo_astc_decode_image(blocks.data(), blocks.size(), 8, 8, 1, 1, 4, 0, out.data(), out.size(), nullptr) == 0 ||
        dodo_astc_decode_image(blocks.data(), blocks.size() - 1, 8, 8, 1, 4, 4, 0, out.data(), out.size(), nullptr) == 0)
        fail("astc: bad parameters accepted");
}

// ---- BC -----------------------------------------------------------------------------------------------------------

const BcKind kBcKinds[] = {kBc1, kBc1a, kBc2, kBc3, kBc4, kBc4s, kBc5, kBc5s, kBc7};
const char* bc_name(BcKind k) {
    static const char* names[] = {"", "BC1", "BC1A", "BC2", "BC3", "BC4", "BC4S", "BC5", "BC5S", "BC7", "BC6"};
    return names[k];
}
uint32_t bc_block_bytes(BcKind k) { return k == kBc1 || k == kBc1a || k == kBc4 || k == kBc4s ? 8 : 16; }

void test_bc(std::mt19937_64& rng) {
    for (BcKind k : kBcKinds) {
        for (int iter = 0; iter < 200; iter++) {
            uint32_t w = 1 + uint32_t(rng() % (iter < 150 ? 70 : 1100)), h = 1 + uint32_t(rng() % (iter < 150 ? 70 : 600));
            uint32_t slices = iter % 6 == 0 ? 1 + uint32_t(rng() % 4) : 1;
            uint64_t n = uint64_t((w + 3) / 4) * ((h + 3) / 4) * slices;
            std::vector<uint8_t> blocks = random_bytes(rng, n * bc_block_bytes(k));
            if (iter % 7 == 0)  // BC7 mode 8 (reserved) and BC1 c0 <= c1 now and then
                for (uint64_t b = 0; b < n; b += 3) blocks[b * bc_block_bytes(k)] = 0;
            std::vector<uint8_t> want(uint64_t(w) * h * slices * bc_kind_texel_bytes(k), 0x33), got(want.size(), 0x33);
            bc_decode_blocks(k, blocks.data(), w, h, slices, want.data());
            int r = dodo_bc_decode(k, blocks.data(), blocks.size(), w, h, slices, got.data(), got.size());
            g_cases++;
            if (r != 0 || got != want)
                fail(std::string(bc_name(k)) + " " + std::to_string(w) + "x" + std::to_string(h) + "x" +
                     std::to_string(slices));
        }
    }
    std::vector<uint8_t> blocks(16 * 4), out(8 * 8 * 4);
    g_cases++;
    if (dodo_bc_decode(kBc6, blocks.data(), blocks.size(), 8, 8, 1, out.data(), out.size()) == 0 ||
        dodo_bc_decode(kBc7, blocks.data(), blocks.size() - 1, 8, 8, 1, out.data(), out.size()) == 0)
        fail("bc: bad parameters accepted");
}

int run_tests() {
    std::printf("%s, %u threads\n", dodo_rs_version(), dodo_rs_threads());
    for (int parallel = 1; parallel >= 0; parallel--) {
        dodo_rs_set_parallel(parallel);
        std::mt19937_64 rng(20261215 + parallel);
        uint64_t before = g_cases;
        test_tiling(rng);
        std::printf("tiling (%s): %" PRIu64 " cases\n", parallel ? "pool" : "one thread", g_cases - before);
        before = g_cases;
        test_bc(rng);
        std::printf("bc (%s): %" PRIu64 " cases\n", parallel ? "pool" : "one thread", g_cases - before);
        before = g_cases;
        test_astc(rng);
        std::printf("astc (%s): %" PRIu64 " cases (blocks)\n", parallel ? "pool" : "one thread", g_cases - before);
    }
    dodo_rs_set_parallel(1);
    std::printf("%s: %" PRIu64 " cases, %d mismatches\n", g_failed ? "FAILED" : "ok", g_cases, g_failed);
    return g_failed ? 1 : 0;
}

// ---- benchmarks ---------------------------------------------------------------------------------------------------

double median_ms(int runs, const std::function<void()>& f) {
    std::vector<double> t;
    f();  // warm: page faults of the output, the pool's threads
    for (int k = 0; k < runs; k++) {
        auto t0 = std::chrono::steady_clock::now();
        f();
        t.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    std::sort(t.begin(), t.end());
    return t[t.size() / 2];
}

struct Row {
    std::string name;
    double mb = 0;  // output
    double cpp = 0, rust1 = 0, rustn = 0;
    double cpp1 = 0;  // the C++ on one thread, where it has threads of its own (ASTC); else = cpp
};

void print_rows(const std::vector<Row>& rows) {
    std::printf("\n| Workload | Output MB | C++ as shipped ms | C++ 1 thread ms | Rust 1 thread ms | Rust pool ms | "
                "Rust 1T vs C++ 1T | Rust pool vs C++ as shipped |\n");
    std::printf("|---|---:|---:|---:|---:|---:|---:|---:|\n");
    for (const Row& r : rows) {
        const double cpp1 = r.cpp1 ? r.cpp1 : r.cpp;
        std::printf("| %s | %.1f | %.2f | %.2f | %.2f | %.2f | %.2fx | %.2fx |\n", r.name.c_str(), r.mb, r.cpp, cpp1,
                    r.rust1, r.rustn, cpp1 / r.rust1, r.cpp / r.rustn);
    }
}

struct Tex {
    uint32_t w, h, layers, levels, bw, bh, bytes;
};

Row bench_tiling(const char* name, const std::vector<Tex>& set, int runs) {
    std::mt19937_64 rng(7);
    struct Item {
        TextureLayout t;
        uint32_t bytes;
        std::vector<uint8_t> tiled, out;
        std::vector<DodoLevel> lv;
    };
    std::vector<Item> items;
    double mb = 0;
    for (const Tex& x : set) {
        Item it{block_linear_layout(x.w, x.h, x.layers, x.levels, x.bw, x.bh, x.bytes), x.bytes, {}, {}, {}};
        it.tiled = random_bytes(rng, it.t.tiled_size);
        it.out.assign(it.t.linear_size, 0);
        it.lv = dodo_levels(it.t);
        mb += double(it.t.linear_size) / 1e6;
        items.push_back(std::move(it));
    }
    Row r{name, mb};
    r.cpp = median_ms(runs, [&] {
        for (Item& it : items) deswizzle_layout(it.tiled.data(), it.t, it.bytes, it.out.data());
    });
    auto rust = [&] {
        for (Item& it : items)
            dodo_deswizzle_levels(it.tiled.data(), it.tiled.size(), it.out.data(), it.out.size(), it.lv.data(),
                                  it.lv.size(), it.t.layers, it.t.tiled_layer_stride, it.bytes);
    };
    dodo_rs_set_parallel(0);
    r.rust1 = median_ms(runs, rust);
    dodo_rs_set_parallel(1);
    r.rustn = median_ms(runs, rust);
    return r;
}

Row bench_astc(const char* name, uint32_t w, uint32_t h, uint32_t bw, uint32_t bh, int count, int runs) {
    std::mt19937_64 rng(11);
    uint64_t n = uint64_t((w + bw - 1) / bw) * ((h + bh - 1) / bh);
    std::vector<uint8_t> blocks = valid_astc_blocks(rng, n, bw, bh), out(uint64_t(w) * h * 4);
    Row r{name, double(out.size()) * count / 1e6};
    r.cpp = median_ms(runs, [&] {
        for (int k = 0; k < count; k++) astc_decode_image(blocks.data(), w, h, 1, bw, bh, true, out.data());
    });
    // The C++ on one thread: the image a block row at a time (each call under its threads' threshold).
    const uint32_t bx = (w + bw - 1) / bw;
    r.cpp1 = median_ms(runs, [&] {
        for (int k = 0; k < count; k++)
            for (uint32_t y = 0; y < h; y += bh)
                astc_decode_image(blocks.data() + uint64_t(y / bh) * bx * 16, w, std::min(bh, h - y), 1, bw, bh, true,
                                  out.data() + uint64_t(y) * w * 4);
    });
    auto rust = [&] {
        for (int k = 0; k < count; k++)
            dodo_astc_decode_image(blocks.data(), blocks.size(), w, h, 1, bw, bh, 1, out.data(), out.size(), nullptr);
    };
    dodo_rs_set_parallel(0);
    r.rust1 = median_ms(runs, rust);
    dodo_rs_set_parallel(1);
    r.rustn = median_ms(runs, rust);
    return r;
}

Row bench_bc(const char* name, BcKind k, uint32_t w, uint32_t h, int count, int runs) {
    std::mt19937_64 rng(13);
    uint64_t n = uint64_t((w + 3) / 4) * ((h + 3) / 4);
    std::vector<uint8_t> blocks = random_bytes(rng, n * bc_block_bytes(k)), out(uint64_t(w) * h * bc_kind_texel_bytes(k));
    Row r{name, double(out.size()) * count / 1e6};
    r.cpp = median_ms(runs, [&] {
        for (int i = 0; i < count; i++) bc_decode_blocks(k, blocks.data(), w, h, 1, out.data());
    });
    auto rust = [&] {
        for (int i = 0; i < count; i++) dodo_bc_decode(k, blocks.data(), blocks.size(), w, h, 1, out.data(), out.size());
    };
    dodo_rs_set_parallel(0);
    r.rust1 = median_ms(runs, rust);
    dodo_rs_set_parallel(1);
    r.rustn = median_ms(runs, rust);
    return r;
}

int run_bench(bool quick, const char* only) {
    auto want = [&](const char* name) { return !only || std::strstr(name, only); };
    const int runs = quick ? 3 : 15;
    std::printf("%s, %u threads in the pool; C++ ASTC: its own threads (min(6, hardware threads / 2) for 8192+ "
                "blocks); hardware threads: %u\n",
                dodo_rs_version(), dodo_rs_threads(), std::thread::hardware_concurrency());
    std::vector<Row> rows;
    // A scene load's textures (sizes as the game's BNTX textures run: a few big ones with mips, many small).
    std::vector<Tex> scene;
    for (int k = 0; k < 4; k++) scene.push_back({2048, 2048, 1, 12, 4, 4, 16});  // BC7/ASTC-class, full mips
    for (int k = 0; k < 8; k++) scene.push_back({1024, 1024, 1, 11, 4, 4, 8});   // BC1
    for (int k = 0; k < 2; k++) scene.push_back({1920, 1080, 1, 1, 1, 1, 4});   // RGBA8 screen-sized
    scene.push_back({512, 512, 6, 10, 1, 1, 8});                                // RGBA16F cube map
    for (int k = 0; k < 40; k++) scene.push_back({256, 256, 1, 9, 4, 4, 16});   // small ones
    if (want("untile: scene load (55 textures, mips, a cube map)")) rows.push_back(bench_tiling("untile: scene load (55 textures, mips, a cube map)", scene, runs));
    if (want("untile: one 4096x4096 RGBA8")) rows.push_back(bench_tiling("untile: one 4096x4096 RGBA8", {{4096, 4096, 1, 1, 1, 1, 4}}, runs));
    if (want("untile: one 1920x1080 RGBA8 (render target size)")) rows.push_back(bench_tiling("untile: one 1920x1080 RGBA8 (render target size)", {{1920, 1080, 1, 1, 1, 1, 4}}, runs));
    std::vector<Tex> small;
    for (int k = 0; k < 200; k++) small.push_back({64, 64, 1, 7, 1, 1, 4});
    if (want("untile: 200 small 64x64 RGBA8 (below the pool's threshold)")) rows.push_back(bench_tiling("untile: 200 small 64x64 RGBA8 (below the pool's threshold)", small, runs));
    if (want("ASTC: scene load mix")) {
        // 2 big 6x5 key-art textures, 12 at 1024x1024 4x4 (threaded by the C++), 120 at 256x256 4x4 and 8x8 (not).
        Row mix{"ASTC: scene load mix (134 textures, 4x4/6x5/8x8)"};
        for (Row r : {bench_astc("", 2048, 2048, 6, 5, 2, runs), bench_astc("", 1024, 1024, 4, 4, 12, runs),
                      bench_astc("", 256, 256, 4, 4, 80, runs), bench_astc("", 256, 256, 8, 8, 40, runs)})
            mix.mb += r.mb, mix.cpp += r.cpp, mix.cpp1 += r.cpp1, mix.rust1 += r.rust1, mix.rustn += r.rustn;
        rows.push_back(mix);
    }
    if (want("ASTC 6x5 2048x2048 sRGB (title art class)")) rows.push_back(bench_astc("ASTC 6x5 2048x2048 sRGB (title art class)", 2048, 2048, 6, 5, 1, runs));
    if (want("ASTC 4x4 1024x1024 sRGB")) rows.push_back(bench_astc("ASTC 4x4 1024x1024 sRGB", 1024, 1024, 4, 4, 1, runs));
    if (want("ASTC 8x8 2048x2048 sRGB")) rows.push_back(bench_astc("ASTC 8x8 2048x2048 sRGB", 2048, 2048, 8, 8, 1, runs));
    if (want("ASTC 4x4 128x128 x50 (below the C++ threads' threshold)")) rows.push_back(bench_astc("ASTC 4x4 128x128 x50 (below the C++ threads' threshold)", 128, 128, 4, 4, 50, runs));
    if (want("BC7 2048x2048")) rows.push_back(bench_bc("BC7 2048x2048", kBc7, 2048, 2048, 1, runs));
    if (want("BC1 2048x2048")) rows.push_back(bench_bc("BC1 2048x2048", kBc1, 2048, 2048, 1, runs));
    if (want("BC3 1024x1024 x4")) rows.push_back(bench_bc("BC3 1024x1024 x4", kBc3, 1024, 1024, 4, runs));
    if (want("BC5 1024x1024 x4 (normal maps)")) rows.push_back(bench_bc("BC5 1024x1024 x4 (normal maps)", kBc5, 1024, 1024, 4, runs));
    if (want("BC7 256x256 x40")) rows.push_back(bench_bc("BC7 256x256 x40", kBc7, 256, 256, 40, runs));
    print_rows(rows);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::strcmp(argv[1], "--test") == 0) return run_tests();
    if (argc >= 2 && std::strcmp(argv[1], "--bench") == 0) {
        const bool quick = argc >= 3 && std::strcmp(argv[2], "--quick") == 0;
        return run_bench(quick, argc >= 3 + int(quick) ? argv[2 + int(quick)] : nullptr);
    }
    std::printf("usage: rust_compare --test | --bench [--quick] [name filter]\n");
    return 2;
}
