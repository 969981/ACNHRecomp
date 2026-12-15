//! Maxwell block-linear -> linear untiling, runtime/src/nvn/nvn_tiling.cpp's twin (docs/nvn/TILING.md).
//!
//! Inside a GOB (64 bytes x 8 rows) the byte at (x, y) sits at
//! `(x / 32) * 256 + (y / 2) * 64 + ((x / 16) % 2) * 32 + (y % 2) * 16 + x % 16`, so each 64-byte row of a GOB is four
//! contiguous 16-byte pieces, at 0, 32, 256 and 288 past the row's start. The output is cut into rows of GOBs (eight
//! linear rows of one level of one layer): each is a task of its own, reading its GOBs and writing only its rows.

use crate::pool;

pub const GOB_WIDTH: usize = 64;
pub const GOB_HEIGHT: usize = 8;
pub const GOB_SIZE: usize = 512;
const PIECE: [usize; 4] = [0, 32, 256, 288];

/// Below this many output bytes a texture is untiled on the calling thread.
const SPREAD_MIN_BYTES: u64 = 256 << 10;

/// The parameters do not describe what the buffers hold.
#[derive(Debug, PartialEq, Eq)]
pub struct BadLayout;

/// One mip level, as `nx::nvn::LinearLevel` (and `DodoLevel`).
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Level {
    pub offset: u64,
    pub layer_size: u64,
    pub tiled_offset: u64,
    pub width_blocks: u32,
    pub height_blocks: u32,
    pub block_height_gobs: u32,
}

/// log2 of a GOB count, a bad (non power of two) value rounded down and clamped to 1..32, as the C++ does.
pub fn gob_shift(gobs: u32) -> u32 {
    let mut s = 0;
    while s < 5 && (2u32 << s) <= gobs {
        s += 1;
    }
    s
}

fn row_start(y: usize) -> usize {
    (y >> 1) * 64 + (y & 1) * 16
}

/// Bytes the untiling of such a level reads (whole blocks of GOBs), or None on overflow.
pub fn block_linear_size(
    width_blocks: u32,
    height_blocks: u32,
    depth: u32,
    bytes_per_block: u32,
    block_height_gobs: u32,
    block_depth_gobs: u32,
) -> Option<u64> {
    let bh = 1u64 << gob_shift(block_height_gobs);
    let bd = 1u64 << gob_shift(block_depth_gobs);
    let gobs_x = (u64::from(width_blocks) * u64::from(bytes_per_block)).div_ceil(GOB_WIDTH as u64);
    gobs_x
        .checked_mul(u64::from(height_blocks).div_ceil(GOB_HEIGHT as u64 * bh))?
        .checked_mul(u64::from(depth).div_ceil(bd))?
        .checked_mul(GOB_SIZE as u64 * bh * bd)
}

/// Where the GOBs of one slice are.
struct Surface {
    src_base: usize,  // the slice's first GOB in the source
    pitch: usize,     // a linear row
    full_gobs: usize, // whole GOBs in a row
    tail: usize,      // bytes of the last, partial GOB of a row (0: none)
    block: usize,     // bytes of one block of GOBs
    block_row: usize, // bytes of a row of blocks
    bh_shift: u32,
}

impl Surface {
    /// Writes GOB row `gy` (up to eight linear rows: `dst.len() / pitch`) from `src`.
    fn gob_row(&self, src: &[u8], gy: usize, dst: &mut [u8]) {
        let rows = dst.len() / self.pitch;
        let mask = (1usize << self.bh_shift) - 1;
        let s0 = self.src_base + (gy >> self.bh_shift) * self.block_row + ((gy & mask) << 9);
        for gx in 0..self.full_gobs {
            let gob = &src[s0 + gx * self.block..][..GOB_SIZE];
            if rows == GOB_HEIGHT {
                copy_gob(gob, &mut dst[gx * GOB_WIDTH..], self.pitch);
            } else {
                copy_gob_part(gob, &mut dst[gx * GOB_WIDTH..], self.pitch, rows, GOB_WIDTH);
            }
        }
        if self.tail != 0 {
            let gob = &src[s0 + self.full_gobs * self.block..][..GOB_SIZE];
            copy_gob_part(gob, &mut dst[self.full_gobs * GOB_WIDTH..], self.pitch, rows, self.tail);
        }
    }
}

/// A whole GOB: eight rows of four 16-byte pieces.
#[inline(always)]
fn copy_gob(gob: &[u8], dst: &mut [u8], pitch: usize) {
    for y in 0..GOB_HEIGHT {
        let s = &gob[row_start(y)..][..304]; // the row's last piece ends 304 bytes past its start
        let d = &mut dst[y * pitch..][..GOB_WIDTH];
        d[0..16].copy_from_slice(&s[0..16]);
        d[16..32].copy_from_slice(&s[32..48]);
        d[32..48].copy_from_slice(&s[256..272]);
        d[48..64].copy_from_slice(&s[288..304]);
    }
}

/// The edges: `rows` < 8 at the bottom of a level, `bytes` < 64 at its right (not always a multiple of 16).
fn copy_gob_part(gob: &[u8], dst: &mut [u8], pitch: usize, rows: usize, bytes: usize) {
    for y in 0..rows {
        let s = &gob[row_start(y)..];
        let d = &mut dst[y * pitch..];
        for (p, &at) in PIECE.iter().enumerate() {
            if p * 16 >= bytes {
                break;
            }
            let n = (bytes - p * 16).min(16);
            d[p * 16..p * 16 + n].copy_from_slice(&s[at..at + n]);
        }
    }
}

fn to_usize(v: u64) -> Result<usize, BadLayout> {
    usize::try_from(v).map_err(|_| BadLayout)
}

/// A slice's geometry, checked against what the source holds from `src_base`.
fn surface(
    src_len: usize,
    src_base: u64,
    width_blocks: u32,
    bytes_per_block: u32,
    bh_shift: u32,
    bd_shift: u32,
    reads: u64,
) -> Result<Surface, BadLayout> {
    let pitch = u64::from(width_blocks) * u64::from(bytes_per_block);
    let full_gobs = pitch / GOB_WIDTH as u64;
    let tail = pitch % GOB_WIDTH as u64;
    let gobs_x = full_gobs + u64::from(tail != 0);
    let block = (GOB_SIZE as u64) << (bh_shift + bd_shift);
    let block_row = block.checked_mul(gobs_x).ok_or(BadLayout)?;
    if src_base.checked_add(reads).ok_or(BadLayout)? > src_len as u64 {
        return Err(BadLayout);
    }
    Ok(Surface {
        src_base: to_usize(src_base)?,
        pitch: to_usize(pitch)?,
        full_gobs: to_usize(full_gobs)?,
        tail: to_usize(tail)?,
        block: to_usize(block)?,
        block_row: to_usize(block_row)?,
        bh_shift,
    })
}

/// Cuts `dst` (pitch * height_blocks bytes of one slice) into its GOB rows, as tasks.
fn gob_row_tasks<'a>(surface: usize, pitch: usize, dst: &'a mut [u8], tasks: &mut Vec<(usize, usize, &'a mut [u8])>) {
    for (gy, rows) in dst.chunks_mut(pitch * GOB_HEIGHT).enumerate() {
        tasks.push((surface, gy, rows));
    }
}

/// `nx::nvn::deswizzle_block_linear`: one level of `depth` slices into `dst` (pitch * height_blocks * depth bytes).
#[allow(clippy::too_many_arguments)] // nx::nvn::deswizzle_block_linear's own parameters
pub fn deswizzle_block_linear(
    src: &[u8],
    dst: &mut [u8],
    width_blocks: u32,
    height_blocks: u32,
    depth: u32,
    bytes_per_block: u32,
    block_height_gobs: u32,
    block_depth_gobs: u32,
) -> Result<(), BadLayout> {
    if width_blocks == 0 || height_blocks == 0 || depth == 0 || bytes_per_block == 0 {
        return Ok(()); // as the C++: nothing to do
    }
    let bh_shift = gob_shift(block_height_gobs);
    let bd_shift = gob_shift(block_depth_gobs);
    let bd_mask = (1u64 << bd_shift) - 1;
    let pitch = u64::from(width_blocks) * u64::from(bytes_per_block);
    let slice = pitch.checked_mul(u64::from(height_blocks)).ok_or(BadLayout)?;
    let need = slice.checked_mul(u64::from(depth)).ok_or(BadLayout)?;
    if need > dst.len() as u64 {
        return Err(BadLayout);
    }
    let total =
        block_linear_size(width_blocks, height_blocks, depth, bytes_per_block, block_height_gobs, block_depth_gobs)
            .ok_or(BadLayout)?;
    if total > src.len() as u64 {
        return Err(BadLayout);
    }
    // One slab: block_depth slices, a block row of blocks per row of blocks.
    let gobs_x = pitch.div_ceil(GOB_WIDTH as u64);
    let slab = ((GOB_SIZE as u64) << (bh_shift + bd_shift))
        * gobs_x
        * u64::from(height_blocks).div_ceil((GOB_HEIGHT as u64) << bh_shift);
    let mut surfaces = Vec::with_capacity(depth as usize);
    for z in 0..u64::from(depth) {
        let base = (z >> bd_shift) * slab + ((z & bd_mask) << (9 + bh_shift));
        // Each slice reads inside the level's blocks: checked as a whole above, so 0 more here.
        surfaces.push(surface(src.len(), base, width_blocks, bytes_per_block, bh_shift, bd_shift, 0)?);
    }
    let pitch = to_usize(pitch)?;
    let mut tasks = Vec::new();
    for (z, out) in dst[..to_usize(need)?].chunks_mut(to_usize(slice)?).enumerate() {
        gob_row_tasks(z, pitch, out, &mut tasks);
    }
    let parallel = pool::worth_spreading(need, SPREAD_MIN_BYTES);
    pool::run_tasks(tasks, parallel, |(z, gy, rows)| {
        surfaces[z].gob_row(src, gy, rows);
        0
    });
    Ok(())
}

/// `nx::nvn::deswizzle_layout`: every level of every layer. Layer k of a level is read from
/// `k * tiled_layer_stride + tiled_offset` and written at `offset + k * layer_size`; those ranges of `dst` must follow
/// each other in that order (levels, then layers) without overlapping. Checked before anything is written.
pub fn deswizzle_levels(
    tiled: &[u8],
    dst: &mut [u8],
    levels: &[Level],
    layers: u32,
    tiled_layer_stride: u64,
    bytes_per_block: u32,
) -> Result<(), BadLayout> {
    if bytes_per_block == 0 {
        return Err(BadLayout);
    }
    let dst_len = dst.len() as u64;
    // Where layer `layer` of `l` is read and written: its surface, start in dst and length; None for an empty level
    // (the C++ writes nothing for it either).
    let place = |l: &Level, layer: u64| -> Result<Option<(Surface, u64, u64)>, BadLayout> {
        if l.width_blocks == 0 || l.height_blocks == 0 {
            return Ok(None);
        }
        let pitch = u64::from(l.width_blocks) * u64::from(bytes_per_block);
        if pitch.checked_mul(u64::from(l.height_blocks)) != Some(l.layer_size) {
            return Err(BadLayout);
        }
        let reads = block_linear_size(l.width_blocks, l.height_blocks, 1, bytes_per_block, l.block_height_gobs, 1)
            .ok_or(BadLayout)?;
        let base =
            layer.checked_mul(tiled_layer_stride).and_then(|v| v.checked_add(l.tiled_offset)).ok_or(BadLayout)?;
        let at = layer.checked_mul(l.layer_size).and_then(|v| v.checked_add(l.offset)).ok_or(BadLayout)?;
        if at.checked_add(l.layer_size).ok_or(BadLayout)? > dst_len {
            return Err(BadLayout);
        }
        let s = surface(tiled.len(), base, l.width_blocks, bytes_per_block, gob_shift(l.block_height_gobs), 0, reads)?;
        Ok(Some((s, at, l.layer_size)))
    };
    // Everything checked before anything is written. The pieces of dst must come in address order without overlap,
    // as block_linear_layout() lays them out (level by level, a level's layers back to back): then each is a slice of
    // its own.
    let mut written = 0u64;
    let mut end = 0u64;
    for l in levels {
        for layer in 0..u64::from(layers) {
            if let Some((_, at, len)) = place(l, layer)? {
                if at < end {
                    return Err(BadLayout);
                }
                end = at + len;
                written += len;
            }
        }
    }
    if !pool::worth_spreading(written, SPREAD_MIN_BYTES) {
        // On this thread, piece by piece, in the C++'s order (and without allocating: most textures are small).
        for l in levels {
            for layer in 0..u64::from(layers) {
                if let Some((s, at, len)) = place(l, layer)? {
                    let piece = &mut dst[to_usize(at)?..to_usize(at + len)?];
                    for (gy, rows) in piece.chunks_mut(s.pitch * GOB_HEIGHT).enumerate() {
                        s.gob_row(tiled, gy, rows);
                    }
                }
            }
        }
        return Ok(());
    }
    // Spread: every row of GOBs of every piece is a task.
    let mut surfaces = Vec::new();
    let mut tasks = Vec::new();
    let mut rest: &mut [u8] = dst;
    let mut consumed = 0u64;
    for l in levels {
        for layer in 0..u64::from(layers) {
            if let Some((s, at, len)) = place(l, layer)? {
                let (_, tail) = std::mem::take(&mut rest).split_at_mut(to_usize(at - consumed)?);
                let (piece, tail) = tail.split_at_mut(to_usize(len)?);
                rest = tail;
                consumed = at + len;
                gob_row_tasks(surfaces.len(), s.pitch, piece, &mut tasks);
                surfaces.push(s);
            }
        }
    }
    pool::run_tasks(tasks, true, |(s, gy, rows)| {
        surfaces[s].gob_row(tiled, gy, rows);
        0
    });
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The address of every byte from the layout's definition (tests/tiling_test.cpp's reference).
    fn reference_address(xb: u64, y: u64, z: u64, pitch: u64, height: u64, bh: u64, bd: u64) -> u64 {
        let gobs_x = pitch.div_ceil(64);
        let block = 512 * bh * bd;
        let rows_of_blocks = height.div_ceil(8 * bh);
        let (gx, gy) = (xb / 64, y / 8);
        let mut addr = (z / bd) * rows_of_blocks * gobs_x * block;
        addr += (gy / bh) * gobs_x * block + gx * block;
        addr += ((z % bd) * bh + gy % bh) * 512;
        let (x, yy) = (xb % 64, y % 8);
        addr + (x / 32) * 256 + (yy / 2) * 64 + ((x / 16) % 2) * 32 + (yy % 2) * 16 + x % 16
    }

    fn pattern(n: usize, seed: u32) -> Vec<u8> {
        let mut s = seed.wrapping_mul(2654435761).wrapping_add(1);
        (0..n)
            .map(|_| {
                s ^= s << 13;
                s ^= s >> 17;
                s ^= s << 5;
                s as u8
            })
            .collect()
    }

    #[test]
    fn matches_reference_over_many_shapes() {
        for parallel in [false, true] {
            pool::set_parallel(parallel);
            for &(w, h, d, bpb, bh, bd) in &[
                (1u32, 1u32, 1u32, 4u32, 1u32, 1u32),
                (3, 5, 1, 8, 1, 1),
                (16, 8, 1, 4, 1, 1),
                (17, 9, 1, 16, 2, 1),
                (100, 37, 1, 4, 4, 1),
                (256, 256, 1, 4, 16, 1),
                (300, 200, 1, 8, 8, 1),
                (33, 70, 3, 4, 2, 2),
                (64, 64, 5, 16, 4, 4),
                (1, 300, 1, 1, 32, 1),
                (1024, 513, 1, 4, 16, 1),
            ] {
                let size = block_linear_size(w, h, d, bpb, bh, bd).unwrap() as usize;
                let src = pattern(size, w * 31 + h);
                let pitch = (w * bpb) as u64;
                let mut out = vec![0u8; (pitch * u64::from(h) * u64::from(d)) as usize];
                deswizzle_block_linear(&src, &mut out, w, h, d, bpb, bh, bd).unwrap();
                for z in 0..u64::from(d) {
                    for y in 0..u64::from(h) {
                        for x in 0..pitch {
                            let want = src[reference_address(x, y, z, pitch, u64::from(h), u64::from(bh), u64::from(bd))
                                as usize];
                            let got = out[((z * u64::from(h) + y) * pitch + x) as usize];
                            assert_eq!(got, want, "{w}x{h}x{d} bpb {bpb} bh {bh} bd {bd} at {x},{y},{z}");
                        }
                    }
                }
            }
        }
        pool::set_parallel(true);
    }

    #[test]
    fn refuses_short_buffers() {
        let src = vec![0u8; 511];
        let mut out = vec![0u8; 64];
        assert_eq!(deswizzle_block_linear(&src, &mut out, 16, 1, 1, 4, 1, 1), Err(BadLayout));
        let src = vec![0u8; 512];
        let mut out = vec![0u8; 63];
        assert_eq!(deswizzle_block_linear(&src, &mut out, 16, 1, 1, 4, 1, 1), Err(BadLayout));
    }

    #[test]
    fn refuses_overlapping_levels() {
        let src = vec![0u8; 4096];
        let mut out = vec![0u8; 4096];
        let l = Level {
            offset: 0,
            layer_size: 64 * 8,
            tiled_offset: 0,
            width_blocks: 16,
            height_blocks: 8,
            block_height_gobs: 1,
        };
        let l2 = Level { offset: 256, ..l };
        assert_eq!(deswizzle_levels(&src, &mut out, &[l, l2], 1, 512, 4), Err(BadLayout));
        assert_eq!(deswizzle_levels(&src, &mut out, &[l], 1, 512, 4), Ok(()));
    }
}
