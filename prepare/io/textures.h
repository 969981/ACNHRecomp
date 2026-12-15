// Smaller textures (acnh_prepare --smaller-textures, off by default): a transform of the player's own RomFS files
// as they go into the game folder's romfs.pak, never of the extracted files themselves.
//
// The game's textures are BNTX (nn::gfx texture files), already in the GPU's block-linear layout: Model/*.Nin_NX_NVN.zs
// is zstd -> SARC -> BFRES, whose embedded files hold one BNTX. The game copies a BNTX's data block (BRTD) into an
// NVN memory pool as it is and makes each texture from its BRTI (size, mip levels, block height, the levels' offsets).
// A texture's level 1 and below are laid out exactly as levels 0 and below of a texture half as wide and high: the
// block height of each level is min(level 0's, what the level's rows need) (runtime/src/nvn/nvn_tiling.h), so the
// bytes after level 0 are such a texture as they are. Each texture taken is then
//   - described in its BRTI as that half-size texture: width, height, level count, block height (texture layout's low
//     nibble), image size, and the levels' offsets (each one level up; its data starts where level 1 did);
//   - and its level 0's bytes zeroed: they are no longer read, and zstd packs them to almost nothing.
// Nothing moves: the SARC, the BFRES and the BNTX keep every offset and size (the game's resource heaps, sized by
// ResourceSizeTable for the unpacked file, still fit), and the file is packed again with zstd. The disk saving is
// the zstd'd level 0; in memory the game's copy of the file is as large as before, but the textures the renderer makes
// (Vulkan images, the untiled copies) are a quarter of the size.
//
// Only what is fully understood is changed: a single 2D surface (depth 1, one layer, one sample), block-linear, of a
// known format, with at least two levels, both sides at least `min_side`, whose offsets and image size match the
// block-linear layout the runtime computes for it, and whose new start keeps the texture's alignment in the data
// block. Anything else in the file is left as it is, and a file with nothing changed is not packed again.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace nx::prepare {

struct TextureShrinkOptions {
    uint32_t min_side = 256;  // textures with both sides at least this (they become at least half)
    int zstd_level = 7;       // the files packed again
};

struct TextureShrinkStats {
    uint64_t files = 0, files_changed = 0;
    uint64_t textures = 0, textures_changed = 0;  // BRTIs seen, made half size
    uint64_t texture_bytes = 0, texture_bytes_dropped = 0;  // image bytes of the textures seen, of the levels 0 dropped
    uint64_t bytes_in = 0, bytes_out = 0;  // the files as they were, as they are written
    void add(const TextureShrinkStats& o);
};

// Whether a RomFS path ('/' separated, relative) is one the transform looks into: Model/<...>.zs.
bool texture_file_candidate(const std::string& rel_path);

// One BNTX at `data` (`size` bytes are readable from there): every texture that can be taken is made half size in
// place. Returns how many were.
uint32_t shrink_bntx(uint8_t* data, size_t size, const TextureShrinkOptions& opt, TextureShrinkStats& stats);

// Every BNTX in an unpacked file (a SARC's members, BFRES' embedded files: found by their header, each checked as a
// whole before anything in it is changed). Returns how many textures were made half size.
uint32_t shrink_textures_in(std::string& unpacked, const TextureShrinkOptions& opt, TextureShrinkStats& stats);

// A .zs file's bytes: unpacked, its textures made smaller, packed again into `out`. False (out untouched) when it is
// no zstd file, nothing in it was changed, or the result is not smaller; `stats` counts it either way.
bool shrink_zs(const std::string& in, std::string& out, const TextureShrinkOptions& opt, TextureShrinkStats& stats);

}  // namespace nx::prepare
