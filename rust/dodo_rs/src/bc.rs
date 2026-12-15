//! BC1-5 and BC7 decoding, runtime/src/nvn/nvn_bc_decode.cpp's twin, for GPUs without textureCompressionBC (Mali):
//! BC1-3 and BC7 to RGBA8, BC4 to R8, BC5 to RG8, UNORM or SNORM as the format was. Bit-identical to the C++
//! (tests/rust_compare.cpp). BC7's fields are read from the block as one 128-bit integer instead of bit by bit, and the
//! block rows of an image are spread over the pool.

use crate::pool;

/// Below this many blocks an image is decoded on the calling thread.
const SPREAD_MIN_BLOCKS: u64 = 1024;

/// The kinds, numbered as `DODO_BC*` and `nx::nvn::BcKind`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Bc1 = 1,
    Bc1a = 2,
    Bc2 = 3,
    Bc3 = 4,
    Bc4 = 5,
    Bc4s = 6,
    Bc5 = 7,
    Bc5s = 8,
    Bc7 = 9,
}

impl Kind {
    pub fn from_u32(v: u32) -> Option<Kind> {
        Some(match v {
            1 => Kind::Bc1,
            2 => Kind::Bc1a,
            3 => Kind::Bc2,
            4 => Kind::Bc3,
            5 => Kind::Bc4,
            6 => Kind::Bc4s,
            7 => Kind::Bc5,
            8 => Kind::Bc5s,
            9 => Kind::Bc7,
            _ => return None,
        })
    }

    /// Bytes of one decoded texel.
    pub fn texel_bytes(self) -> usize {
        match self {
            Kind::Bc4 | Kind::Bc4s => 1,
            Kind::Bc5 | Kind::Bc5s => 2,
            _ => 4,
        }
    }

    /// Bytes of one 4x4 block.
    pub fn block_bytes(self) -> usize {
        match self {
            Kind::Bc1 | Kind::Bc1a | Kind::Bc4 | Kind::Bc4s => 8,
            _ => 16,
        }
    }
}

// BC7's tables (nvn_bc.cpp, derived from a reference decoder). Bit i (2 subsets) or bits 2i..2i+1 (3 subsets): the
// subset of pixel i.
const PART2: [u16; 64] = [
    0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80, 0xc800, 0xffec, 0xfe80, 0xe800, 0xffe8, 0xff00,
    0xfff0, 0xf000, 0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310, 0x3100, 0x8cce, 0x088c, 0x3110, 0x6666, 0x366c,
    0x17e8, 0x0ff0, 0x718e, 0x399c, 0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a, 0x73ce, 0x13c8,
    0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660, 0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c,
    0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22,
];
const PART3: [u32; 64] = [
    0xaa685050, 0x6a5a5040, 0x5a5a4200, 0x5450a0a8, 0xa5a50000, 0xa0a05050, 0x5555a0a0, 0x5a5a5050, 0xaa550000,
    0xaa555500, 0xaaaa5500, 0x90909090, 0x94949494, 0xa4a4a4a4, 0xa9a59450, 0x2a0a4250, 0xa5945040, 0x0a425054,
    0xa5a5a500, 0x55a0a0a0, 0xa8a85454, 0x6a6a4040, 0xa4a45000, 0x1a1a0500, 0x0050a4a4, 0xaaa59090, 0x14696914,
    0x69691400, 0xa08585a0, 0xaa821414, 0x50a4a450, 0x6a5a0200, 0xa9a58000, 0x5090a0a8, 0xa8a09050, 0x24242424,
    0x00aa5500, 0x24924924, 0x24499224, 0x50a50a50, 0x500aa550, 0xaaaa4444, 0x66660000, 0xa5a0a5a0, 0x50a050a0,
    0x69286928, 0x44aaaa44, 0x66666600, 0xaa444444, 0x54a854a8, 0x95809580, 0x96969600, 0xa85454a8, 0x80959580,
    0xaa141414, 0x96960000, 0xaaaa1414, 0xa05050a0, 0xa0a5a5a0, 0x96000000, 0x40804080, 0xa9a8a9a8, 0xaaaaaa44,
    0x2a4a5254,
];
const ANCHOR2: [u8; 64] = [
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
];
const ANCHOR3A: [u8; 64] = [
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15, 8, 15, 3,
    5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
];
const ANCHOR3B: [u8; 64] = [
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
];

#[derive(Clone, Copy)]
struct Mode {
    subsets: u32,
    partition_bits: u32,
    rotation_bits: u32,
    index_select_bits: u32,
    color_bits: u32,
    alpha_bits: u32,
    endpoint_pbits: u32,
    shared_pbits: u32,
    index_bits: u32,
    index2_bits: u32,
}

const fn md(v: [u32; 10]) -> Mode {
    Mode {
        subsets: v[0],
        partition_bits: v[1],
        rotation_bits: v[2],
        index_select_bits: v[3],
        color_bits: v[4],
        alpha_bits: v[5],
        endpoint_pbits: v[6],
        shared_pbits: v[7],
        index_bits: v[8],
        index2_bits: v[9],
    }
}

const MODES: [Mode; 8] = [
    md([3, 4, 0, 0, 4, 0, 1, 0, 3, 0]),
    md([2, 6, 0, 0, 6, 0, 0, 1, 3, 0]),
    md([3, 6, 0, 0, 5, 0, 0, 0, 2, 0]),
    md([2, 6, 0, 0, 7, 0, 1, 0, 2, 0]),
    md([1, 0, 2, 1, 5, 6, 0, 0, 2, 3]),
    md([1, 0, 2, 0, 7, 8, 0, 0, 2, 2]),
    md([1, 0, 0, 0, 7, 7, 1, 0, 4, 0]),
    md([2, 6, 0, 0, 5, 5, 1, 0, 2, 0]),
];
const WEIGHTS2: [u32; 4] = [0, 21, 43, 64];
const WEIGHTS3: [u32; 8] = [0, 9, 18, 27, 37, 46, 55, 64];
const WEIGHTS4: [u32; 16] = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];

fn weights(bits: u32) -> &'static [u32] {
    match bits {
        2 => &WEIGHTS2,
        3 => &WEIGHTS3,
        _ => &WEIGHTS4,
    }
}

/// The block's bits, least significant first; past bit 127 reads zero.
struct Bits {
    v: u128,
    pos: u32,
}

impl Bits {
    fn get(&mut self, n: u32) -> u32 {
        let v = if n == 0 || self.pos >= 128 { 0 } else { ((self.v >> self.pos) as u32) & ((1u64 << n) - 1) as u32 };
        self.pos += n;
        v
    }
}

type Px = [[u8; 4]; 16];

fn bc7(block: &[u8], out: &mut Px) {
    let first = block[0];
    if first == 0 {
        *out = [[0; 4]; 16]; // reserved: transparent black
        return;
    }
    let mode = first.trailing_zeros();
    let m = MODES[mode as usize];
    let mut r = Bits { v: u128::from_le_bytes(block[..16].try_into().expect("16 bytes")), pos: mode + 1 };
    let part = r.get(m.partition_bits) as usize;
    let rotation = r.get(m.rotation_bits) as usize;
    let select = r.get(m.index_select_bits);
    let ends = (m.subsets * 2) as usize;
    let mut ep = [[0u8; 4]; 6];
    for c in 0..3 {
        for e in ep.iter_mut().take(ends) {
            e[c] = r.get(m.color_bits) as u8;
        }
    }
    for e in ep.iter_mut().take(ends) {
        e[3] = if m.alpha_bits != 0 { r.get(m.alpha_bits) as u8 } else { 255 };
    }
    let mut pbit = [0u32; 6];
    if m.endpoint_pbits != 0 {
        for p in pbit.iter_mut().take(ends) {
            *p = r.get(1);
        }
    }
    if m.shared_pbits != 0 {
        for s in 0..m.subsets as usize {
            let b = r.get(1);
            pbit[2 * s] = b;
            pbit[2 * s + 1] = b;
        }
    }
    let has_p = m.endpoint_pbits != 0 || m.shared_pbits != 0;
    for (e, ends_e) in ep.iter_mut().enumerate().take(ends) {
        for (c, ch) in ends_e.iter_mut().enumerate() {
            let mut bits = if c < 3 { m.color_bits } else { m.alpha_bits };
            if bits == 0 {
                continue; // alpha of an opaque mode: 255 already
            }
            let mut v = u32::from(*ch);
            if has_p {
                v = (v << 1) | pbit[e];
                bits += 1;
            }
            v <<= 8 - bits;
            *ch = (v | (v >> bits)) as u8;
        }
    }
    let subset = |i: usize| -> usize {
        match m.subsets {
            2 => usize::from(PART2[part] >> i & 1),
            3 => (PART3[part] >> (2 * i) & 3) as usize,
            _ => 0,
        }
    };
    let anchor = |i: usize| -> bool {
        i == 0
            || match m.subsets {
                2 => i == usize::from(ANCHOR2[part]),
                3 => i == usize::from(ANCHOR3A[part]) || i == usize::from(ANCHOR3B[part]),
                _ => false,
            }
    };
    let mut idx = [0u32; 16];
    let mut idx2 = [0u32; 16];
    for (i, v) in idx.iter_mut().enumerate() {
        *v = r.get(m.index_bits - u32::from(anchor(i)));
    }
    if m.index2_bits != 0 {
        for (i, v) in idx2.iter_mut().enumerate() {
            *v = r.get(m.index2_bits - u32::from(i == 0));
        }
    }
    for (i, o) in out.iter_mut().enumerate() {
        let s = subset(i);
        let (e0, e1) = (ep[2 * s], ep[2 * s + 1]);
        let (mut ci, mut ai, mut cb, mut ab) = (idx[i], idx[i], m.index_bits, m.index_bits);
        if m.index2_bits != 0 {
            // modes 4 and 5: a second index set, for alpha (or for colour when selected)
            ai = idx2[i];
            ab = m.index2_bits;
            if select != 0 {
                std::mem::swap(&mut ci, &mut ai);
                std::mem::swap(&mut cb, &mut ab);
            }
        }
        let wc = weights(cb)[ci as usize];
        let wa = weights(ab)[ai as usize];
        for c in 0..3 {
            o[c] = (((64 - wc) * u32::from(e0[c]) + wc * u32::from(e1[c]) + 32) >> 6) as u8;
        }
        o[3] = (((64 - wa) * u32::from(e0[3]) + wa * u32::from(e1[3]) + 32) >> 6) as u8;
        if rotation != 0 {
            o.swap(3, rotation - 1);
        }
    }
}

/// BC1's colour part (also BC2/BC3's, where it always has four colours). `alpha`: BC1 with a transparent index 3.
fn bc1_colors(b: &[u8], out: &mut Px, four: bool, alpha: bool) {
    let c0 = u16::from_le_bytes([b[0], b[1]]);
    let c1 = u16::from_le_bytes([b[2], b[3]]);
    let expand = |c: u16| -> [u32; 4] {
        let (r, g, bl) = (u32::from(c >> 11), u32::from((c >> 5) & 63), u32::from(c & 31));
        [(r << 3 | r >> 2) & 0xFF, (g << 2 | g >> 4) & 0xFF, (bl << 3 | bl >> 2) & 0xFF, 255]
    };
    let mut pal = [expand(c0), expand(c1), [0; 4], [0; 4]];
    let opaque4 = four || c0 > c1;
    for c in 0..3 {
        if opaque4 {
            pal[2][c] = (2 * pal[0][c] + pal[1][c]) / 3;
            pal[3][c] = (pal[0][c] + 2 * pal[1][c]) / 3;
        } else {
            pal[2][c] = (pal[0][c] + pal[1][c]) / 2;
            pal[3][c] = 0;
        }
    }
    pal[2][3] = 255;
    pal[3][3] = if opaque4 || !alpha { 255 } else { 0 };
    let pal: [[u8; 4]; 4] = pal.map(|p| p.map(|v| v as u8));
    let bits = u32::from_le_bytes([b[4], b[5], b[6], b[7]]);
    for (i, o) in out.iter_mut().enumerate() {
        *o = pal[(bits >> (2 * i) & 3) as usize];
    }
}

/// BC4 (and BC3's alpha, BC5's channels): eight values between two endpoints. Signed: -127..127 as SNORM bytes.
fn bc4(b: &[u8], is_signed: bool) -> [u8; 16] {
    let mut v = [0i32; 8];
    if is_signed {
        v[0] = i32::from(b[0] as i8).max(-127);
        v[1] = i32::from(b[1] as i8).max(-127);
    } else {
        v[0] = i32::from(b[0]);
        v[1] = i32::from(b[1]);
    }
    if v[0] > v[1] {
        for k in 1..7 {
            v[k as usize + 1] = ((7 - k) * v[0] + k * v[1]) / 7;
        }
    } else {
        for k in 1..5 {
            v[k as usize + 1] = ((5 - k) * v[0] + k * v[1]) / 5;
        }
        v[6] = if is_signed { -127 } else { 0 };
        v[7] = if is_signed { 127 } else { 255 };
    }
    let bits = u64::from_le_bytes([b[2], b[3], b[4], b[5], b[6], b[7], 0, 0]);
    std::array::from_fn(|i| v[(bits >> (3 * i) & 7) as usize] as u8)
}

/// One block into its 16 texels (RGBA; BC4 in R, BC5 in RG).
fn decode_block(kind: Kind, b: &[u8], px: &mut Px) {
    *px = [[0; 4]; 16];
    match kind {
        Kind::Bc1 => bc1_colors(b, px, false, false),
        Kind::Bc1a => bc1_colors(b, px, false, true),
        Kind::Bc2 => {
            bc1_colors(&b[8..], px, true, false);
            for (i, p) in px.iter_mut().enumerate() {
                p[3] = ((b[i / 2] >> (4 * (i & 1))) & 15) * 17;
            }
        }
        Kind::Bc3 => {
            let a = bc4(b, false);
            bc1_colors(&b[8..], px, true, false);
            for (p, a) in px.iter_mut().zip(a) {
                p[3] = a;
            }
        }
        Kind::Bc4 | Kind::Bc4s => {
            for (p, r) in px.iter_mut().zip(bc4(b, kind == Kind::Bc4s)) {
                p[0] = r;
            }
        }
        Kind::Bc5 | Kind::Bc5s => {
            let s = kind == Kind::Bc5s;
            let (r, g) = (bc4(b, s), bc4(&b[8..], s));
            for (i, p) in px.iter_mut().enumerate() {
                p[0] = r[i];
                p[1] = g[i];
            }
        }
        Kind::Bc7 => bc7(b, px),
    }
}

/// Parameters `decode` refuses (the C++ keeps them).
#[derive(Debug, PartialEq, Eq)]
pub struct BadImage;

/// `nx::nvn::bc_decode_blocks`: rows of ceil(width / 4) blocks, `slices` images, into texel rows of `width`.
pub fn decode(kind: Kind, blocks: &[u8], width: u32, height: u32, slices: u32, out: &mut [u8]) -> Result<(), BadImage> {
    if width == 0 || height == 0 || slices == 0 {
        return Ok(());
    }
    let tb = kind.texel_bytes();
    let bsize = kind.block_bytes();
    let (bx, by) = (width.div_ceil(4) as usize, height.div_ceil(4) as usize);
    let n_blocks = (bx as u64) * (by as u64) * u64::from(slices);
    let row_bytes = width as usize * tb;
    let slice_bytes = (row_bytes as u64).checked_mul(u64::from(height)).ok_or(BadImage)?;
    let out_bytes = slice_bytes.checked_mul(u64::from(slices)).ok_or(BadImage)?;
    if n_blocks.checked_mul(bsize as u64).ok_or(BadImage)? > blocks.len() as u64 || out_bytes > out.len() as u64 {
        return Err(BadImage);
    }
    let slice_bytes = usize::try_from(slice_bytes).map_err(|_| BadImage)?;
    let out_bytes = usize::try_from(out_bytes).map_err(|_| BadImage)?;
    let mut tasks = Vec::with_capacity(by * slices as usize);
    for (z, slice) in out[..out_bytes].chunks_mut(slice_bytes).enumerate() {
        for (y, rows) in slice.chunks_mut(row_bytes * 4).enumerate() {
            tasks.push((z * by + y, rows));
        }
    }
    let parallel = pool::worth_spreading(n_blocks, SPREAD_MIN_BLOCKS);
    pool::run_tasks(tasks, parallel, |(row, dst)| {
        let rows = dst.len() / row_bytes;
        let src = &blocks[row * bx * bsize..][..bx * bsize];
        let mut px = [[0u8; 4]; 16];
        for (x, block) in src.chunks_exact(bsize).enumerate() {
            decode_block(kind, block, &mut px);
            let w = 4.min(width as usize - x * 4);
            for y in 0..rows {
                let d = &mut dst[y * row_bytes + x * 4 * tb..][..w * tb];
                let texels = &px[y * 4..y * 4 + w];
                match tb {
                    4 => d.copy_from_slice(texels.as_flattened()),
                    2 => {
                        for (t, texel) in d.chunks_exact_mut(2).zip(texels) {
                            t.copy_from_slice(&texel[..2]);
                        }
                    }
                    _ => {
                        for (t, texel) in d.iter_mut().zip(texels) {
                            *t = texel[0];
                        }
                    }
                }
            }
        }
        0
    });
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bc1_solid_and_transparent() {
        // c0 = c1 = pure red (0xF800), indices 0: red; BC1A with c0 <= c1 and index 3: transparent black.
        let blk = [0x00, 0xF8, 0x00, 0xF8, 0xFF, 0xFF, 0xFF, 0xFF];
        let mut out = vec![0u8; 4 * 4 * 4];
        decode(Kind::Bc1a, &blk, 4, 4, 1, &mut out).unwrap();
        assert!(out.chunks(4).all(|t| t == [0, 0, 0, 0]));
        decode(Kind::Bc1, &blk, 4, 4, 1, &mut out).unwrap();
        assert!(out.chunks(4).all(|t| t == [0, 0, 0, 255]));
        let blk = [0x00, 0xF8, 0x00, 0xF8, 0, 0, 0, 0];
        decode(Kind::Bc1, &blk, 4, 4, 1, &mut out).unwrap();
        assert!(out.chunks(4).all(|t| t == [255, 0, 0, 255]));
    }

    #[test]
    fn bc4_signed_endpoints() {
        // -128 reads as -127; index 0 everywhere.
        let blk = [0x80, 0x7F, 0, 0, 0, 0, 0, 0];
        let mut out = vec![0u8; 16];
        decode(Kind::Bc4s, &blk, 4, 4, 1, &mut out).unwrap();
        assert!(out.iter().all(|&v| v as i8 == -127));
    }

    #[test]
    fn bc7_reserved_mode_is_transparent_black() {
        let blk = [0u8; 16];
        let mut out = vec![0xAAu8; 64];
        decode(Kind::Bc7, &blk, 4, 4, 1, &mut out).unwrap();
        assert!(out.iter().all(|&v| v == 0));
    }

    #[test]
    fn edges_and_short_buffers() {
        let blocks = vec![0x5Au8; 16 * 4];
        let mut out = vec![0u8; 5 * 5 * 4];
        decode(Kind::Bc7, &blocks, 5, 5, 1, &mut out).unwrap();
        assert_eq!(decode(Kind::Bc7, &blocks[..63], 5, 5, 1, &mut out), Err(BadImage));
        assert_eq!(decode(Kind::Bc7, &blocks, 5, 5, 1, &mut out[..99]), Err(BadImage));
    }
}
