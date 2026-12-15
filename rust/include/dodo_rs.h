/* dodo_rs: Project Dodo's Rust code, through a C ABI (rust/dodo_rs/src/ffi.rs). README "Rust".
 *
 * Each function is a faster, parallel twin of a C++ function of the runtime, with bit-identical output
 * (tests/rust_compare.cpp checks it): the C++ stays, and is used when the library is not built in (NX_RUST=OFF at
 * configure time, or no cargo), when NX_RUST=0 is set in the environment (dodo_rs_enabled), and whenever a function
 * here returns nonzero (bad parameters, buffers too small, or an internal error caught at the boundary): nothing is
 * then promised about what was written, and the C++ does the whole job again.
 *
 * Every pointer comes with its length in bytes. Nothing is kept after a call returns; the calls are thread-safe.
 */
#ifndef DODO_RS_H
#define DODO_RS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Whether the Rust paths are on: 1 unless the environment's NX_RUST is "0", "off" or "false" (read once). */
int dodo_rs_enabled(void);

/* Threads of the pool the functions below share (NX_RUST_THREADS, else one per logical CPU; made at first use). */
uint32_t dodo_rs_threads(void);

/* Benchmarks and tests: 0 runs every call on the calling thread, 1 (the default) spreads big ones over the pool. */
void dodo_rs_set_parallel(int on);

/* The library's version, e.g. "dodo_rs 0.1.0 (x86_64, x86-64-v3)". Static storage. */
const char* dodo_rs_version(void);

/* ---- Maxwell block-linear untiling (runtime/src/nvn/nvn_tiling.h) ------------------------------------------- */

/* One mip level, as nx::nvn::LinearLevel (block counts; offsets in bytes). */
typedef struct DodoLevel {
    uint64_t offset;       /* of layer 0 in dst */
    uint64_t layer_size;   /* width_blocks * height_blocks * bytes_per_block */
    uint64_t tiled_offset; /* of layer 0 in tiled */
    uint32_t width_blocks;
    uint32_t height_blocks;
    uint32_t block_height_gobs;
} DodoLevel;

/* nx::nvn::deswizzle_layout: every level of every layer, layer k of a level at tiled + k * tiled_layer_stride +
 * tiled_offset, into dst + offset + k * layer_size. Those ranges of dst must come in that order (level by level,
 * a level's layers back to back) without overlapping, as block_linear_layout() lays them out. 0: done. */
int dodo_deswizzle_levels(const uint8_t* tiled, size_t tiled_len, uint8_t* dst, size_t dst_len,
                          const DodoLevel* levels, size_t level_count, uint32_t layers, uint64_t tiled_layer_stride,
                          uint32_t bytes_per_block);

/* nx::nvn::deswizzle_block_linear: one level of `depth` slices. 0: done. */
int dodo_deswizzle_block_linear(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len,
                                uint32_t width_blocks, uint32_t height_blocks, uint32_t depth,
                                uint32_t bytes_per_block, uint32_t block_height_gobs, uint32_t block_depth_gobs);

/* ---- ASTC LDR decoding (runtime/src/nvn/nvn_astc.h) --------------------------------------------------------- */

/* nx::nvn::astc_decode_image: rows of ceil(width / bw) 16-byte blocks, `slices` images, into RGBA8 rows of `width`
 * texels. *invalid (may be null): the blocks decoded to the error colour. 0: done. */
int dodo_astc_decode_image(const uint8_t* blocks, size_t blocks_len, uint32_t width, uint32_t height,
                           uint32_t slices, uint32_t bw, uint32_t bh, int srgb, uint8_t* rgba, size_t rgba_len,
                           uint64_t* invalid);

/* ---- BC1-5, BC7 decoding (runtime/src/nvn/nvn_bc_decode.h) -------------------------------------------------- */

/* The kinds, numbered as nx::nvn::BcKind. */
enum {
    DODO_BC1 = 1,   /* RGBA8, index 3 black */
    DODO_BC1A = 2,  /* RGBA8, index 3 transparent */
    DODO_BC2 = 3,
    DODO_BC3 = 4,
    DODO_BC4 = 5,   /* R8 */
    DODO_BC4S = 6,  /* R8 SNORM */
    DODO_BC5 = 7,   /* RG8 */
    DODO_BC5S = 8,  /* RG8 SNORM */
    DODO_BC7 = 9
};

/* nx::nvn::bc_decode_blocks: rows of ceil(width / 4) blocks, `slices` images, into texel rows of `width`. 0: done. */
int dodo_bc_decode(uint32_t kind, const uint8_t* blocks, size_t blocks_len, uint32_t width, uint32_t height,
                   uint32_t slices, uint8_t* out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* DODO_RS_H */
